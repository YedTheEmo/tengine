#include "CLIConfig.h"
#include "Development.h"

#include <cctype>
#include <iostream>

namespace tengine::cli::detail {
std::string tomlText(const toml::table &Table) {
  std::ostringstream Output;
  Output << Table << '\n';
  return Output.str();
}

Error saveSource(const fs::path &Path, const toml::table &Table) {
  return platform::storage::replaceFileAtomically(Path, tomlText(Table));
}

static void checkID(const std::string &ID) {
  if (ID.empty() || ID == "." || ID == ".." ||
      !std::all_of(ID.begin(), ID.end(), [](unsigned char Character) {
        return std::isalnum(Character) || Character == '_' || Character == '-';
      }))
    fail("new IDs must contain letters, digits, underscores, or hyphens");
}

static toml::table mapSource(const std::string &ID) {
  toml::table Source{
      {"id", ID},
      {"default_camera", "start"},
      {"layout", toml::table{{"radius", 3.0}}},
      {"materials",
       toml::array{toml::table{{"id", "floor"},
                               {"tint", toml::array{.18, .16, .12, 1.0}}},
                   toml::table{{"id", "wall"},
                               {"tint", toml::array{.32, .27, .21, 1.0}}}}},
      {"cells", toml::array{toml::table{
                    {"q", 0}, {"r", 0}, {"type", "ground"}, {"height", 0.0}}}},
      {"cameras",
       toml::array{toml::table{
           {"id", "start"},
           {"cell", toml::array{0, 0}},
           {"offset", toml::array{0.0, 12.0, 0.0}},
           {"rotation_degrees", toml::array{-90.0, 0.0, 0.0}},
           {"projection", toml::table{{"kind", "orthographic"},
                                      {"vertical_extent", 18.0}}}}}}};
  return Source;
}

static toml::table nodeSource(const std::string &ID, const std::string &Scene) {
  return toml::table{
      {"id", ID},
      {"name", ID},
      {"scene", Scene},
      {"instructions", toml::array{toml::table{{"op", "complete"}}}}};
}

static toml::table manifest(const Project &Project) {
  return toml::parse(readText(Project.Directory / "game.toml"));
}

static void appendRecord(toml::table &Root, std::string_view Key,
                         toml::table Value) {
  if (!Root.contains(Key))
    Root.insert(Key, toml::array{});
  auto *Records = Root[Key].as_array();
  if (!Records)
    fail(std::string(Key) + " must be an array");
  Records->push_back(std::move(Value));
}

Error createMap(const Project &Project, const std::string &ID) {
  return guard([&]() -> Error {
    checkID(ID);
    for (const auto &Map : Project.Maps)
      if (Map.SceneID == ID)
        fail("map already registered: " + ID);
    const auto Source =
        Project.AssetDirectory / "maps" / physical(ID + ".toml");
    if (fs::exists(Source))
      fail("map source already exists: " + utf8(Source));
    auto Root = manifest(Project);
    appendRecord(
        Root, "maps",
        toml::table{{"scene_id", ID},
                    {"source", utf8(fs::relative(Source, Project.Directory))},
                    {"resource", "maps/" + ID + ".thex"}});
    require(saveSource(Source, mapSource(ID)));
    auto Saved = saveSource(Project.Directory / "game.toml", Root);
    if (Saved) {
      std::error_code CleanupError;
      fs::remove(Source, CleanupError);
      return Saved;
    }
    std::cout << "tengine: created map " << ID << "; game.toml normalized\n";
    return Error::success();
  });
}

Error createStory(const Project &Project, const std::string &ID,
                  const std::string &SceneID) {
  return guard([&]() -> Error {
    checkID(ID);
    if (Project.Maps.empty())
      fail("create a map before creating a story");
    const auto &StartingScene =
        SceneID.empty() ? Project.Maps.front().SceneID : SceneID;
    findMap(Project, StartingScene);
    for (const auto &Story : Project.Stories)
      if (Story.StoryID == ID)
        fail("story already registered: " + ID);
    const auto Directory = Project.AssetDirectory / "story" / physical(ID);
    if (fs::exists(Directory))
      fail("story source already exists: " + utf8(Directory));
    auto Root = manifest(Project);
    toml::array Scenes;
    for (const auto &Map : Project.Maps)
      Scenes.push_back(Map.SceneID);
    appendRecord(Root, "stories",
                 toml::table{{"id", ID},
                             {"start_node", "start"},
                             {"source_directory",
                              utf8(fs::relative(Directory, Project.Directory))},
                             {"program", "story/" + ID + ".tstory"},
                             {"scene_ids", std::move(Scenes)},
                             {"action_ids", toml::array{}}});
    if (!Root.contains("content"))
      Root.insert("content", toml::table{});
    auto *Content = Root["content"].as_table();
    if (!Content)
      fail("content must be a table");
    if (!Content->contains("game_id"))
      Content->insert("game_id", Project.Name);
    if (!Content->contains("version"))
      Content->insert("version", "1");
    if (Project.DefaultStory.empty())
      Content->insert_or_assign("default_story", ID);
    const auto File = Directory / "nodes" / "start" / "node.toml";
    auto RootNode = nodeSource("start", StartingScene);
    RootNode.insert_or_assign("name", "Start");
    RootNode.insert_or_assign("instructions",
                              toml::array{toml::table{{"op", "complete"}}});
    require(saveSource(File, RootNode));
    require(saveSource(Directory / "story.toml", toml::table{}));
    auto Saved = saveSource(Project.Directory / "game.toml", Root);
    if (Saved) {
      std::error_code CleanupError;
      fs::remove(File, CleanupError);
      return Saved;
    }
    std::cout << "tengine: created story " << ID << "; game.toml normalized\n";
    return Error::success();
  });
}

Error createProject(const fs::path &Destination) {
  return guard([&]() -> Error {
    const auto Directory = detail::absolute(Destination);
    if (fs::exists(Directory) &&
        (!fs::is_directory(Directory) || !fs::is_empty(Directory)))
      fail("new project destination must be empty");
    const auto Name = utf8(Directory.filename());
    require(validateProjectName(Name));
    const auto Template = physical(TENGINE_SOURCE_ROOT) / "resources" /
                          "templates" / "placeholder.gltf";
    const auto StarterModel = readText(Template);
    fs::create_directories(Directory);
    toml::table Root{
        {"project", toml::table{{"name", Name},
                                {"assets", "assets"},
                                {"sources", toml::array{"src/main.cpp"}}}},
        {"content", toml::table{{"game_id", Name}, {"version", "1"}}}};
    require(saveSource(Directory / "game.toml", Root));
    const std::string Code = R"cpp(#include "tengine/Application/Game.h"
#include "tengine/Application/Options.h"
#include "tengine/Application/PresentationContext.h"
#include "tengine/Application/Run.h"
#include "tengine/Application/SceneContext.h"
#include "tengine/Application/SimulationContext.h"

#include <algorithm>
#include <cmath>
#include <iostream>
#include <numbers>

namespace application = tengine::application;
namespace camera = tengine::camera;
namespace input = tengine::platform::input;
namespace math = tengine::math;

class Game final : public application::Game {
public:
  tengine::Error present(application::PresentationContext &Context) override {
    const bool Capture =
        Context.scene() && !Context.simulationPaused() &&
        Context.input().isMouseButtonDown(input::MouseButton::Right);
    if (Capture != MouseCaptureRequested) {
      if (auto Failure = Context.requests().requestMouseCapture(Capture))
        return Failure;
      MouseCaptureRequested = Capture;
    }
    if (Context.scene() && !Context.simulationPaused()) {
      Context.widgets().label(
          "WASD: fly | Hold RMB: look | Q/E: down/up | Shift: faster");
    }
    return tengine::Error::success();
  }

  void onSceneActivated(application::SceneContext &Context) override {
    if (auto Failure = initializeCamera(Context)) {
      std::cerr << Failure.toString() << '\n';
      Context.requests().requestQuit();
    }
  }

  void simulate(float DeltaTime,
                application::SimulationContext &Context) override {
    if (auto Failure = moveCamera(DeltaTime, Context)) {
      std::cerr << Failure.toString() << '\n';
      Context.requests().requestQuit();
    }
  }

private:
  float YawDegrees = 0;
  float PitchDegrees = 0;
  bool MouseCaptureRequested = false;

  tengine::Error initializeCamera(application::SceneContext &Context) {
    auto ActiveCamera = Context.scene().activeCamera();
    if (!ActiveCamera)
      return ActiveCamera.takeError();
    auto Forward = math::rotate(ActiveCamera->Camera.rotation(), {0, 0, -1});
    if (!Forward)
      return Forward.takeError();
    const float Degrees = 180.0f / std::numbers::pi_v<float>;
    YawDegrees = std::atan2(-Forward->X, -Forward->Z) * Degrees;
    PitchDegrees =
        std::clamp(std::asin(std::clamp(Forward->Y, -1.0f, 1.0f)) * Degrees,
                   -85.0f, 85.0f);
    auto Rotation =
        math::Quaternion::fromEulerDegrees(PitchDegrees, YawDegrees);
    if (!Rotation)
      return Rotation.takeError();
    if (auto Failure = ActiveCamera->Camera.setView(camera::FirstPersonView{
            ActiveCamera->Camera.position(), *Rotation}))
      return Failure;
    if (auto Failure =
            ActiveCamera->Camera.setProjection(camera::Perspective{}))
      return Failure;
    if (auto Failure = Context.scene().setActiveCamera(*ActiveCamera))
      return Failure;
    MouseCaptureRequested = false;
    return Context.requests().requestMouseCapture(false);
  }

  tengine::Error moveCamera(float DeltaTime,
                            application::SimulationContext &Context) {
    auto ActiveCamera = Context.scene().activeCamera();
    if (!ActiveCamera)
      return ActiveCamera.takeError();
    const auto &Input = Context.input();
    if (Input.isMouseButtonDown(input::MouseButton::Right)) {
      const auto Look = Input.mouseDelta();
      YawDegrees = std::remainder(YawDegrees - Look.first * .12f, 360.0f);
      PitchDegrees =
          std::clamp(PitchDegrees - Look.second * .12f, -85.0f, 85.0f);
      auto Rotation =
          math::Quaternion::fromEulerDegrees(PitchDegrees, YawDegrees);
      if (!Rotation)
        return Rotation.takeError();
      if (auto Failure = ActiveCamera->Camera.setRotation(*Rotation))
        return Failure;
    }
    math::Vector3 LocalMovement;
    if (Input.isKeyDown(input::KeyCode::W))
      LocalMovement.Z -= 1;
    if (Input.isKeyDown(input::KeyCode::S))
      LocalMovement.Z += 1;
    if (Input.isKeyDown(input::KeyCode::A))
      LocalMovement.X -= 1;
    if (Input.isKeyDown(input::KeyCode::D))
      LocalMovement.X += 1;
    auto Movement =
        math::rotate(ActiveCamera->Camera.rotation(), LocalMovement);
    if (!Movement)
      return Movement.takeError();
    if (Input.isKeyDown(input::KeyCode::Q))
      Movement->Y -= 1;
    if (Input.isKeyDown(input::KeyCode::E))
      Movement->Y += 1;
    if (math::dot(*Movement, *Movement) > 1) {
      auto Direction = math::normalized(*Movement);
      if (!Direction)
        return Direction.takeError();
      *Movement = *Direction;
    }
    const bool Fast = Input.isKeyDown(input::KeyCode::LeftShift) ||
                      Input.isKeyDown(input::KeyCode::RightShift);
    const float Speed = Fast ? 12.0f : 3.0f;
    const auto Position =
        ActiveCamera->Camera.position() + *Movement * (Speed * DeltaTime);
    if (auto Failure = ActiveCamera->Camera.setPosition(Position))
      return Failure;
    return Context.scene().setActiveCamera(*ActiveCamera);
  }
};

int main(int Argc, char **Argv) {
  tengine::application::Options Options;
  Options.Title = ")cpp" + Name +
                             R"cpp(";
  tengine::persistence::Options Saves;
  Saves.Identity = {"TEngine", ")cpp" +
                             Name + R"cpp("};
  Saves.Content = {")cpp" + Name +
                             R"cpp(", "1"};
  Options.Persistence = Saves;
  Game Game;
  return tengine::application::run(Game, Argc, Argv, Options);
}
)cpp";
    require(platform::storage::replaceFileAtomically(
        Directory / "src" / "main.cpp", Code));
    auto Project = take(discoverProject(Directory));
    require(createMap(Project, "entrance"));
    Project = take(discoverProject(Directory));
    auto StarterMap = mapSource("entrance");
    auto &StarterCamera = *StarterMap["cameras"].as_array()->get(0)->as_table();
    StarterCamera.insert_or_assign("offset", toml::array{0.0, 1.6, 0.0});
    StarterCamera.insert_or_assign("rotation_degrees",
                                   toml::array{0.0, 0.0, 0.0});
    StarterCamera.insert_or_assign("projection",
                                   toml::table{{"kind", "perspective"}});
    require(saveSource(findMap(Project, "entrance").Source, StarterMap));
    require(createStory(Project, "main"));
    require(platform::storage::replaceFileAtomically(
        Directory / "assets" / "models" / "placeholder.gltf", StarterModel));
    std::cout << "tengine: created project " << utf8(Directory) << '\n';
    return Error::success();
  });
}
} // namespace tengine::cli::detail

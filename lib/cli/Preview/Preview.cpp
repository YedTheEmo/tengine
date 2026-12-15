#include "Development.h"
#include "tengine/Application/Game.h"
#include "tengine/Application/PresentationContext.h"
#include "tengine/Application/RenderContext.h"
#include "tengine/Application/Run.h"
#include "tengine/Application/SceneContext.h"
#include "tengine/Application/SetupContext.h"
#include "tengine/Application/SimulationContext.h"
#include "tengine/Platform/Input/KeyCode.h"
#include "tengine/Presentation/Text/Text.h"

#include <atomic>
#include <cmath>
#include <iostream>
#include <limits>
#include <numbers>

namespace tengine::cli::detail {
namespace {
enum class PreviewKind { Map, Model, Sprite, Image, Font };

struct PreviewWorkspace {
  fs::path Directory;

  PreviewWorkspace() {
    static std::atomic<uint64_t> Serial{0};
    for (unsigned I = 0; I < 128; ++I) {
      const auto Candidate =
          fs::temp_directory_path() /
          ("tengine-preview-" +
           std::to_string(
               std::chrono::steady_clock::now().time_since_epoch().count()) +
           "-" + std::to_string(++Serial));
      if (fs::create_directory(Candidate)) {
        Directory = Candidate;
        return;
      }
    }
    fail("cannot allocate preview workspace");
  }

  ~PreviewWorkspace() {
    std::error_code CleanupError;
    fs::remove_all(Directory, CleanupError);
  }
};

class PreviewDefinition final : public scene::SceneDefinition {
public:
  PreviewDefinition(vfs::Path Map, vfs::Path Asset, PreviewKind Kind)
      : Map(std::move(Map)), Asset(std::move(Asset)), Kind(Kind) {}

  std::string name() const override { return "TEngine preview"; }

  vfs::Path mapResource() const override { return Map; }

  Expected<assets::AssetManifest> resources() const override {
    assets::AssetManifest Resources;
    if (Kind == PreviewKind::Model)
      Resources.Resources.emplace_back(assets::ModelRequest{Asset});
    if (Kind == PreviewKind::Sprite)
      Resources.Resources.emplace_back(assets::SpriteRequest{Asset});
    return Resources;
  }

  Error initialize(scene::Scene &World,
                   assets::AssetScope &Resources) override {
    return guard([&]() -> Error {
      if (Kind == PreviewKind::Model) {
        const auto Object =
            take(World.createModel(take(Resources.model(Asset))));
        require(World.setObjectID(Object, "preview-asset"));
      } else if (Kind == PreviewKind::Sprite) {
        scene::SpriteOptions Options;
        Options.Shading = scene::SpriteShading::AuthoredColor;
        const auto Object = take(
            World.createSprite(take(Resources.sprite(Asset)), {}, Options));
        require(World.setObjectID(Object, "preview-asset"));
      }
      if (!World.hasActiveCamera())
        require(World.setActiveCamera(scene::CameraInstance{}));
      return Error::success();
    });
  }

  void shutdown(scene::Scene &) override {}

private:
  vfs::Path Map;
  vfs::Path Asset;
  PreviewKind Kind;
};

class PreviewGame final : public application::Game {
public:
  PreviewGame(vfs::Path Map, vfs::Path Asset, PreviewKind Kind, bool FitCamera)
      : Map(std::move(Map)), Asset(std::move(Asset)), Kind(Kind),
        FitCamera(FitCamera) {}

  Error initialize(application::SetupContext &Context) override {
    return Context.requests().requestScene(
        std::make_unique<PreviewDefinition>(Map, Asset, Kind));
  }

  Error newGame(application::Requests &Requests) override {
    return Requests.requestScene(
        std::make_unique<PreviewDefinition>(Map, Asset, Kind));
  }

  void onSceneActivated(application::SceneContext &Context) override {
    try {
      auto &World = Context.scene();
      const auto Objects = take(World.snapshot());
      math::Vector3 Minimum{std::numeric_limits<float>::max(),
                            std::numeric_limits<float>::max(),
                            std::numeric_limits<float>::max()};
      math::Vector3 Maximum{-Minimum.X, -Minimum.Y, -Minimum.Z};
      bool Bounds = false;
      auto Include = [&](math::Vector3 Position) {
        Bounds = true;
        Minimum.X = std::min(Minimum.X, Position.X);
        Minimum.Y = std::min(Minimum.Y, Position.Y);
        Minimum.Z = std::min(Minimum.Z, Position.Z);
        Maximum.X = std::max(Maximum.X, Position.X);
        Maximum.Y = std::max(Maximum.Y, Position.Y);
        Maximum.Z = std::max(Maximum.Z, Position.Z);
      };
      for (const auto &Object : Objects) {
        auto MeshBounds = [&](assets::MeshHandle Mesh,
                              const math::Matrix4 &Placement) {
          for (const auto &Vertex : take(Context.assets().mesh(Mesh))->Vertices)
            Include(math::transformPoint(
                Placement,
                {Vertex.Position[0], Vertex.Position[1], Vertex.Position[2]}));
        };
        if (const auto *Mesh =
                std::get_if<assets::MeshHandle>(&Object.Resource))
          MeshBounds(*Mesh, Object.WorldMatrix);
        if (const auto *Model =
                std::get_if<assets::ModelHandle>(&Object.Resource))
          for (const auto &Part : take(Context.assets().model(*Model))->Parts)
            MeshBounds(Part.Mesh, Object.WorldMatrix * Part.Placement);
        if (std::holds_alternative<assets::SpriteHandle>(Object.Resource)) {
          const auto &Options = Object.Sprite.Options;
          for (const float X : {0.0f, 1.0f})
            for (const float Y : {0.0f, 1.0f})
              Include(math::transformPoint(
                  Object.WorldMatrix,
                  {(X - Options.Pivot[0]) * Options.Size[0],
                   (Y - Options.Pivot[1]) * Options.Size[1], 0}));
        }
      }
      Center = Bounds ? (Minimum + Maximum) * .5f : math::Vector3{};
      Extent = Bounds ? std::max({Maximum.X - Minimum.X, Maximum.Y - Minimum.Y,
                                  Maximum.Z - Minimum.Z, 1.0f})
                      : 2.0f;
      if (FitCamera) {
        scene::CameraInstance Camera;
        require(Camera.Camera.setPosition(
            Center + math::Vector3{0, Extent * .6f, Extent * 1.2f}));
        require(Camera.Camera.lookAt(Center));
        require(World.setActiveCamera(Camera));
      }
      if (Kind != PreviewKind::Image && Kind != PreviewKind::Font) {
        auto ActiveCamera = take(World.activeCamera());
        const auto Forward =
            take(math::rotate(ActiveCamera.Camera.rotation(), {0, 0, -1}));
        const float Degrees = 180.0f / std::numbers::pi_v<float>;
        YawDegrees = std::atan2(-Forward.X, -Forward.Z) * Degrees;
        PitchDegrees =
            std::clamp(std::asin(std::clamp(Forward.Y, -1.0f, 1.0f)) * Degrees,
                       -85.0f, 85.0f);
        const auto Rotation =
            take(math::Quaternion::fromEulerDegrees(PitchDegrees, YawDegrees));
        require(ActiveCamera.Camera.setView(
            camera::FirstPersonView{ActiveCamera.Camera.position(), Rotation}));
        require(ActiveCamera.Camera.setProjection(
            camera::Perspective{60, .1f, std::max(1000.0f, Extent * 10)}));
        require(World.setActiveCamera(ActiveCamera));
      }
      MouseCaptureRequested = false;
      require(Context.requests().requestMouseCapture(false));
      SpriteObject.reset();
      ClipIndex = 0;
      if (Kind == PreviewKind::Sprite) {
        const auto Object = take(World.objectByID("preview-asset"));
        if (Object) {
          SpriteObject = *Object;
          const auto State = take(World.sprite(*Object));
          const auto Sprite = take(Context.assets().sprite(State.Sprite));
          ClipNames.clear();
          for (const auto &Clip : Sprite->Clips)
            ClipNames.push_back(Clip.Name);
          if (!ClipNames.empty())
            require(World.playSprite(*Object, ClipNames.front()));
        }
      }
    } catch (const Failure &Exception) {
      throw std::runtime_error(Exception.Value.toString());
    }
  }

  Error present(application::PresentationContext &Context) override {
    const bool Capture =
        Kind != PreviewKind::Image && Kind != PreviewKind::Font &&
        Context.scene() && !Context.simulationPaused() &&
        Context.input().isMouseButtonDown(platform::input::MouseButton::Right);
    if (Capture == MouseCaptureRequested)
      return Error::success();
    if (auto Failure = Context.requests().requestMouseCapture(Capture))
      return Failure;
    MouseCaptureRequested = Capture;
    return Error::success();
  }

  void simulate(float Delta, application::SimulationContext &Context) override {
    if (Kind == PreviewKind::Image || Kind == PreviewKind::Font)
      return;
    try {
      auto Camera = take(Context.scene().activeCamera());
      const auto &Input = Context.input();
      if (Input.isMouseButtonDown(platform::input::MouseButton::Right)) {
        const auto Look = Input.mouseDelta();
        YawDegrees = std::remainder(YawDegrees - Look.first * .12f, 360.0f);
        PitchDegrees =
            std::clamp(PitchDegrees - Look.second * .12f, -85.0f, 85.0f);
        const auto Rotation =
            take(math::Quaternion::fromEulerDegrees(PitchDegrees, YawDegrees));
        require(Camera.Camera.setRotation(Rotation));
      }
      math::Vector3 LocalMovement;
      if (Input.isKeyDown(platform::input::KeyCode::W))
        LocalMovement.Z -= 1;
      if (Input.isKeyDown(platform::input::KeyCode::S))
        LocalMovement.Z += 1;
      if (Input.isKeyDown(platform::input::KeyCode::A))
        LocalMovement.X -= 1;
      if (Input.isKeyDown(platform::input::KeyCode::D))
        LocalMovement.X += 1;
      auto WorldMovement =
          take(math::rotate(Camera.Camera.rotation(), LocalMovement));
      if (Input.isKeyDown(platform::input::KeyCode::Q))
        WorldMovement.Y -= 1;
      if (Input.isKeyDown(platform::input::KeyCode::E))
        WorldMovement.Y += 1;
      if (math::dot(WorldMovement, WorldMovement) > 1)
        WorldMovement = take(math::normalized(WorldMovement));
      const bool Fast = Input.isKeyDown(platform::input::KeyCode::LeftShift) ||
                        Input.isKeyDown(platform::input::KeyCode::RightShift);
      const float Speed = Fast ? 12.0f : 3.0f;
      const auto Position =
          Camera.Camera.position() + WorldMovement * (Speed * Delta);
      require(Camera.Camera.setPosition(Position));
      require(Context.scene().setActiveCamera(Camera));
      if (SpriteObject && !ClipNames.empty() &&
          Input.isKeyPressed(platform::input::KeyCode::Space)) {
        ClipIndex = (ClipIndex + 1) % ClipNames.size();
        require(Context.scene().playSprite(*SpriteObject, ClipNames[ClipIndex],
                                           {true, 1, true}));
      }
    } catch (const Failure &Exception) {
      throw std::runtime_error(Exception.Value.toString());
    }
  }

  Error render(application::RenderContext &Context) override {
    return guard([&]() -> Error {
      auto &Screen = Context.screen();
      const auto &Viewport = Context.viewport();
      Screen.setCanvas(Viewport.WindowWidth, Viewport.WindowHeight);
      if (Kind == PreviewKind::Image) {
        const auto Texture = take(Context.persistentResources().texture(Asset));
        const auto Data = take(Context.assets().texture(Texture));
        const auto Image = take(Context.assets().image(Data->Image));
        const float ImageWidth = static_cast<float>(Image->Width);
        const float ImageHeight = static_cast<float>(Image->Height);
        const float Scale = std::min(Viewport.WindowWidth / ImageWidth,
                                     Viewport.WindowHeight / ImageHeight);
        const float Width = ImageWidth * Scale;
        const float Height = ImageHeight * Scale;
        renderer::Quad ImageQuad;
        ImageQuad.Bounds = {(Viewport.WindowWidth - Width) / 2,
                            (Viewport.WindowHeight - Height) / 2, Width,
                            Height};
        ImageQuad.Texture = Texture;
        Screen.quad(ImageQuad);
      }
      const auto Font = Kind == PreviewKind::Font
                            ? take(Context.persistentResources().font(Asset))
                            : take(Context.persistentResources().defaultFont());
      const auto FontData = take(Context.assets().font(Font));
      const std::string Text =
          Kind == PreviewKind::Font
              ? "TEngine font preview\nABCDEFGHIJKLMNOPQRSTUVWXYZ\nabcdefghijklmnopqrstuvwxyz\n0123456789 !?.,:;+-*/()[]\n"
          : Kind == PreviewKind::Image ? "Image preview | Esc: menu"
          : Kind == PreviewKind::Sprite
              ? "WASD: fly | Hold RMB: look | Q/E: down/up | Shift: faster | Space: sprite clip | Esc: menu"
              : "WASD: fly | Hold RMB: look | Q/E: down/up | Shift: faster | Esc: menu";
      const auto Layout = take(
          presentation::text::layout(*FontData, Text,
                                     {Kind == PreviewKind::Font ? 32.0f : 16.0f,
                                      Viewport.WindowWidth - 32}));
      require(presentation::text::draw(
          Screen, *FontData, Layout,
          {16, 16, Viewport.WindowWidth - 32, Viewport.WindowHeight - 32}));
      return Error::success();
    });
  }

private:
  vfs::Path Map;
  vfs::Path Asset;
  PreviewKind Kind;
  bool FitCamera;
  math::Vector3 Center;
  float Extent = 2;
  float YawDegrees = 0;
  float PitchDegrees = 0;
  bool MouseCaptureRequested = false;
  std::optional<scene::ObjectHandle> SpriteObject;
  std::vector<std::string> ClipNames;
  size_t ClipIndex = 0;
};
} // namespace

Expected<std::unique_ptr<Process>> startPreview(const Arguments &Args) {
  return guard([&]() -> Expected<std::unique_ptr<Process>> {
    const auto Program = take(platform::storage::executableDirectory()) /
#ifdef _WIN32
                         "tengine.exe";
#else
                         "tengine";
#endif
    ProcessOptions Options;
    Options.Program = Program;
    Options.WorkingDirectory = Args.ProjectDirectory;
    Options.Arguments = {"--project", utf8(Args.ProjectDirectory),
                         Args.Action == Command::MapPreview ? "map" : "asset",
                         "preview", Args.Subject};
    if (!Args.ConfigurationFile.empty()) {
      Options.Arguments.push_back("--config");
      Options.Arguments.push_back(
          utf8(detail::absolute(Args.ConfigurationFile)));
    }
    return Process::start(Options);
  });
}

int previewGraphics(const Project &Project, const Arguments &Args) {
  PreviewWorkspace Workspace;
  const auto Generated = Workspace.Directory / "generated";
  fs::create_directories(Generated);
  vfs::Options Mounts;
  Mounts.Mounts = {{vfs::MountKind::Directory, Project.AssetDirectory, {}},
                   {vfs::MountKind::Directory, Generated, {}}};
  auto Content = take(vfs::FileSystem::create(Mounts));
  vfs::Path MapPath;
  vfs::Path AssetPath;
  PreviewKind Kind = PreviewKind::Map;
  if (Args.Action == Command::MapPreview) {
    Arguments Validation = Args;
    Validation.MapID = Args.Subject;
    auto Compiled = validateContent(Project, Validation, Generated);
    printDiagnostics(Compiled.Diagnostics, false);
    if (!Compiled.valid())
      return 1;
    MapPath = findMap(Project, Args.Subject).SceneResource;
  } else {
    AssetPath = take(vfs::Path::parse(Args.Subject));
    auto Extension = physical(AssetPath.string()).extension().string();
    std::transform(
        Extension.begin(), Extension.end(), Extension.begin(),
        [](unsigned char Character) { return std::tolower(Character); });
    Kind = AssetPath.string().ends_with(".sprite.toml")  ? PreviewKind::Sprite
           : Extension == ".gltf" || Extension == ".glb" ? PreviewKind::Model
           : Extension == ".ttf" || Extension == ".otf"  ? PreviewKind::Font
                                                         : PreviewKind::Image;
    if (Kind == PreviewKind::Image &&
        (Extension == ".wav" || Extension == ".spv" || Extension == ".thex" ||
         Extension == ".tstory" || Extension == ".toml"))
      fail("asset has no graphical preview; use asset inspect");
    scene::HexMapSource Source;
    Source.ID = "preview";
    Source.Layout.Radius = .01f;
    scene::HexMaterial Floor;
    Floor.ID = "floor";
    scene::HexMaterial Wall;
    Wall.ID = "wall";
    Source.Materials = {Floor, Wall};
    Source.Cells = {{{0, 0}, {}}};
    MapPath = take(vfs::Path::parse("preview.thex"));
    auto Compiled = compileHexMap(Source, *Content, {"preview", MapPath});
    if (!Compiled.Output)
      fail("cannot create preview scene");
    require(writeHexMap(*Compiled.Output, Generated / "preview.thex"));
  }
  application::Options Options;
  Options.Title = "TEngine Preview - " + Args.Subject;
  Options.Assets.Content = Mounts;
  Options.Settings.Identity = {"TEngine", "Preview"};
  Options.Settings.OverridePath = Workspace.Directory / "settings.cfg";
  Options.Timing.RenderRate = 60;
  if (Kind == PreviewKind::Image)
    Options.PersistentResources.Resources.emplace_back(
        assets::TextureRequest{AssetPath, {}});
  if (Kind == PreviewKind::Font)
    Options.PersistentResources.Resources.emplace_back(
        assets::FontRequest{AssetPath, {}});
  bool FitCamera;
  {
    const auto Map = take(scene::loadHexMap(*Content, MapPath));
    FitCamera = !Map.DefaultCameraID.has_value();
  }
  PreviewGame Game(MapPath, AssetPath, Kind, FitCamera);
  return application::run(Game, Options);
}
} // namespace tengine::cli::detail

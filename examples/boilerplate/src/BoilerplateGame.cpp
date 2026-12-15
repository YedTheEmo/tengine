#include "BoilerplateGame.h"

#include "tengine/Application/Bindings.h"
#include "tengine/Application/DisplayState.h"
#include "tengine/Application/PresentationContext.h"
#include "tengine/Application/RenderContext.h"
#include "tengine/Application/Requests.h"
#include "tengine/Application/SceneContext.h"
#include "tengine/Application/SetupContext.h"
#include "tengine/Application/SimulationContext.h"
#include "tengine/Application/StoryIntegration.h"
#include "tengine/Assets/AssetManager.h"
#include "tengine/Assets/Manifest.h"
#include "tengine/Assets/Sprite/Sprite.h"
#include "tengine/Assets/VFS/VirtualFileSystem.h"
#include "tengine/Camera/Camera.h"
#include "tengine/Math/Math.h"
#include "tengine/Persistence/Persistence.h"
#include "tengine/Physics/CollisionResponse/Response.h"
#include "tengine/Presentation/Widgets/Widgets.h"
#include "tengine/Renderer/Render2D/Draw2D.h"
#include "tengine/Scene/Scene.h"
#include "tengine/Scene/SceneDefinition.h"
#include "tengine/Scene/Sprite.h"
#include "tengine/Story/StoryRuntime.h"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <iostream>
#include <memory>
#include <string>
#include <utility>
#include <variant>

namespace boilerplate {
using namespace tengine;

namespace {
/// Create scene-owned sprite data after its texture has loaded.
class RoomDefinition final : public scene::SceneDefinition {
public:
  RoomDefinition(assets::vfs::Path MapPath, assets::vfs::Path SpritePath,
                 assets::vfs::Path AudioPath)
      : MapPath(std::move(MapPath)), SpritePath(std::move(SpritePath)),
        AudioPath(std::move(AudioPath)) {}

  std::string name() const override { return MapPath.string(); }

  assets::vfs::Path mapResource() const override { return MapPath; }

  Expected<assets::AssetManifest> resources() const override {
    assets::AssetManifest Manifest;
    Manifest.Resources.emplace_back(assets::TextureRequest{SpritePath});
    Manifest.Resources.emplace_back(assets::AudioRequest{AudioPath});
    return Manifest;
  }

  Error initialize(scene::Scene &Scene,
                   assets::AssetScope &Resources) override {
    auto SpriteTexture = Resources.texture(SpritePath);
    if (!SpriteTexture)
      return SpriteTexture.takeError();

    // Both frames share one atlas and the scene's resource lifetime.
    assets::SpriteData SpriteData;
    SpriteData.Frames = {{.4f, {{*SpriteTexture, {0, 0, 32, 32}, false}}},
                         {.4f, {{*SpriteTexture, {32, 0, 32, 32}, false}}}};
    SpriteData.Clips = {{"idle", {0, 1}}};
    auto SpriteHandle = Resources.createSprite(std::move(SpriteData));
    if (!SpriteHandle)
      return SpriteHandle.takeError();

    auto SpriteMarker = Scene.marker("speaker");
    if (!SpriteMarker)
      return SpriteMarker.takeError();
    math::Transform SpritePose;
    SpritePose.Position = SpriteMarker->Position;
    scene::SpriteOptions SpriteOptions;
    SpriteOptions.Size = {1.4f, 1.8f};
    SpriteOptions.Orientation = scene::SpriteOrientation::Upright;
    SpriteOptions.Shading = scene::SpriteShading::AuthoredColor;
    auto SpriteObject =
        Scene.createSprite(*SpriteHandle, SpritePose, SpriteOptions);
    if (!SpriteObject)
      return SpriteObject.takeError();
    if (auto Failure = Scene.setObjectID(*SpriteObject, "speaker"))
      return Failure;
    return Scene.playSprite(*SpriteObject, "idle");
  }

  void shutdown(scene::Scene &) override {}

private:
  assets::vfs::Path MapPath;
  assets::vfs::Path SpritePath;
  assets::vfs::Path AudioPath;
};
} // namespace

Error BoilerplateGame::initialize(application::SetupContext &Context) {
  const auto &DefaultBindings = Context.settings().registry().Defaults;
  if (auto Failure =
          Context.bindings().setSimulationProfile(DefaultBindings, "game"))
    return Failure;

  // Saves restore the node-entry bank, then replay that node's instructions.
  persistence::Bank Defaults;
  if (auto Failure = Defaults.set("accepted", false))
    return Failure;
  if (auto Failure = Context.setBankDefaults(Defaults.snapshot()))
    return Failure;

  auto SpritePath = assets::vfs::Path::parse("textures/character.png");
  if (!SpritePath)
    return SpritePath.takeError();
  auto AudioPath = assets::vfs::Path::parse("audio/interaction.wav");
  if (!AudioPath)
    return AudioPath.takeError();

  // Replace the descriptor's map factories to add scene-owned sprites.
  for (const auto *SceneID : {"entrance", "chamber"}) {
    auto MapPath =
        assets::vfs::Path::parse(std::string("maps/") + SceneID + ".thex");
    if (!MapPath)
      return MapPath.takeError();
    auto CreateRoom = [MapPath = *MapPath, SpritePath = *SpritePath,
                       AudioPath =
                           *AudioPath](const persistence::BankSnapshot &)
        -> Expected<std::unique_ptr<scene::SceneDefinition>> {
      return std::unique_ptr<scene::SceneDefinition>(
          new RoomDefinition(MapPath, SpritePath, AudioPath));
    };
    if (auto Failure = Context.storyBindings().registerScene(
            SceneID, std::move(CreateRoom)))
      return Failure;
  }

  return Context.storyBindings().registerAction(
      "play_interaction",
      [AudioPath = *AudioPath](application::StoryActionContext &ActionContext,
                               const story::ActionInvocation &) -> Error {
        auto AudioHandle = ActionContext.sceneResources().audio(AudioPath);
        if (!AudioHandle)
          return AudioHandle.takeError();
        auto Playback = ActionContext.audio().play(*AudioHandle);
        if (!Playback)
          return Playback.takeError();
        return Error::success();
      });
}

Error BoilerplateGame::moveCamera(float DeltaTime,
                                  application::SimulationContext &Context) {
  auto ActiveCamera = Context.scene().activeCamera();
  if (!ActiveCamera)
    return ActiveCamera.takeError();
  auto &Camera = ActiveCamera->Camera;
  const auto LookDelta = Context.actions().vector("look");
  YawDegrees = std::remainder(YawDegrees - LookDelta.first, 360.f);
  PitchDegrees = std::clamp(PitchDegrees - LookDelta.second, -85.f, 85.f);
  auto Rotation = math::Quaternion::fromEulerDegrees(PitchDegrees, YawDegrees);
  if (!Rotation)
    return Rotation.takeError();
  if (auto Failure = Camera.setRotation(*Rotation))
    return Failure;

  // Move on the ground plane; camera forward is local -Z.
  auto Heading = math::Quaternion::fromEulerDegrees(0, YawDegrees);
  if (!Heading)
    return Heading.takeError();
  const auto Movement = Context.actions().vector("move");
  const math::Vector3 LocalMovement{Movement.first, 0, -Movement.second};
  auto WorldMovement = math::rotate(*Heading, LocalMovement);
  if (!WorldMovement)
    return WorldMovement.takeError();
  const auto Displacement = *WorldMovement * (3.f * DeltaTime);

  math::Transform CameraPose;
  CameraPose.Position = Camera.position();
  auto Response = physics::resolve(Context.physics(), physics::Sphere{.25f},
                                   CameraPose, Displacement);
  if (!Response)
    return Response.takeError();
  if (auto Failure = Camera.setPosition(Response->ResolvedPose.Position))
    return Failure;
  return Context.scene().setActiveCamera(*ActiveCamera);
}

void BoilerplateGame::simulate(float DeltaTime,
                               application::SimulationContext &Context) {
  if (auto Failure = moveCamera(DeltaTime, Context)) {
    std::cerr << Failure.toString() << '\n';
    Context.requests().requestQuit();
    return;
  }
  SimulationSeconds += DeltaTime;

  if (Context.actions().action("interact").Pressed &&
      Context.story().WaitingForEvent == "interact") {
    if (auto Failure = Context.publishStoryEvent({"interact", {}})) {
      std::cerr << Failure.toString() << '\n';
      Context.requests().requestQuit();
    }
  }
}

Error BoilerplateGame::present(application::PresentationContext &Context) {
  if (Context.displayState() != application::DisplayState::Playing)
    return Error::success();
  auto AcceptedValue = Context.bank().get("accepted");
  if (!AcceptedValue)
    return AcceptedValue.takeError();
  const auto *Accepted = std::get_if<bool>(&*AcceptedValue);
  if (!Accepted)
    return makeError("boilerplate: accepted must be a boolean");

  // The application owns the widget frame and consumes UI input first.
  auto &Widgets = Context.widgets();
  presentation::widgets::PanelOptions Panel;
  Panel.Width = 370;
  Widgets.beginPanel("status", Panel);
  Widgets.label("WASD: move | Mouse: look | Esc: pause");
  if (Context.story().WaitingForEvent == "interact")
    Widgets.label("Press E to speak to the keeper.");
  Widgets.label(*Accepted ? "Decision: accepted" : "Decision: not accepted");
  Widgets.label("Scene simulation: " +
                std::to_string(static_cast<int>(SimulationSeconds)) +
                " seconds");
  Widgets.endContainer();
  return Error::success();
}

Error BoilerplateGame::render(application::RenderContext &Context) {
  if (Context.displayState() != application::DisplayState::Playing ||
      Context.simulationPaused())
    return Error::success();
  auto &Screen = Context.screen();
  Screen.setCanvas(1280, 720);
  renderer::Quad Crosshair;
  Crosshair.Bounds = {638, 358, 4, 4};
  Crosshair.Tint = {.88f, .85f, .79f, 1};
  Screen.quad(Crosshair);
  return Error::success();
}

void BoilerplateGame::onSceneActivated(application::SceneContext &Context) {
  YawDegrees = 0;
  PitchDegrees = 0;
  SimulationSeconds = 0;
  auto ActiveCamera = Context.scene().activeCamera();
  if (!ActiveCamera) {
    std::cerr << ActiveCamera.takeError().toString() << '\n';
    Context.requests().requestQuit();
    return;
  }
  auto Failure = ActiveCamera->Camera.setView(
      camera::FirstPersonView{ActiveCamera->Camera.position(), {}});
  if (!Failure)
    Failure = Context.scene().setActiveCamera(*ActiveCamera);
  if (!Failure)
    Failure = Context.requests().requestMouseCapture(true);
  if (Failure) {
    std::cerr << Failure.toString() << '\n';
    Context.requests().requestQuit();
  }
}

void BoilerplateGame::onSceneLoadFailed(const Error &Failure) {
  std::cerr << Failure.toString() << '\n';
}
} // namespace boilerplate

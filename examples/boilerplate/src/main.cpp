#include "tengine/Application/Game.h"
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
  Options.Title = "boilerplate";
  tengine::persistence::Options Saves;
  Saves.Identity = {"TEngine", "boilerplate"};
  Saves.Content = {"boilerplate", "1"};
  Options.Persistence = Saves;
  Game Game;
  return tengine::application::run(Game, Argc, Argv, Options);
}

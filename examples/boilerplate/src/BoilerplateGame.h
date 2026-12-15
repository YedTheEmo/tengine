//==---------------- BoilerplateGame.h - Example callbacks -----------------==//
//
// A small story game using the engine's application callbacks.
//
//==------------------------------------------------------------------------==//

#ifndef TENGINE_EXAMPLES_BOILERPLATE_SRC_BOILERPLATEGAME_H
#define TENGINE_EXAMPLES_BOILERPLATE_SRC_BOILERPLATEGAME_H

#include "tengine/Application/Game.h"

namespace boilerplate {
class BoilerplateGame final : public tengine::application::Game {
public:
  tengine::Error
  initialize(tengine::application::SetupContext &Context) override;
  void simulate(float DeltaTime,
                tengine::application::SimulationContext &Context) override;
  tengine::Error
  present(tengine::application::PresentationContext &Context) override;
  tengine::Error render(tengine::application::RenderContext &Context) override;
  void onSceneActivated(tengine::application::SceneContext &Context) override;
  void onSceneLoadFailed(const tengine::Error &Failure) override;

private:
  tengine::Error moveCamera(float DeltaTime,
                            tengine::application::SimulationContext &Context);

  float YawDegrees = 0;
  float PitchDegrees = 0;
  double SimulationSeconds = 0;
};
} // namespace boilerplate

#endif // TENGINE_EXAMPLES_BOILERPLATE_SRC_BOILERPLATEGAME_H

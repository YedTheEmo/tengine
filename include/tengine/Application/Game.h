//==----------------------- Game.h - Game callbacks ------------------------==//
//
// Game callbacks called by the engine.
//
//==------------------------------------------------------------------------==//

#ifndef TENGINE_APPLICATION_GAME_H
#define TENGINE_APPLICATION_GAME_H

#include "tengine/Support/Error.h"

namespace tengine::application {
class SetupContext;
class SimulationContext;
class RenderContext;
class SceneContext;
class PresentationContext;
class Requests;

class Game {
public:
  virtual ~Game() = default;
  virtual Error initialize(SetupContext &Context);
  virtual Error newGame(Requests &Requests);
  virtual Error present(PresentationContext &Context);
  virtual void simulate(float DeltaTime, SimulationContext &Context) = 0;
  virtual Error render(RenderContext &Context);
  virtual void onSceneActivated(SceneContext &Context);
  virtual void onSceneLoadFailed(const Error &Failure);
  virtual void shutdown();
};
} // namespace tengine::application

#endif // TENGINE_APPLICATION_GAME_H

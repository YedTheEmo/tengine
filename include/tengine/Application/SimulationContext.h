//==--------------- SimulationContext.h - Simulation access ----------------==//
//
// Access scene state, input, and game data during fixed ticks.
//
//==------------------------------------------------------------------------==//

#ifndef TENGINE_APPLICATION_SIMULATIONCONTEXT_H
#define TENGINE_APPLICATION_SIMULATIONCONTEXT_H

#include "tengine/Application/AudioPlayback.h"
#include "tengine/Application/Requests.h"
#include "tengine/Assets/AssetManager.h"
#include "tengine/Persistence/Persistence.h"
#include "tengine/Platform/Input/Actions.h"
#include "tengine/Scene/Scene.h"
#include "tengine/Story/StoryRuntime.h"

namespace tengine::application {
class SimulationContext {
public:
  ~SimulationContext();
  SimulationContext(const SimulationContext &) = delete;
  SimulationContext &operator=(const SimulationContext &) = delete;
  const platform::input::InputSnapshot &input() const;
  const platform::input::ActionView &actions() const;
  scene::Scene &scene();
  persistence::Bank &bank();
  const persistence::Checkpoint *checkpoint() const;
  const story::Status &story() const;
  Error publishStoryEvent(story::Event Event);
  const physics::World &physics() const;
  const assets::AssetManager &assets() const;
  const assets::AssetScope &sceneResources() const;
  const assets::AssetScope &persistentResources() const;
  AudioPlayback &audio();
  Requests &requests();

private:
  friend class detail::Runtime;
  explicit SimulationContext(detail::Runtime &Owner);
  detail::Runtime &Owner;
};
} // namespace tengine::application

#endif // TENGINE_APPLICATION_SIMULATIONCONTEXT_H

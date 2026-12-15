//==--------------- SceneContext.h - Scene activation access ---------------==//
//
// Access the newly activated scene and its resources.
//
//==------------------------------------------------------------------------==//

#ifndef TENGINE_APPLICATION_SCENECONTEXT_H
#define TENGINE_APPLICATION_SCENECONTEXT_H

#include "tengine/Application/Requests.h"
#include "tengine/Assets/AssetManager.h"
#include "tengine/Persistence/Persistence.h"
#include "tengine/Scene/Scene.h"
#include "tengine/Story/StoryRuntime.h"

namespace tengine::application {
class SceneContext {
public:
  ~SceneContext();
  SceneContext(const SceneContext &) = delete;
  SceneContext &operator=(const SceneContext &) = delete;
  scene::Scene &scene();
  const persistence::Bank &bank() const;
  const story::Status &story() const;
  const assets::AssetManager &assets() const;
  const assets::AssetScope &sceneResources() const;
  const assets::AssetScope &persistentResources() const;
  Requests &requests();

private:
  friend class detail::Runtime;
  explicit SceneContext(detail::Runtime &Owner);
  detail::Runtime &Owner;
};
} // namespace tengine::application

#endif // TENGINE_APPLICATION_SCENECONTEXT_H

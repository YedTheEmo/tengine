//==------------------- SceneDefinition.h - Scene setup --------------------==//
//
// Declare a scene's map, resources, initialization, and shutdown.
//
//==------------------------------------------------------------------------==//

#ifndef TENGINE_SCENE_SCENEDEFINITION_H
#define TENGINE_SCENE_SCENEDEFINITION_H

#include "tengine/Assets/AssetManager.h"
#include "tengine/Scene/Scene.h"

#include <memory>
#include <string>

namespace tengine::scene {
class SceneDefinition {
public:
  static Expected<std::unique_ptr<SceneDefinition>>
  fromHexMap(const assets::vfs::Path &MapResource);
  virtual ~SceneDefinition() = default;
  virtual std::string name() const = 0;
  virtual assets::vfs::Path mapResource() const = 0;
  virtual Expected<assets::AssetManifest> resources() const = 0;
  virtual Error initialize(Scene &Scene, assets::AssetScope &Resources) = 0;
  virtual void shutdown(Scene &Scene) = 0;
};
} // namespace tengine::scene

#endif // TENGINE_SCENE_SCENEDEFINITION_H

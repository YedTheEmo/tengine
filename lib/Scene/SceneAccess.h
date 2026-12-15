#ifndef TENGINE_LIB_SCENE_SCENEACCESS_H
#define TENGINE_LIB_SCENE_SCENEACCESS_H

#include "tengine/Scene/SceneManager.h"

#include <functional>

namespace tengine::scene::detail {
struct LoadingHooks {
  std::function<Expected<assets::LoadProgress>(const Scene &,
                                               const assets::AssetScope &)>
      Upload;
  std::function<Error(assets::ScopeID)> Retire;
};

class SceneAccess {
public:
  static Expected<std::unique_ptr<SceneManager>>
  createManager(assets::AssetManager &Assets,
                const assets::vfs::FileSystem &Content, LoadingHooks Hooks,
                const TransitionOptions &Options = {});
  static Error request(SceneManager &Manager,
                       std::unique_ptr<SceneDefinition> Definition,
                       const assets::AssetManifest &ExtraResources = {},
                       std::optional<TransitionOptions> Options = {});
  static Error advance(SceneManager &Manager);
  static bool ready(const SceneManager &Manager);
  static Error commit(SceneManager &Manager);
  static Error cancel(SceneManager &Manager);
  static void abandon(SceneManager &Manager);
  static Error clear(SceneManager &Manager);
  static void beginTick(Scene &Scene);
  static void finishTick(Scene &Scene, float DeltaTime);
  static void resetInterpolation(Scene &Scene);
};
} // namespace tengine::scene::detail

#endif // TENGINE_LIB_SCENE_SCENEACCESS_H

//==------------------- SceneManager.h - Scene lifecycle -------------------==//
//
// Owns the active scene and tracks the next scene's loading.
//
//==------------------------------------------------------------------------==//

#ifndef TENGINE_SCENE_SCENEMANAGER_H
#define TENGINE_SCENE_SCENEMANAGER_H

#include "tengine/Scene/Loading.h"
#include "tengine/Scene/SceneDefinition.h"
#include "tengine/Scene/Transition.h"

#include <memory>
#include <optional>
#include <string>

namespace tengine::scene {
namespace detail {
class SceneAccess;
} // namespace detail

class SceneManager {
public:
  ~SceneManager();
  SceneManager(const SceneManager &) = delete;
  SceneManager &operator=(const SceneManager &) = delete;
  void setTransitionOptions(const TransitionOptions &Options);
  const TransitionOptions &transitionOptions() const;
  bool loading() const;
  const LoadingProgress &loadingProgress() const;
  Scene *active();
  const Scene *active() const;
  std::optional<SceneID> activeID() const;
  assets::AssetScope *activeResources();

private:
  friend class detail::SceneAccess;
  struct Impl;
  explicit SceneManager(std::unique_ptr<Impl> State);
  std::unique_ptr<Impl> State;
};
} // namespace tengine::scene

#endif // TENGINE_SCENE_SCENEMANAGER_H

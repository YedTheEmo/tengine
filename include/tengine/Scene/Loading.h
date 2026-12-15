//==--------------------- Loading.h - Loading progress ---------------------==//
//
// Reports the current scene-loading stage and progress.
//
//==------------------------------------------------------------------------==//

#ifndef TENGINE_SCENE_LOADING_H
#define TENGINE_SCENE_LOADING_H

#include "tengine/Assets/Asset.h"
#include "tengine/Support/Error.h"

#include <string>

namespace tengine::scene {
enum class LoadingStage {
  Idle,
  Releasing,
  ReadingMap,
  Preloading,
  Initializing,
  Uploading,
  Ready,
  Failed
};

struct LoadingProgress {
  std::string SceneName;
  LoadingStage Stage = LoadingStage::Idle;
  assets::LoadProgress Resources;
  Error Failure;
};
} // namespace tengine::scene

#endif // TENGINE_SCENE_LOADING_H

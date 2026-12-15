//==------------------- Transition.h - Scene transitions -------------------==//
//
// Decide when to release the previous scene during loading.
//
//==------------------------------------------------------------------------==//

#ifndef TENGINE_SCENE_TRANSITION_H
#define TENGINE_SCENE_TRANSITION_H

namespace tengine::scene {
enum class TransitionPolicy { ReleaseBeforeLoad, RetainUntilReady };

struct TransitionOptions {
  TransitionPolicy Policy = TransitionPolicy::ReleaseBeforeLoad;
};
} // namespace tengine::scene

#endif // TENGINE_SCENE_TRANSITION_H

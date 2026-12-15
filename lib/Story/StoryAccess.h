#ifndef TENGINE_LIB_STORY_STORYACCESS_H
#define TENGINE_LIB_STORY_STORYACCESS_H
#include "tengine/Story/StoryRuntime.h"

namespace tengine::story::detail {
class Access {
public:
  static Error recover(Interpreter &Interpreter);
};
} // namespace tengine::story::detail
#endif // TENGINE_LIB_STORY_STORYACCESS_H

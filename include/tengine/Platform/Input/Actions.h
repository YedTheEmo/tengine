//==----------------------- Actions.h - Mapped input -----------------------==//
//
// Read the current values of mapped actions.
//
//==------------------------------------------------------------------------==//

#ifndef TENGINE_PLATFORM_INPUT_ACTIONS_H
#define TENGINE_PLATFORM_INPUT_ACTIONS_H

#include "tengine/Platform/Input/ActionMap.h"

#include <memory>
#include <string>
#include <utility>

namespace tengine::platform::input {
class ActionView {
public:
  ActionState action(const std::string &Name) const;
  float axis(const std::string &Name) const;
  std::pair<float, float> vector(const std::string &Name) const;

private:
  friend class ActionMap;
  struct State;
  explicit ActionView(std::shared_ptr<const State> Data);
  std::shared_ptr<const State> Data;
};
} // namespace tengine::platform::input

#endif // TENGINE_PLATFORM_INPUT_ACTIONS_H

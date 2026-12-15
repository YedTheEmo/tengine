//==--------------------- ActionMap.h - Input bindings ---------------------==//
//
// Map physical controls to named game actions and axes.
//
//==------------------------------------------------------------------------==//

#ifndef TENGINE_PLATFORM_INPUT_ACTIONMAP_H
#define TENGINE_PLATFORM_INPUT_ACTIONMAP_H

#include "tengine/Platform/Input/Input.h"
#include "tengine/Support/Error.h"

#include <memory>
#include <string>
#include <vector>

namespace tengine::platform::input {
class ActionView;

struct ActionState {
  bool Down = false;
  bool Pressed = false;
  bool Released = false;
};

struct AxisBindings {
  std::vector<Button> Negative;
  std::vector<Button> Positive;
};
enum class MouseSource { Movement, Wheel };

struct MouseOptions {
  float Sensitivity = 1;
  bool InvertY = false;
};
enum class BindingKind { Action, Axis, Axis2D, MouseMovement, MouseWheel };

struct BindingDefinition {
  std::string Group;
  std::string Name;
  BindingKind Kind = BindingKind::Action;
  std::vector<Button> Buttons;
  AxisBindings X;
  AxisBindings Y;
  bool Normalize = true;
  MouseOptions Mouse;
};

using BindingProfile = std::vector<BindingDefinition>;
std::string buttonName(Button Control);
std::string buttonLabel(Button Control);
Expected<Button> buttonFromName(const std::string &Name);

class ActionMap {
public:
  ActionMap();
  ~ActionMap();
  ActionMap(const ActionMap &);
  ActionMap &operator=(const ActionMap &);
  ActionMap(ActionMap &&) noexcept;
  ActionMap &operator=(ActionMap &&) noexcept;
  BindingProfile exportBindings() const;
  Error importBindings(const BindingProfile &Bindings);
  Error addGroup(const std::string &Group);
  Error setAction(const std::string &Group, const std::string &Name,
                  std::vector<Button> Buttons);
  Error setAxis(const std::string &Group, const std::string &Name,
                AxisBindings Bindings);
  Error setAxis2D(const std::string &Group, const std::string &Name,
                  AxisBindings X, AxisBindings Y, bool Normalize = true);
  Error setMouse(const std::string &Group, const std::string &Name,
                 MouseSource Source, MouseOptions Options = {});
  Error removeBinding(const std::string &Group, const std::string &Name);
  Error setActiveGroup(const std::string &Group);
  void clearActiveGroup();
  const std::string &activeGroup() const;
  void update(const InputSnapshot &Input);
  ActionView view() const;
  void discardTransient(const InputSnapshot &Input);
  ActionState action(const std::string &Name) const;
  float axis(const std::string &Name) const;
  std::pair<float, float> vector(const std::string &Name) const;

private:
  struct Impl;
  std::unique_ptr<Impl> State;
};
} // namespace tengine::platform::input

#endif // TENGINE_PLATFORM_INPUT_ACTIONMAP_H

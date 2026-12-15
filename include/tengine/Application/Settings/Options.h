//==------------------ Options.h - Settings configuration ------------------==//
//
// Settings values, defaults, and configurable controls.
//
//==------------------------------------------------------------------------==//

#ifndef TENGINE_APPLICATION_SETTINGS_OPTIONS_H
#define TENGINE_APPLICATION_SETTINGS_OPTIONS_H

#include "tengine/Platform/Input/ActionMap.h"
#include "tengine/Platform/Storage/Storage.h"

#include <cstdint>
#include <filesystem>
#include <map>
#include <string>
#include <vector>

namespace tengine::application::settings {
enum class BindingSlot { Action, XNegative, XPositive, YNegative, YPositive };

struct Control {
  std::string ID;
  std::string Label;
  std::string Group;
  std::string Binding;
  BindingSlot Slot = BindingSlot::Action;
};

struct LookBinding {
  std::string Group;
  std::string Binding;
};

struct Registry {
  platform::input::BindingProfile Defaults;
  std::vector<Control> Controls;
  std::vector<LookBinding> LookBindings;
  std::vector<platform::input::Button> Reserved{
      platform::input::KeyCode::Escape};
};

struct Values {
  bool Fullscreen = false;
  uint32_t Width = 1280;
  uint32_t Height = 720;
  float MasterVolume = 1;
  float Sensitivity = 1;
  float PresentationScale = 1;
  bool InvertY = false;
  std::map<std::string, platform::input::Button> Bindings;
};

struct Options {
  platform::storage::Identity Identity = {"TEngine", "Game"};
  Values Defaults;
  Registry Controls;
  std::filesystem::path OverridePath;
};

} // namespace tengine::application::settings

#endif // TENGINE_APPLICATION_SETTINGS_OPTIONS_H

//==-------------------- Settings.h - Settings storage ---------------------==//
//
// Load, validate, and persist application settings.
//
//==------------------------------------------------------------------------==//

#ifndef TENGINE_APPLICATION_SETTINGS_SETTINGS_H
#define TENGINE_APPLICATION_SETTINGS_SETTINGS_H

#include "tengine/Application/Settings/Options.h"

#include <memory>

namespace tengine::application::settings {
class Store {
public:
  static Expected<std::unique_ptr<Store>> open(const Options &Options);
  ~Store();
  Store(const Store &) = delete;
  Store &operator=(const Store &) = delete;
  const Values &values() const;
  const Values &defaults() const;
  const Registry &registry() const;
  const std::vector<std::string> &warnings() const;
  const std::filesystem::path &path() const;
  Error validate(const Values &Draft) const;
  Expected<platform::input::BindingProfile> bindings(const Values &Draft) const;
  Error rebind(Values &Draft, const std::string &ControlID,
               platform::input::Button Button) const;
  Error save(const Values &Values);
  void rememberWindow(uint32_t Width, uint32_t Height);
  Error flushWindow();

private:
  struct Impl;
  explicit Store(std::unique_ptr<Impl> State);
  std::unique_ptr<Impl> State;
};
} // namespace tengine::application::settings

#endif // TENGINE_APPLICATION_SETTINGS_SETTINGS_H

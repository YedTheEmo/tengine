//==-------------------- Platform.h - Platform services --------------------==//
//
// Owns the platform services and their initialization.
//
//==------------------------------------------------------------------------==//

#ifndef TENGINE_PLATFORM_PLATFORM_H
#define TENGINE_PLATFORM_PLATFORM_H

#include "tengine/Platform/Audio/Audio.h"
#include "tengine/Platform/Input/Input.h"
#include "tengine/Platform/Window/Window.h"

#include <memory>

namespace tengine::platform {
struct Options {
  audio::Options Audio;
};

class Platform {
public:
  static Expected<std::unique_ptr<Platform>>
  create(const Options &Options = {});
  ~Platform();
  Platform(const Platform &) = delete;
  Platform &operator=(const Platform &) = delete;
  input::InputService &input();
  window::WindowService &windows();
  audio::AudioService &audio();

private:
  struct Impl;
  explicit Platform(std::unique_ptr<Impl> State);
  std::unique_ptr<Impl> State;
};
} // namespace tengine::platform

#endif // TENGINE_PLATFORM_PLATFORM_H

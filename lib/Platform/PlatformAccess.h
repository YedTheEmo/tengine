#ifndef TENGINE_LIB_PLATFORM_PLATFORMACCESS_H
#define TENGINE_LIB_PLATFORM_PLATFORMACCESS_H

#include "tengine/Platform/Input/Input.h"
#include "tengine/Platform/Window/Window.h"
#include "tengine/Support/Error.h"

#include <memory>
#include <vector>

struct SDL_Window;

namespace tengine::platform::detail {
class Access {
public:
  static input::InputSnapshot filter(const input::InputSnapshot &Input,
                                     bool Mouse, bool Keyboard,
                                     std::vector<input::Button> &Blocked);
  static Error initialize(window::WindowService &Windows);
  static void connect(window::WindowService &Windows,
                      std::shared_ptr<input::InputService> Input);
  static SDL_Window *nativeWindow(const window::Window &Window);
  static void beginPoll(input::InputService &Input);
  static void publish(input::InputService &Input);
  static void process(input::InputService &Input, const input::KeyEvent &Event);
  static void process(input::InputService &Input,
                      const input::MouseButtonEvent &Event);
  static void process(input::InputService &Input,
                      const input::MouseMoveEvent &Event);
  static void process(input::InputService &Input,
                      const input::MouseScrollEvent &Event);
};
} // namespace tengine::platform::detail

#endif // TENGINE_LIB_PLATFORM_PLATFORMACCESS_H

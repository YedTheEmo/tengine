//==--------------------- Window.h - Window management ---------------------==//
//
// Window creation, display settings, and event polling.
//
//==------------------------------------------------------------------------==//

#ifndef TENGINE_PLATFORM_WINDOW_WINDOW_H
#define TENGINE_PLATFORM_WINDOW_WINDOW_H

#include "tengine/Platform/Input/Events.h"
#include "tengine/Support/Error.h"

#include <cstdint>
#include <functional>
#include <memory>
#include <string>

namespace tengine::platform::detail {
class Access;
} // namespace tengine::platform::detail

namespace tengine::platform::window {
struct Options {
  std::string Title = "TEngine";
  uint32_t Width = 1280;
  uint32_t Height = 720;
  bool Fullscreen = false;
};

struct DisplayState {
  bool Fullscreen = false;
  uint32_t Width = 1280;
  uint32_t Height = 720;
};

struct Size {
  uint32_t Width = 0;
  uint32_t Height = 0;
};

struct Events {
  std::function<void(const input::KeyEvent &)> Key;
  std::function<void(const input::MouseButtonEvent &)> MouseButton;
  std::function<void(const input::MouseMoveEvent &)> MouseMove;
  std::function<void(const input::MouseScrollEvent &)> MouseScroll;
  std::function<void(bool)> FocusChanged;
  std::function<void(Size)> Resized;
  std::function<void()> CloseRequested;
};

struct EventSubscription {
  uint64_t Value = 0;
  bool operator==(const EventSubscription &) const = default;
};

class Window {
public:
  ~Window();
  Window(const Window &) = delete;
  Window &operator=(const Window &) = delete;

  Size logicalSize() const;
  Size drawableSize() const;

  bool focused() const;
  bool minimized() const;
  bool closeRequested() const;
  bool mouseCaptured() const;
  Error setMouseCaptured(bool Captured);

  DisplayState displayState() const;
  Error setDisplayState(const DisplayState &Display);

  EventSubscription subscribe(Events Callbacks);
  void unsubscribe(EventSubscription Subscription);

private:
  friend class detail::Access;
  friend class WindowService;
  struct Impl;
  explicit Window(std::unique_ptr<Impl> State);
  std::unique_ptr<Impl> State;
};

class WindowService {
public:
  WindowService();
  ~WindowService();
  WindowService(const WindowService &) = delete;
  WindowService &operator=(const WindowService &) = delete;

  Expected<std::unique_ptr<Window>> create(const Options &Options = {});
  void pollEvents();
  void waitEvents(double TimeoutSeconds);

private:
  friend class detail::Access;
  struct Impl;
  std::unique_ptr<Impl> State;
};
} // namespace tengine::platform::window

#endif // TENGINE_PLATFORM_WINDOW_WINDOW_H

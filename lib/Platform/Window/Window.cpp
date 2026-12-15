#include "tengine/Platform/Window/Window.h"

#include "PlatformAccess.h"
#include "SDLSession.h"

#include <algorithm>
#include <cassert>
#include <chrono>
#include <cmath>
#include <limits>
#include <map>
#include <optional>
#include <utility>
#include <vector>

namespace tengine::platform::window {

static input::KeyCode toTengineKey(SDL_Scancode Scancode) {
  switch (Scancode) {
  case SDL_SCANCODE_A:
    return input::KeyCode::A;
  case SDL_SCANCODE_B:
    return input::KeyCode::B;
  case SDL_SCANCODE_C:
    return input::KeyCode::C;
  case SDL_SCANCODE_D:
    return input::KeyCode::D;
  case SDL_SCANCODE_E:
    return input::KeyCode::E;
  case SDL_SCANCODE_F:
    return input::KeyCode::F;
  case SDL_SCANCODE_G:
    return input::KeyCode::G;
  case SDL_SCANCODE_H:
    return input::KeyCode::H;
  case SDL_SCANCODE_I:
    return input::KeyCode::I;
  case SDL_SCANCODE_J:
    return input::KeyCode::J;
  case SDL_SCANCODE_K:
    return input::KeyCode::K;
  case SDL_SCANCODE_L:
    return input::KeyCode::L;
  case SDL_SCANCODE_M:
    return input::KeyCode::M;
  case SDL_SCANCODE_N:
    return input::KeyCode::N;
  case SDL_SCANCODE_O:
    return input::KeyCode::O;
  case SDL_SCANCODE_P:
    return input::KeyCode::P;
  case SDL_SCANCODE_Q:
    return input::KeyCode::Q;
  case SDL_SCANCODE_R:
    return input::KeyCode::R;
  case SDL_SCANCODE_S:
    return input::KeyCode::S;
  case SDL_SCANCODE_T:
    return input::KeyCode::T;
  case SDL_SCANCODE_U:
    return input::KeyCode::U;
  case SDL_SCANCODE_V:
    return input::KeyCode::V;
  case SDL_SCANCODE_W:
    return input::KeyCode::W;
  case SDL_SCANCODE_X:
    return input::KeyCode::X;
  case SDL_SCANCODE_Y:
    return input::KeyCode::Y;
  case SDL_SCANCODE_Z:
    return input::KeyCode::Z;

  case SDL_SCANCODE_0:
    return input::KeyCode::Num0;
  case SDL_SCANCODE_1:
    return input::KeyCode::Num1;
  case SDL_SCANCODE_2:
    return input::KeyCode::Num2;
  case SDL_SCANCODE_3:
    return input::KeyCode::Num3;
  case SDL_SCANCODE_4:
    return input::KeyCode::Num4;
  case SDL_SCANCODE_5:
    return input::KeyCode::Num5;
  case SDL_SCANCODE_6:
    return input::KeyCode::Num6;
  case SDL_SCANCODE_7:
    return input::KeyCode::Num7;
  case SDL_SCANCODE_8:
    return input::KeyCode::Num8;
  case SDL_SCANCODE_9:
    return input::KeyCode::Num9;

  case SDL_SCANCODE_ESCAPE:
    return input::KeyCode::Escape;
  case SDL_SCANCODE_RETURN:
    return input::KeyCode::Enter;
  case SDL_SCANCODE_TAB:
    return input::KeyCode::Tab;
  case SDL_SCANCODE_BACKSPACE:
    return input::KeyCode::Backspace;
  case SDL_SCANCODE_INSERT:
    return input::KeyCode::Insert;
  case SDL_SCANCODE_DELETE:
    return input::KeyCode::Delete;
  case SDL_SCANCODE_SPACE:
    return input::KeyCode::Space;
  case SDL_SCANCODE_PAGEUP:
    return input::KeyCode::PageUp;
  case SDL_SCANCODE_PAGEDOWN:
    return input::KeyCode::PageDown;
  case SDL_SCANCODE_HOME:
    return input::KeyCode::Home;
  case SDL_SCANCODE_END:
    return input::KeyCode::End;

  case SDL_SCANCODE_LEFT:
    return input::KeyCode::Left;
  case SDL_SCANCODE_RIGHT:
    return input::KeyCode::Right;
  case SDL_SCANCODE_UP:
    return input::KeyCode::Up;
  case SDL_SCANCODE_DOWN:
    return input::KeyCode::Down;

  case SDL_SCANCODE_LSHIFT:
    return input::KeyCode::LeftShift;
  case SDL_SCANCODE_RSHIFT:
    return input::KeyCode::RightShift;
  case SDL_SCANCODE_LCTRL:
    return input::KeyCode::LeftCtrl;
  case SDL_SCANCODE_RCTRL:
    return input::KeyCode::RightCtrl;
  case SDL_SCANCODE_LALT:
    return input::KeyCode::LeftAlt;
  case SDL_SCANCODE_RALT:
    return input::KeyCode::RightAlt;
  case SDL_SCANCODE_LGUI:
    return input::KeyCode::LeftSuper;
  case SDL_SCANCODE_RGUI:
    return input::KeyCode::RightSuper;

  case SDL_SCANCODE_F1:
    return input::KeyCode::F1;
  case SDL_SCANCODE_F2:
    return input::KeyCode::F2;
  case SDL_SCANCODE_F3:
    return input::KeyCode::F3;
  case SDL_SCANCODE_F4:
    return input::KeyCode::F4;
  case SDL_SCANCODE_F5:
    return input::KeyCode::F5;
  case SDL_SCANCODE_F6:
    return input::KeyCode::F6;
  case SDL_SCANCODE_F7:
    return input::KeyCode::F7;
  case SDL_SCANCODE_F8:
    return input::KeyCode::F8;
  case SDL_SCANCODE_F9:
    return input::KeyCode::F9;
  case SDL_SCANCODE_F10:
    return input::KeyCode::F10;
  case SDL_SCANCODE_F11:
    return input::KeyCode::F11;
  case SDL_SCANCODE_F12:
    return input::KeyCode::F12;

  case SDL_SCANCODE_KP_0:
    return input::KeyCode::Kp0;
  case SDL_SCANCODE_KP_1:
    return input::KeyCode::Kp1;
  case SDL_SCANCODE_KP_2:
    return input::KeyCode::Kp2;
  case SDL_SCANCODE_KP_3:
    return input::KeyCode::Kp3;
  case SDL_SCANCODE_KP_4:
    return input::KeyCode::Kp4;
  case SDL_SCANCODE_KP_5:
    return input::KeyCode::Kp5;
  case SDL_SCANCODE_KP_6:
    return input::KeyCode::Kp6;
  case SDL_SCANCODE_KP_7:
    return input::KeyCode::Kp7;
  case SDL_SCANCODE_KP_8:
    return input::KeyCode::Kp8;
  case SDL_SCANCODE_KP_9:
    return input::KeyCode::Kp9;
  case SDL_SCANCODE_KP_ENTER:
    return input::KeyCode::KpEnter;
  case SDL_SCANCODE_KP_PLUS:
    return input::KeyCode::KpPlus;
  case SDL_SCANCODE_KP_MINUS:
    return input::KeyCode::KpMinus;
  case SDL_SCANCODE_KP_MULTIPLY:
    return input::KeyCode::KpMultiply;
  case SDL_SCANCODE_KP_DIVIDE:
    return input::KeyCode::KpDivide;

  default:
    return input::KeyCode::Unknown;
  }
}

static input::MouseButton toTengineMouseButton(Uint8 Button) {
  switch (Button) {
  case SDL_BUTTON_LEFT:
    return input::MouseButton::Left;
  case SDL_BUTTON_MIDDLE:
    return input::MouseButton::Middle;
  case SDL_BUTTON_RIGHT:
    return input::MouseButton::Right;
  case SDL_BUTTON_X1:
    return input::MouseButton::X1;
  case SDL_BUTTON_X2:
    return input::MouseButton::X2;
  default:
    return input::MouseButton::Unknown;
  }
}

namespace {
struct WindowData {
  std::shared_ptr<detail::SDLSession> Session;
  std::shared_ptr<input::InputService> Input;
  SDL_Window *Native = nullptr;
  uint32_t WindowedWidth = 0;
  uint32_t WindowedHeight = 0;
  bool CloseRequested = false;
  uint64_t NextSubscription = 0;
  std::map<uint64_t, Events> Subscribers;

  ~WindowData() { destroy(); }

  void destroy() {
    if (Native) {
      assert(SDL_IsMainThread());
      Input->releaseAll();
      SDL_DestroyWindow(Native);
      Native = nullptr;
    }
    Subscribers.clear();
  }

  Size logicalSize() const {
    int Width = 0;
    int Height = 0;
    if (Native)
      SDL_GetWindowSize(Native, &Width, &Height);
    return {static_cast<uint32_t>(std::max(Width, 0)),
            static_cast<uint32_t>(std::max(Height, 0))};
  }

  template <typename F> void notify(F Invoke) {
    // Copy subscriber IDs so callbacks can change subscriptions safely.
    std::vector<uint64_t> IDs;
    for (const auto &[ID, Callbacks] : Subscribers)
      IDs.push_back(ID);
    for (const auto ID : IDs) {
      if (!Native)
        break;
      auto Subscriber = Subscribers.find(ID);
      if (Subscriber != Subscribers.end()) {
        const Events Copy = Subscriber->second;
        Invoke(Copy);
      }
    }
  }
};
} // namespace

static std::weak_ptr<WindowData> LiveWindow;

static void close(const std::shared_ptr<WindowData> &Window) {
  if (Window->CloseRequested)
    return;
  Window->CloseRequested = true;
  Window->notify([](const Events &Callbacks) {
    if (Callbacks.CloseRequested)
      Callbacks.CloseRequested();
  });
}

static void dispatch(const std::shared_ptr<WindowData> &Window,
                     const SDL_Event &Event) {
  if (!Window || !Window->Native)
    return;
  if (Event.type == SDL_EVENT_QUIT) {
    close(Window);
    return;
  }
  const auto WindowID = SDL_GetWindowID(Window->Native);
  switch (Event.type) {
  case SDL_EVENT_WINDOW_CLOSE_REQUESTED:
    if (Event.window.windowID == WindowID)
      close(Window);
    break;
  case SDL_EVENT_WINDOW_FOCUS_LOST:
  case SDL_EVENT_WINDOW_FOCUS_GAINED: {
    if (Event.window.windowID != WindowID)
      break;
    const bool Focused = Event.type == SDL_EVENT_WINDOW_FOCUS_GAINED;
    if (!Focused) {
      // Release held controls on focus loss so they do not stay down.
      Window->Input->releaseAll();
      if (!SDL_SetWindowRelativeMouseMode(Window->Native, false))
        SDL_LogError(SDL_LOG_CATEGORY_APPLICATION, "%s", SDL_GetError());
      Window->Input->clearMouseDelta();
    }
    Window->notify([&](const Events &Callbacks) {
      if (Callbacks.FocusChanged)
        Callbacks.FocusChanged(Focused);
    });
    break;
  }
  case SDL_EVENT_WINDOW_RESIZED:
  case SDL_EVENT_WINDOW_PIXEL_SIZE_CHANGED:
    if (Event.window.windowID == WindowID) {
      const auto Size = Window->logicalSize();
      if (!(SDL_GetWindowFlags(Window->Native) & SDL_WINDOW_FULLSCREEN)) {
        Window->WindowedWidth = Size.Width;
        Window->WindowedHeight = Size.Height;
      }
      Window->notify([&](const Events &Callbacks) {
        if (Callbacks.Resized)
          Callbacks.Resized(Size);
      });
    }
    break;
  case SDL_EVENT_KEY_DOWN:
  case SDL_EVENT_KEY_UP: {
    if (Event.key.windowID != WindowID ||
        !(SDL_GetWindowFlags(Window->Native) & SDL_WINDOW_INPUT_FOCUS))
      break;
    const input::KeyEvent Key{toTengineKey(Event.key.scancode), Event.key.down,
                              Event.key.repeat, Event.key.mod};
    if (Key.Key == input::KeyCode::Unknown)
      break;
    detail::Access::process(*Window->Input, Key);
    Window->notify([&](const Events &Callbacks) {
      if (Callbacks.Key)
        Callbacks.Key(Key);
    });
    break;
  }
  case SDL_EVENT_MOUSE_BUTTON_DOWN:
  case SDL_EVENT_MOUSE_BUTTON_UP: {
    if (Event.button.windowID != WindowID ||
        !(SDL_GetWindowFlags(Window->Native) & SDL_WINDOW_INPUT_FOCUS))
      break;
    const input::MouseButtonEvent Button{
        toTengineMouseButton(Event.button.button), Event.button.down,
        Event.button.x, Event.button.y};
    if (Button.Button == input::MouseButton::Unknown)
      break;
    detail::Access::process(*Window->Input, Button);
    Window->notify([&](const Events &Callbacks) {
      if (Callbacks.MouseButton)
        Callbacks.MouseButton(Button);
    });
    break;
  }
  case SDL_EVENT_MOUSE_MOTION: {
    if (Event.motion.windowID != WindowID ||
        !(SDL_GetWindowFlags(Window->Native) & SDL_WINDOW_INPUT_FOCUS))
      break;
    const input::MouseMoveEvent Motion{Event.motion.x, Event.motion.y,
                                       Event.motion.xrel, Event.motion.yrel};
    detail::Access::process(*Window->Input, Motion);
    Window->notify([&](const Events &Callbacks) {
      if (Callbacks.MouseMove)
        Callbacks.MouseMove(Motion);
    });
    break;
  }
  case SDL_EVENT_MOUSE_WHEEL: {
    if (Event.wheel.windowID != WindowID ||
        !(SDL_GetWindowFlags(Window->Native) & SDL_WINDOW_INPUT_FOCUS))
      break;
    const float Sign = Event.wheel.direction == SDL_MOUSEWHEEL_FLIPPED ? -1 : 1;
    const input::MouseScrollEvent Scroll{Event.wheel.x * Sign,
                                         Event.wheel.y * Sign};
    detail::Access::process(*Window->Input, Scroll);
    Window->notify([&](const Events &Callbacks) {
      if (Callbacks.MouseScroll)
        Callbacks.MouseScroll(Scroll);
    });
    break;
  }
  default:
    break;
  }
}

struct Window::Impl {
  std::shared_ptr<WindowData> Data;
};

struct WindowService::Impl {
  std::shared_ptr<detail::SDLSession> Session;
  std::shared_ptr<input::InputService> Input =
      std::make_shared<input::InputService>();
  std::weak_ptr<WindowData> Window;
  std::optional<SDL_Event> WaitedEvent;
  bool Polling = false;

  Error initialize() {
    if (!Session) {
      auto Created = detail::SDLSession::create(SDL_INIT_VIDEO);
      if (!Created)
        return Created.takeError();
      Session = std::move(*Created);
    }
    if (!SDL_IsMainThread())
      return makeError("tengine: window services require the main thread");
    return Error::success();
  }
};

Window::Window(std::unique_ptr<Impl> State) : State(std::move(State)) {}

Window::~Window() { State->Data->destroy(); }

Size Window::logicalSize() const { return State->Data->logicalSize(); }

Size Window::drawableSize() const {
  if (minimized())
    return {};
  int Width = 0;
  int Height = 0;
  SDL_GetWindowSizeInPixels(State->Data->Native, &Width, &Height);
  return {static_cast<uint32_t>(std::max(Width, 0)),
          static_cast<uint32_t>(std::max(Height, 0))};
}

bool Window::focused() const {
  return (SDL_GetWindowFlags(State->Data->Native) & SDL_WINDOW_INPUT_FOCUS) !=
         0;
}

bool Window::minimized() const {
  return (SDL_GetWindowFlags(State->Data->Native) & SDL_WINDOW_MINIMIZED) != 0;
}

bool Window::closeRequested() const { return State->Data->CloseRequested; }

bool Window::mouseCaptured() const {
  return SDL_GetWindowRelativeMouseMode(State->Data->Native);
}

Error Window::setMouseCaptured(bool Captured) {
  assert(SDL_IsMainThread());
  if (Captured && !focused())
    return makeError(
        "tengine: cannot capture the mouse in an unfocused window");
  if (mouseCaptured() == Captured)
    return Error::success();
  if (!SDL_SetWindowRelativeMouseMode(State->Data->Native, Captured))
    return detail::sdlError("cannot change mouse capture");
  State->Data->Input->clearMouseDelta();
  return Error::success();
}

DisplayState Window::displayState() const {
  auto &Data = *State->Data;
  const bool Fullscreen =
      (SDL_GetWindowFlags(Data.Native) & SDL_WINDOW_FULLSCREEN) != 0;
  if (!Fullscreen) {
    const auto Size = logicalSize();
    Data.WindowedWidth = Size.Width;
    Data.WindowedHeight = Size.Height;
  }
  return {Fullscreen, Data.WindowedWidth, Data.WindowedHeight};
}

Error Window::setDisplayState(const DisplayState &Display) {
  assert(SDL_IsMainThread());
  if (!Display.Width || !Display.Height || Display.Width > 16384 ||
      Display.Height > 16384)
    return makeError("tengine: invalid windowed dimensions");
  const auto Previous = displayState();
  auto *Native = State->Data->Native;
  auto Apply = [&](const DisplayState &Value) {
    if (!SDL_SetWindowFullscreenMode(Native, nullptr) ||
        !SDL_SetWindowFullscreen(Native, Value.Fullscreen) ||
        !SDL_SyncWindow(Native))
      return false;
    if (!Value.Fullscreen &&
        (!SDL_SetWindowSize(Native, static_cast<int>(Value.Width),
                            static_cast<int>(Value.Height)) ||
         !SDL_SyncWindow(Native)))
      return false;
    return ((SDL_GetWindowFlags(Native) & SDL_WINDOW_FULLSCREEN) != 0) ==
           Value.Fullscreen;
  };

  // Restore the previous display settings if applying these fails.
  if (!Apply(Display)) {
    const auto Failure = detail::sdlError("display change rejected");
    if (!Apply(Previous))
      return makeError(Failure.toString() +
                       "; display restoration also failed");
    return Failure;
  }
  State->Data->WindowedWidth = Display.Width;
  State->Data->WindowedHeight = Display.Height;
  return Error::success();
}

EventSubscription Window::subscribe(Events Callbacks) {
  const auto ID = ++State->Data->NextSubscription;
  State->Data->Subscribers.emplace(ID, std::move(Callbacks));
  return {ID};
}

void Window::unsubscribe(EventSubscription Subscription) {
  State->Data->Subscribers.erase(Subscription.Value);
}

WindowService::WindowService() : State(std::make_unique<Impl>()) {}

WindowService::~WindowService() = default;

Expected<std::unique_ptr<Window>>
WindowService::create(const Options &Options) {
  if (!Options.Width || !Options.Height || Options.Width > 16384 ||
      Options.Height > 16384)
    return makeError("tengine: invalid window dimensions");
  if (auto Failure = State->initialize())
    return Failure;
  if (auto Existing = LiveWindow.lock(); Existing && Existing->Native)
    return makeError("tengine: only one live game window is supported");

  auto Data = std::make_shared<WindowData>();
  Data->Session = State->Session;
  Data->Input = State->Input;
  Data->WindowedWidth = Options.Width;
  Data->WindowedHeight = Options.Height;
  Data->Native = SDL_CreateWindow(
      Options.Title.c_str(), static_cast<int>(Options.Width),
      static_cast<int>(Options.Height),
      SDL_WINDOW_VULKAN | SDL_WINDOW_RESIZABLE | SDL_WINDOW_HIGH_PIXEL_DENSITY);
  if (!Data->Native)
    return detail::sdlError("cannot create window");
  auto WindowState = std::make_unique<Window::Impl>();
  WindowState->Data = Data;
  auto Result = std::unique_ptr<Window>(new Window(std::move(WindowState)));
  if (Options.Fullscreen)
    if (auto Failure =
            Result->setDisplayState({true, Options.Width, Options.Height}))
      return Failure;

  Data->Input->reset();
  State->WaitedEvent.reset();
  State->Window = Data;
  LiveWindow = Data;
  return Result;
}

void WindowService::pollEvents() {
  if (!State->Session || State->Polling)
    return;
  assert(SDL_IsMainThread());
  State->Polling = true;
  const auto Input = State->Input;
  detail::Access::beginPoll(*Input);

  // Publish input when polling finishes, including on an early return.
  struct PollScope {
    input::InputService &Input;
    bool &Polling;

    ~PollScope() {
      detail::Access::publish(Input);
      Polling = false;
    }
  } Scope{*Input, State->Polling};

  auto Window = State->Window.lock();
  if (!Window || !Window->Native)
    return;
  SDL_Event Event;

  // Process the event saved by waitEvents() before polling the rest.
  if (State->WaitedEvent) {
    Event = *State->WaitedEvent;
    State->WaitedEvent.reset();
    dispatch(Window, Event);
  }

  while (Window->Native && SDL_PollEvent(&Event))
    dispatch(Window, Event);
}

void WindowService::waitEvents(double TimeoutSeconds) {
  if (!State->Session || State->WaitedEvent || State->Polling ||
      std::isnan(TimeoutSeconds) || TimeoutSeconds <= 0)
    return;
  const auto Window = State->Window.lock();
  if (!Window || !Window->Native)
    return;
  assert(SDL_IsMainThread());
  SDL_Event Event;
  if (std::isinf(TimeoutSeconds)) {
    if (SDL_WaitEvent(&Event))
      State->WaitedEvent = Event;
    return;
  }

  // Recheck elapsed time when a long wait needs multiple timeout calls.
  const auto Start = std::chrono::steady_clock::now();
  double Remaining = TimeoutSeconds;
  while (Remaining > 0) {
    const auto Milliseconds = static_cast<Sint32>(std::ceil(
        std::min(Remaining * 1000,
                 static_cast<double>(std::numeric_limits<Sint32>::max()))));
    if (SDL_WaitEventTimeout(&Event, Milliseconds)) {
      State->WaitedEvent = Event;
      return;
    }
    const double Elapsed =
        std::chrono::duration<double>(std::chrono::steady_clock::now() - Start)
            .count();
    Remaining = TimeoutSeconds - Elapsed;
  }
}
} // namespace tengine::platform::window

namespace tengine::platform::detail {
Error Access::initialize(window::WindowService &Windows) {
  return Windows.State->initialize();
}

void Access::connect(window::WindowService &Windows,
                     std::shared_ptr<input::InputService> Input) {
  Windows.State->Input = std::move(Input);
}

SDL_Window *Access::nativeWindow(const window::Window &Window) {
  return Window.State->Data->Native;
}
} // namespace tengine::platform::detail

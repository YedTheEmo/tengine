//==----------------------- Events.h - Input events ------------------------==//
//
// Input transitions and window event data.
//
//==------------------------------------------------------------------------==//

#ifndef TENGINE_PLATFORM_INPUT_EVENTS_H
#define TENGINE_PLATFORM_INPUT_EVENTS_H

#include "tengine/Platform/Input/KeyCode.h"

#include <cstdint>

namespace tengine::platform::input {

struct Button {
  KeyCode Key = KeyCode::Unknown;
  MouseButton Mouse = MouseButton::Unknown;

  Button() = default;

  Button(KeyCode Key) : Key(Key) {}

  Button(MouseButton Mouse) : Mouse(Mouse) {}

  bool operator==(const Button &) const = default;
  bool isValid() const;
};

struct ButtonTransition {
  Button Control;
  bool Down = false;
  uint64_t Sequence = 0;
  float X = 0;
  float Y = 0;
};

struct KeyEvent {
  KeyCode Key = KeyCode::Unknown;
  bool Pressed = false;
  bool Repeat = false;
  uint32_t Modifiers = 0;
};

struct MouseButtonEvent {
  MouseButton Button = MouseButton::Unknown;
  bool Pressed = false;
  float X = 0.0f;
  float Y = 0.0f;
};

struct MouseMoveEvent {
  float X = 0.0f;
  float Y = 0.0f;
  float DeltaX = 0.0f;
  float DeltaY = 0.0f;
};

struct MouseScrollEvent {
  float ScrollX = 0.0f;
  float ScrollY = 0.0f;
};

struct WindowResizeEvent {
  uint32_t Width = 0;
  uint32_t Height = 0;
};

} // namespace tengine::platform::input

#endif // TENGINE_PLATFORM_INPUT_EVENTS_H

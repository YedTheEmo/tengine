//==------------------- KeyCode.h - Control identifiers --------------------==//
//
// Keyboard and mouse button identifiers.
//
//==------------------------------------------------------------------------==//

#ifndef TENGINE_PLATFORM_INPUT_KEYCODE_H
#define TENGINE_PLATFORM_INPUT_KEYCODE_H

#include <cstdint>

namespace tengine::platform::input {

enum class KeyCode : uint32_t {
  Unknown = 0,

  A = 1,
  B,
  C,
  D,
  E,
  F,
  G,
  H,
  I,
  J,
  K,
  L,
  M,
  N,
  O,
  P,
  Q,
  R,
  S,
  T,
  U,
  V,
  W,
  X,
  Y,
  Z,

  Num0,
  Num1,
  Num2,
  Num3,
  Num4,
  Num5,
  Num6,
  Num7,
  Num8,
  Num9,

  F1,
  F2,
  F3,
  F4,
  F5,
  F6,
  F7,
  F8,
  F9,
  F10,
  F11,
  F12,

  Escape,
  Enter,
  Tab,
  Backspace,
  Insert,
  Delete,
  Space,
  PageUp,
  PageDown,
  Home,
  End,

  Left,
  Right,
  Up,
  Down,

  LeftShift,
  RightShift,
  LeftCtrl,
  RightCtrl,
  LeftAlt,
  RightAlt,
  LeftSuper,
  RightSuper,

  Kp0,
  Kp1,
  Kp2,
  Kp3,
  Kp4,
  Kp5,
  Kp6,
  Kp7,
  Kp8,
  Kp9,
  KpEnter,
  KpPlus,
  KpMinus,
  KpMultiply,
  KpDivide,

  Count
};

enum class MouseButton : uint32_t {
  Unknown = 0,
  Left = 1,
  Middle = 2,
  Right = 3,
  X1 = 4,
  X2 = 5,

  Count
};

} // namespace tengine::platform::input

#endif // TENGINE_PLATFORM_INPUT_KEYCODE_H

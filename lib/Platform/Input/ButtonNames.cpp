#include "tengine/Platform/Input/ActionMap.h"

#include <cctype>

namespace tengine::platform::input {

namespace {
struct NamedButton {
  Button Value;
  const char *Name;
};
} // namespace

static const NamedButton Names[] = {
    {KeyCode::A, "Key.A"},
    {KeyCode::B, "Key.B"},
    {KeyCode::C, "Key.C"},
    {KeyCode::D, "Key.D"},
    {KeyCode::E, "Key.E"},
    {KeyCode::F, "Key.F"},
    {KeyCode::G, "Key.G"},
    {KeyCode::H, "Key.H"},
    {KeyCode::I, "Key.I"},
    {KeyCode::J, "Key.J"},
    {KeyCode::K, "Key.K"},
    {KeyCode::L, "Key.L"},
    {KeyCode::M, "Key.M"},
    {KeyCode::N, "Key.N"},
    {KeyCode::O, "Key.O"},
    {KeyCode::P, "Key.P"},
    {KeyCode::Q, "Key.Q"},
    {KeyCode::R, "Key.R"},
    {KeyCode::S, "Key.S"},
    {KeyCode::T, "Key.T"},
    {KeyCode::U, "Key.U"},
    {KeyCode::V, "Key.V"},
    {KeyCode::W, "Key.W"},
    {KeyCode::X, "Key.X"},
    {KeyCode::Y, "Key.Y"},
    {KeyCode::Z, "Key.Z"},
    {KeyCode::Num0, "Key.Num0"},
    {KeyCode::Num1, "Key.Num1"},
    {KeyCode::Num2, "Key.Num2"},
    {KeyCode::Num3, "Key.Num3"},
    {KeyCode::Num4, "Key.Num4"},
    {KeyCode::Num5, "Key.Num5"},
    {KeyCode::Num6, "Key.Num6"},
    {KeyCode::Num7, "Key.Num7"},
    {KeyCode::Num8, "Key.Num8"},
    {KeyCode::Num9, "Key.Num9"},
    {KeyCode::F1, "Key.F1"},
    {KeyCode::F2, "Key.F2"},
    {KeyCode::F3, "Key.F3"},
    {KeyCode::F4, "Key.F4"},
    {KeyCode::F5, "Key.F5"},
    {KeyCode::F6, "Key.F6"},
    {KeyCode::F7, "Key.F7"},
    {KeyCode::F8, "Key.F8"},
    {KeyCode::F9, "Key.F9"},
    {KeyCode::F10, "Key.F10"},
    {KeyCode::F11, "Key.F11"},
    {KeyCode::F12, "Key.F12"},
    {KeyCode::Escape, "Key.Escape"},
    {KeyCode::Enter, "Key.Enter"},
    {KeyCode::Tab, "Key.Tab"},
    {KeyCode::Backspace, "Key.Backspace"},
    {KeyCode::Insert, "Key.Insert"},
    {KeyCode::Delete, "Key.Delete"},
    {KeyCode::Space, "Key.Space"},
    {KeyCode::PageUp, "Key.PageUp"},
    {KeyCode::PageDown, "Key.PageDown"},
    {KeyCode::Home, "Key.Home"},
    {KeyCode::End, "Key.End"},
    {KeyCode::Left, "Key.Left"},
    {KeyCode::Right, "Key.Right"},
    {KeyCode::Up, "Key.Up"},
    {KeyCode::Down, "Key.Down"},
    {KeyCode::LeftShift, "Key.LeftShift"},
    {KeyCode::RightShift, "Key.RightShift"},
    {KeyCode::LeftCtrl, "Key.LeftCtrl"},
    {KeyCode::RightCtrl, "Key.RightCtrl"},
    {KeyCode::LeftAlt, "Key.LeftAlt"},
    {KeyCode::RightAlt, "Key.RightAlt"},
    {KeyCode::LeftSuper, "Key.LeftSuper"},
    {KeyCode::RightSuper, "Key.RightSuper"},
    {KeyCode::Kp0, "Key.Kp0"},
    {KeyCode::Kp1, "Key.Kp1"},
    {KeyCode::Kp2, "Key.Kp2"},
    {KeyCode::Kp3, "Key.Kp3"},
    {KeyCode::Kp4, "Key.Kp4"},
    {KeyCode::Kp5, "Key.Kp5"},
    {KeyCode::Kp6, "Key.Kp6"},
    {KeyCode::Kp7, "Key.Kp7"},
    {KeyCode::Kp8, "Key.Kp8"},
    {KeyCode::Kp9, "Key.Kp9"},
    {KeyCode::KpEnter, "Key.KpEnter"},
    {KeyCode::KpPlus, "Key.KpPlus"},
    {KeyCode::KpMinus, "Key.KpMinus"},
    {KeyCode::KpMultiply, "Key.KpMultiply"},
    {KeyCode::KpDivide, "Key.KpDivide"},
    {MouseButton::Left, "Mouse.Left"},
    {MouseButton::Middle, "Mouse.Middle"},
    {MouseButton::Right, "Mouse.Right"},
    {MouseButton::X1, "Mouse.X1"},
    {MouseButton::X2, "Mouse.X2"},
};

std::string buttonName(Button Value) {
  for (const auto &NamedControl : Names)
    if (NamedControl.Value == Value)
      return NamedControl.Name;
  return "Unknown";
}

Expected<Button> buttonFromName(const std::string &Name) {
  for (const auto &NamedControl : Names)
    if (NamedControl.Name == Name)
      return NamedControl.Value;
  return makeError("tengine: unknown button name: " + Name);
}

std::string buttonLabel(Button Value) {
  auto Name = buttonName(Value);

  // Turn stored binding names into readable button labels.
  if (Name.starts_with("Mouse."))
    return Name.substr(6) + " mouse";
  if (!Name.starts_with("Key."))
    return Name;
  Name.erase(0, 4);
  if (Name.starts_with("Num"))
    Name.erase(0, 3);
  if (Name.starts_with("Kp"))
    Name = "Keypad " + Name.substr(2);
  std::string Result;
  for (size_t I = 0; I < Name.size(); ++I) {
    if (I && std::islower(static_cast<unsigned char>(Name[I - 1])) &&
        std::isupper(static_cast<unsigned char>(Name[I])))
      Result += ' ';
    Result += Name[I];
  }
  return Result;
}
} // namespace tengine::platform::input

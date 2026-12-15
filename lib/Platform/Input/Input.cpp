#include "tengine/Platform/Input/Input.h"

#include "PlatformAccess.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <vector>

namespace tengine::platform::input {

namespace {
struct Epoch {
  uint64_t Reset = 1;
  uint64_t Mouse = 1;
};

struct PointerSample {
  uint64_t Sequence = 0;
  float X = 0;
  float Y = 0;
  bool Wheel = false;
};
} // namespace

template <typename T, size_t N>
static bool query(const std::array<bool, N> &Values, T Index) {
  const auto I = static_cast<size_t>(Index);
  return I > 0 && I < N && Values[I];
}

template <typename T> static void clearTransient(T &State) {
  State.StartKeys = State.Keys;
  State.StartButtons = State.Buttons;
  State.PressedKeys.fill(false);
  State.ReleasedKeys.fill(false);
  State.PressedButtons.fill(false);
  State.ReleasedButtons.fill(false);
  State.Transitions.clear();
  State.PointerSamples.clear();
  State.DeltaX = State.DeltaY = State.ScrollX = State.ScrollY = 0;
}

template <typename T> static void clearMovement(T &State) {
  State.DeltaX = State.DeltaY = 0;
  std::erase_if(State.PointerSamples,
                [](const PointerSample &Sample) { return !Sample.Wheel; });
}

struct InputSnapshot::State {
  std::array<bool, static_cast<size_t>(KeyCode::Count)> Keys{};
  std::array<bool, static_cast<size_t>(KeyCode::Count)> StartKeys{};
  std::array<bool, static_cast<size_t>(KeyCode::Count)> PressedKeys{};
  std::array<bool, static_cast<size_t>(KeyCode::Count)> ReleasedKeys{};
  std::array<bool, static_cast<size_t>(MouseButton::Count)> Buttons{};
  std::array<bool, static_cast<size_t>(MouseButton::Count)> StartButtons{};
  std::array<bool, static_cast<size_t>(MouseButton::Count)> PressedButtons{};
  std::array<bool, static_cast<size_t>(MouseButton::Count)> ReleasedButtons{};
  std::vector<ButtonTransition> Transitions;
  std::vector<PointerSample> PointerSamples;
  float MouseX = 0;
  float MouseY = 0;
  float DeltaX = 0;
  float DeltaY = 0;
  float ScrollX = 0;
  float ScrollY = 0;
  uint64_t Sequence = 0;
  uint64_t Generation = 0;
  uint64_t ResetGeneration = 1;
  uint64_t MouseGeneration = 1;
  std::shared_ptr<Epoch> Source;
};

bool Button::isValid() const {
  return (Key > KeyCode::Unknown && Key < KeyCode::Count &&
          Mouse == MouseButton::Unknown) ||
         (Mouse > MouseButton::Unknown && Mouse < MouseButton::Count &&
          Key == KeyCode::Unknown);
}

InputSnapshot::InputSnapshot() = default;

const InputSnapshot::State &InputSnapshot::state() const {
  static const State Empty;
  return Data ? *Data : Empty;
}

uint64_t InputSnapshot::sequence() const { return state().Sequence; }

bool InputSnapshot::isKeyDown(KeyCode Key) const {
  return query(state().Keys, Key);
}

bool InputSnapshot::isKeyPressed(KeyCode Key) const {
  return query(state().PressedKeys, Key);
}

bool InputSnapshot::isKeyReleased(KeyCode Key) const {
  return query(state().ReleasedKeys, Key);
}

bool InputSnapshot::isMouseButtonDown(MouseButton Button) const {
  return query(state().Buttons, Button);
}

bool InputSnapshot::isMouseButtonPressed(MouseButton Button) const {
  return query(state().PressedButtons, Button);
}

bool InputSnapshot::isMouseButtonReleased(MouseButton Button) const {
  return query(state().ReleasedButtons, Button);
}

bool InputSnapshot::isButtonDown(Button Control) const {
  return Control.isValid() &&
         (Control.Key != KeyCode::Unknown ? isKeyDown(Control.Key)
                                          : isMouseButtonDown(Control.Mouse));
}

bool InputSnapshot::isButtonDownAtStart(Button Control) const {
  return Control.isValid() &&
         (Control.Key != KeyCode::Unknown
              ? query(state().StartKeys, Control.Key)
              : query(state().StartButtons, Control.Mouse));
}

std::pair<float, float> InputSnapshot::mousePosition() const {
  return {state().MouseX, state().MouseY};
}

std::pair<float, float>
InputSnapshot::mouseDelta(uint64_t AfterSequence) const {
  if (!AfterSequence)
    return {state().DeltaX, state().DeltaY};
  std::pair<float, float> Result{};
  for (const auto &Sample : state().PointerSamples)
    if (!Sample.Wheel && Sample.Sequence > AfterSequence) {
      Result.first += Sample.X;
      Result.second += Sample.Y;
    }
  return Result;
}

std::pair<float, float>
InputSnapshot::mouseScroll(uint64_t AfterSequence) const {
  if (!AfterSequence)
    return {state().ScrollX, state().ScrollY};
  std::pair<float, float> Result{};
  for (const auto &Sample : state().PointerSamples)
    if (Sample.Wheel && Sample.Sequence > AfterSequence) {
      Result.first += Sample.X;
      Result.second += Sample.Y;
    }
  return Result;
}

std::span<const ButtonTransition> InputSnapshot::transitions() const {
  return state().Transitions;
}

uint64_t InputSnapshot::generation() const {
  return Data ? Data->Generation : 0;
}

uint64_t InputSnapshot::resetGeneration() const {
  return Data ? Data->ResetGeneration : 0;
}

struct InputService::Impl {
  InputSnapshot::State Live;
  InputSnapshot Published;
  uint64_t NextGeneration = 0;
  bool Polling = false;

  Impl() {
    Live.Source = std::make_shared<Epoch>();
    publish();
  }

  void publish() {
    Live.Generation = ++NextGeneration;
    Live.ResetGeneration = Live.Source->Reset;
    Live.MouseGeneration = Live.Source->Mouse;

    // Publish a copy so existing snapshots stay unchanged.
    Published.Data = std::make_shared<const InputSnapshot::State>(Live);
  }

  void changed() {
    if (!Polling)
      publish();
  }

  void key(const KeyEvent &Event) {
    if (!Button(Event.Key).isValid() || (Event.Pressed && Event.Repeat))
      return;
    const auto KeyIndex = static_cast<size_t>(Event.Key);
    if (Live.Keys[KeyIndex] == Event.Pressed)
      return;
    Live.Keys[KeyIndex] = Event.Pressed;
    (Event.Pressed ? Live.PressedKeys : Live.ReleasedKeys)[KeyIndex] = true;
    Live.Transitions.push_back({Event.Key, Event.Pressed, ++Live.Sequence});
  }

  void button(const MouseButtonEvent &Event) {
    if (!Button(Event.Button).isValid() || !std::isfinite(Event.X) ||
        !std::isfinite(Event.Y))
      return;
    Live.MouseX = Event.X;
    Live.MouseY = Event.Y;
    const auto ButtonIndex = static_cast<size_t>(Event.Button);
    if (Live.Buttons[ButtonIndex] == Event.Pressed)
      return;
    Live.Buttons[ButtonIndex] = Event.Pressed;
    (Event.Pressed ? Live.PressedButtons : Live.ReleasedButtons)[ButtonIndex] =
        true;
    Live.Transitions.push_back(
        {Event.Button, Event.Pressed, ++Live.Sequence, Event.X, Event.Y});
  }
};

InputService::InputService() : State(std::make_unique<Impl>()) {}

InputService::~InputService() = default;

InputSnapshot InputService::snapshot() const { return State->Published; }

void InputService::reset() {
  const auto Source = State->Live.Source;
  const auto Sequence = State->Live.Sequence;
  ++Source->Reset;
  ++Source->Mouse;
  State->Live = {};
  State->Live.Source = Source;
  State->Live.Sequence = Sequence;
  State->changed();
}

void InputService::releaseAll() {
  auto &Live = State->Live;
  ++Live.Source->Reset;
  ++Live.Source->Mouse;
  const auto StartKeys = Live.StartKeys;
  const auto StartButtons = Live.StartButtons;
  clearTransient(Live);
  for (size_t I = 1; I < Live.Keys.size(); ++I) {
    Live.Keys[I] = Live.StartKeys[I] = Live.Keys[I] || StartKeys[I];
    State->key({static_cast<KeyCode>(I), false});
  }
  for (size_t I = 1; I < Live.Buttons.size(); ++I) {
    Live.Buttons[I] = Live.StartButtons[I] = Live.Buttons[I] || StartButtons[I];
    State->button(
        {static_cast<MouseButton>(I), false, Live.MouseX, Live.MouseY});
  }
  State->changed();
}

void InputService::clearMouseDelta() {
  ++State->Live.Source->Mouse;
  clearMovement(State->Live);
  State->changed();
}

struct InputBuffer::Impl {
  std::shared_ptr<InputSnapshot::State> Pending =
      std::make_shared<InputSnapshot::State>();
  std::shared_ptr<Epoch> LastSource;
  uint64_t LastGeneration = 0;
  uint64_t NextGeneration = 0;

  void refresh() {
    if (!Pending->Source)
      return;
    if (Pending->ResetGeneration != Pending->Source->Reset) {
      const auto Source = Pending->Source;
      Pending = std::make_shared<InputSnapshot::State>();
      Pending->Source = Source;
      Pending->ResetGeneration = Source->Reset;
      Pending->MouseGeneration = Source->Mouse;
    } else if (Pending->MouseGeneration != Pending->Source->Mouse) {
      clearMovement(*Pending);
      Pending->MouseGeneration = Pending->Source->Mouse;
    }
  }
};

InputBuffer::InputBuffer() : State(std::make_unique<Impl>()) {}

InputBuffer::~InputBuffer() = default;
InputBuffer::InputBuffer(InputBuffer &&) noexcept = default;
InputBuffer &InputBuffer::operator=(InputBuffer &&) noexcept = default;

void InputBuffer::append(const InputSnapshot &Input) {
  const auto &Incoming = Input.state();
  if (!Incoming.Source || Incoming.ResetGeneration != Incoming.Source->Reset)
    return;

  // Ignore snapshots already added to this buffer.
  if (State->LastSource == Incoming.Source &&
      Input.generation() <= State->LastGeneration)
    return;
  State->LastSource = Incoming.Source;
  State->LastGeneration = Input.generation();

  State->refresh();
  auto &Pending = State->Pending;
  if (Pending->Source != Incoming.Source ||
      Pending->ResetGeneration != Incoming.ResetGeneration) {
    Pending = std::make_shared<InputSnapshot::State>(Incoming);
    State->refresh();
    return;
  }
  if (Pending->MouseGeneration != Incoming.MouseGeneration) {
    clearMovement(*Pending);
    Pending->MouseGeneration = Incoming.MouseGeneration;
  }

  // Keep the latest held state, but accumulate presses and mouse movement.
  Pending->Keys = Incoming.Keys;
  Pending->Buttons = Incoming.Buttons;
  Pending->MouseX = Incoming.MouseX;
  Pending->MouseY = Incoming.MouseY;
  Pending->Sequence = Incoming.Sequence;
  for (size_t I = 0; I < Pending->Keys.size(); ++I) {
    Pending->PressedKeys[I] |= Incoming.PressedKeys[I];
    Pending->ReleasedKeys[I] |= Incoming.ReleasedKeys[I];
  }
  for (size_t I = 0; I < Pending->Buttons.size(); ++I) {
    Pending->PressedButtons[I] |= Incoming.PressedButtons[I];
    Pending->ReleasedButtons[I] |= Incoming.ReleasedButtons[I];
  }

  Pending->Transitions.insert(Pending->Transitions.end(),
                              Incoming.Transitions.begin(),
                              Incoming.Transitions.end());
  Pending->PointerSamples.insert(Pending->PointerSamples.end(),
                                 Incoming.PointerSamples.begin(),
                                 Incoming.PointerSamples.end());
  Pending->DeltaX += Incoming.DeltaX;
  Pending->DeltaY += Incoming.DeltaY;
  Pending->ScrollX += Incoming.ScrollX;
  Pending->ScrollY += Incoming.ScrollY;
  State->refresh();
}

void InputBuffer::discardTransient(const InputSnapshot &HeldState) {
  State->Pending = std::make_shared<InputSnapshot::State>(HeldState.state());
  clearTransient(*State->Pending);
  State->LastSource = State->Pending->Source;
  State->LastGeneration = HeldState.generation();
  State->refresh();
}

InputSnapshot InputBuffer::consume() {
  State->refresh();
  State->Pending->Generation = ++State->NextGeneration;
  InputSnapshot Result;
  Result.Data = std::make_shared<const InputSnapshot::State>(*State->Pending);

  // Consume transient input once; held controls remain down.
  clearTransient(*State->Pending);
  return Result;
}
} // namespace tengine::platform::input

namespace tengine::platform::detail {
input::InputSnapshot Access::filter(const input::InputSnapshot &Input,
                                    bool Mouse, bool Keyboard,
                                    std::vector<input::Button> &Blocked) {
  auto Data = std::make_shared<input::InputSnapshot::State>(Input.state());

  // Keep consumed controls blocked until released.
  const auto Suppress = [&](input::Button Control) {
    return (Control.Key != input::KeyCode::Unknown ? Keyboard : Mouse) ||
           std::find(Blocked.begin(), Blocked.end(), Control) != Blocked.end();
  };
  for (size_t I = 1; I < Data->Keys.size(); ++I) {
    input::Button Control(static_cast<input::KeyCode>(I));
    if (!Suppress(Control))
      continue;
    if (Input.isButtonDown(Control) &&
        std::find(Blocked.begin(), Blocked.end(), Control) == Blocked.end())
      Blocked.push_back(Control);
    Data->Keys[I] = Data->StartKeys[I] = Data->PressedKeys[I] =
        Data->ReleasedKeys[I] = false;
  }
  for (size_t I = 1; I < Data->Buttons.size(); ++I) {
    input::Button Control(static_cast<input::MouseButton>(I));
    if (!Suppress(Control))
      continue;
    if (Input.isButtonDown(Control) &&
        std::find(Blocked.begin(), Blocked.end(), Control) == Blocked.end())
      Blocked.push_back(Control);
    Data->Buttons[I] = Data->StartButtons[I] = Data->PressedButtons[I] =
        Data->ReleasedButtons[I] = false;
  }
  std::erase_if(Data->Transitions,
                [&](const auto &T) { return Suppress(T.Control); });
  if (Mouse) {
    Data->DeltaX = Data->DeltaY = Data->ScrollX = Data->ScrollY = 0;
    Data->PointerSamples.clear();
  }
  std::erase_if(Blocked, [&](input::Button Control) {
    return !Input.isButtonDown(Control);
  });
  input::InputSnapshot Result;
  Result.Data = std::move(Data);
  return Result;
}

void Access::beginPoll(input::InputService &Input) {
  Input.State->Polling = true;
  input::clearTransient(Input.State->Live);
}

void Access::publish(input::InputService &Input) {
  Input.State->Polling = false;
  Input.State->publish();
}

void Access::process(input::InputService &Input, const input::KeyEvent &Event) {
  Input.State->key(Event);
}

void Access::process(input::InputService &Input,
                     const input::MouseButtonEvent &Event) {
  Input.State->button(Event);
}

void Access::process(input::InputService &Input,
                     const input::MouseMoveEvent &Event) {
  if (!std::isfinite(Event.X) || !std::isfinite(Event.Y) ||
      !std::isfinite(Event.DeltaX) || !std::isfinite(Event.DeltaY))
    return;
  auto &Live = Input.State->Live;
  Live.MouseX = Event.X;
  Live.MouseY = Event.Y;
  Live.DeltaX += Event.DeltaX;
  Live.DeltaY += Event.DeltaY;
  Live.PointerSamples.push_back(
      {++Live.Sequence, Event.DeltaX, Event.DeltaY, false});
}

void Access::process(input::InputService &Input,
                     const input::MouseScrollEvent &Event) {
  if (!std::isfinite(Event.ScrollX) || !std::isfinite(Event.ScrollY))
    return;
  auto &Live = Input.State->Live;
  Live.ScrollX += Event.ScrollX;
  Live.ScrollY += Event.ScrollY;
  Live.PointerSamples.push_back(
      {++Live.Sequence, Event.ScrollX, Event.ScrollY, true});
}
} // namespace tengine::platform::detail

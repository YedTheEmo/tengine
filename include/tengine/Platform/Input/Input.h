//==----------------------- Input.h - Input capture ------------------------==//
//
// Capture input snapshots and buffer input between simulation ticks.
//
//==------------------------------------------------------------------------==//

#ifndef TENGINE_PLATFORM_INPUT_INPUT_H
#define TENGINE_PLATFORM_INPUT_INPUT_H

#include "tengine/Platform/Input/Events.h"

#include <cstdint>
#include <memory>
#include <span>
#include <utility>

namespace tengine::platform::detail {
class Access;
} // namespace tengine::platform::detail

namespace tengine::platform::input {
class InputService;
class InputBuffer;

class InputSnapshot {
public:
  InputSnapshot();
  bool isKeyDown(KeyCode Key) const;
  bool isKeyPressed(KeyCode Key) const;
  bool isKeyReleased(KeyCode Key) const;
  bool isMouseButtonDown(MouseButton Button) const;
  bool isMouseButtonPressed(MouseButton Button) const;
  bool isMouseButtonReleased(MouseButton Button) const;
  bool isButtonDown(Button Control) const;
  bool isButtonDownAtStart(Button Control) const;
  std::pair<float, float> mousePosition() const;
  std::pair<float, float> mouseDelta(uint64_t AfterSequence = 0) const;
  std::pair<float, float> mouseScroll(uint64_t AfterSequence = 0) const;
  std::span<const ButtonTransition> transitions() const;
  uint64_t sequence() const;
  uint64_t generation() const;
  uint64_t resetGeneration() const;

private:
  friend class detail::Access;
  friend class InputService;
  friend class InputBuffer;
  struct State;
  const State &state() const;
  std::shared_ptr<const State> Data;
};

class InputBuffer {
public:
  InputBuffer();
  ~InputBuffer();
  InputBuffer(InputBuffer &&) noexcept;
  InputBuffer &operator=(InputBuffer &&) noexcept;
  InputBuffer(const InputBuffer &) = delete;
  InputBuffer &operator=(const InputBuffer &) = delete;
  void append(const InputSnapshot &Input);
  void discardTransient(const InputSnapshot &HeldState);
  InputSnapshot consume();

private:
  struct Impl;
  std::unique_ptr<Impl> State;
};

class InputService {
public:
  InputService();
  ~InputService();
  InputService(const InputService &) = delete;
  InputService &operator=(const InputService &) = delete;
  InputSnapshot snapshot() const;
  void reset();
  void releaseAll();
  void clearMouseDelta();

private:
  friend class detail::Access;
  struct Impl;
  std::unique_ptr<Impl> State;
};
} // namespace tengine::platform::input

#endif // TENGINE_PLATFORM_INPUT_INPUT_H

//==--- Error.h - Failure and Failable Handler -----------------------------==//
//
// Provides Error type for fails and Expected for failables
//
//==------------------------------------------------------------------------==//
#ifndef TENGINE_SUPPORT_ERROR_H
#define TENGINE_SUPPORT_ERROR_H

#include <cassert>
#include <memory>
#include <optional>
#include <string>
#include <utility>
#include <variant>

namespace tengine {

// The idea is the following: if it returns a message, something is wrong.
// Otherwise, return an Error object with no message.
class Error {
public:
  Error() = default;

  explicit Error(std::string Message)
      : Message(std::make_shared<std::string>(std::move(Message))) {}

  // Null-check negation... essentially check if the pointer is true or false.
  bool operator!() const { return !Message; }

  explicit operator bool() const { return static_cast<bool>(Message); }

  const std::string &errorMessage() const {
    static const std::string Empty;
    return Message ? *Message : Empty;
  }

  std::string toString() const { return Message ? *Message : std::string(); }

  static Error success() { return Error(); }

private:
  std::shared_ptr<std::string> Message;
};

inline Error makeError(std::string Message) {
  return Error(std::move(Message));
}

/// Holds a Value of either type T or type Error
/// Check via bool operator
/// Access the value by dereference, or extract the error with takeError()
/// Empty on takeErorr(), don't reuse.
template <typename T> class Expected {
public:
  Expected(T Value) : Storage(std::move(Value)) {}

  Expected(Error Err) : Storage(std::move(Err)) {
    assert(static_cast<bool>(std::get<Error>(*Storage)) &&
           "Expected requires a value or a failure");
  }

  Expected(Expected &&) = default;
  Expected &operator=(Expected &&) = default;
  Expected(const Expected &) = default;
  Expected &operator=(const Expected &) = default;

  bool hasValue() const {
    return Storage && std::holds_alternative<T>(*Storage);
  }

  explicit operator bool() const { return hasValue(); }

  T &get() {
    assert(hasValue() && "Expected has an error, not a value");
    return std::get<T>(*Storage);
  }

  const T &get() const {
    assert(hasValue() && "Expected has an error, not a value");
    return std::get<T>(*Storage);
  }

  T &operator*() { return get(); }

  const T &operator*() const { return get(); }

  T *operator->() { return &get(); }

  const T *operator->() const { return &get(); }

  Error takeError() {
    if (!Storage)
      return Error::success();
    if (std::holds_alternative<T>(*Storage))
      return Error::success();
    Error Err = std::get<Error>(*std::move(Storage));
    Storage.reset();
    return Err;
  }

private:
  std::optional<std::variant<T, Error>> Storage;
};

} // end namespace tengine

#endif // TENGINE_SUPPORT_ERROR_H

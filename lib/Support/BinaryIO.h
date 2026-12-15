//==--- BinaryIO.h - Internal Serialization Toolkit ------------------------==//
//
// This is used by Persistence and Story modules
// How to use:
// namespace io = tengine::detail::binary;
//
// auto Result = io::guard([]() -> Expected<uint32_t> {
// io::Writer Output(1024);
// Output.scalar<uint32_t>(42);
// Output.string("hello");
//
// io::Reader Input(Output.Bytes);
//  auto Number = Input.scalar<uint32_t>();
// auto Text = Input.string();
// Input.finish();
//
//  return Number;
//  });
//
//  Essentially, we use a lambda within an error handling wrapper
//  Writer writes, Reader reads...
//
//==------------------------------------------------------------------------==//

#ifndef TENGINE_LIB_SUPPORT_BINARYIO_H
#define TENGINE_LIB_SUPPORT_BINARYIO_H

#include "tengine/Support/Error.h"

#include <bit>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <exception>
#include <limits>
#include <span>
#include <string_view>
#include <type_traits>
#include <vector>

namespace tengine::detail::binary {
// This is just to make an internal exception type, all these related stuff
// below are essentially just Error wearing some face mask or something.
struct Failure {
  Error Value;
};

inline void require(Error Value) {
  if (Value)
    throw Failure{std::move(Value)};
}

[[noreturn]] inline void fail(std::string Message) {
  throw Failure{makeError("tengine: " + std::move(Message))};
}

template <typename T> T take(Expected<T> Value) {
  if (!Value)
    throw Failure{Value.takeError()};
  return std::move(*Value);
}

// wraps a function with error handling
template <typename F> auto guard(F &&Function) -> decltype(Function()) {
  try {
    return Function();
  } catch (const Failure &Failure) {
    return Failure.Value;
  } catch (const std::exception &Failure) {
    return makeError(std::string("tengine: ") + Failure.what());
  } catch (...) {
    return makeError("tengine: operation raised an unknown exception");
  }
}

// My brain hurts... just go here:
// <https://www.unicode.org/versions/Unicode17.0.0/core-spec/chapter-3/>
inline bool validText(std::string_view Text) {
  size_t ByteOffset = 0;
  while (ByteOffset < Text.size()) {
    const auto FirstByte = static_cast<uint8_t>(Text[ByteOffset++]);
    if (FirstByte == 0)
      return false;
    if (FirstByte < 0x80)
      continue;
    uint32_t CodePoint = 0;
    uint32_t MinimumCodePoint = 0;
    unsigned ContinuationBytes = 0;
    if (FirstByte >= 0xc2 && FirstByte <= 0xdf) {
      CodePoint = FirstByte & 31;
      MinimumCodePoint = 0x80;
      ContinuationBytes = 1;
    } else if (FirstByte >= 0xe0 && FirstByte <= 0xef) {
      CodePoint = FirstByte & 15;
      MinimumCodePoint = 0x800;
      ContinuationBytes = 2;
    } else if (FirstByte >= 0xf0 && FirstByte <= 0xf4) {
      CodePoint = FirstByte & 7;
      MinimumCodePoint = 0x10000;
      ContinuationBytes = 3;
    } else {
      return false;
    }
    if (ContinuationBytes > Text.size() - ByteOffset)
      return false;
    while (ContinuationBytes) {
      --ContinuationBytes;
      const auto ContinuationByte = static_cast<uint8_t>(Text[ByteOffset++]);
      if ((ContinuationByte & 0xc0) != 0x80)
        return false;
      CodePoint = (CodePoint << 6) | (ContinuationByte & 63);
    }
    if (CodePoint < MinimumCodePoint || CodePoint > 0x10ffff ||
        (CodePoint >= 0xd800 && CodePoint <= 0xdfff))
      return false;
  }
  return true;
}

inline void text(std::string_view Value) {
  if (!validText(Value))
    fail("text must be valid UTF-8 without NUL");
}

inline void identifier(std::string_view Value) {
  text(Value);
  if (Value.empty())
    fail("identifiers and bank keys cannot be empty");
}

class Writer {
public:
  std::vector<std::byte> Bytes;

  // Set buffer limit size
  explicit Writer(size_t Limit) : Limit(Limit) {}

  void raw(std::span<const std::byte> Value) {
    if (Value.size() > Limit - Bytes.size())
      fail("binary output exceeds its size limit");
    Bytes.insert(Bytes.end(), Value.begin(), Value.end());
  }

  // Write an interfer using width little-endian bytes
  void integer(uint64_t Value, unsigned Width) {
    if (Width > Limit - Bytes.size())
      fail("binary output exceeds its size limit");
    for (unsigned I = 0; I < Width; ++I)
      Bytes.push_back(static_cast<std::byte>((Value >> (I * 8)) & 255));
  }

  // Encode a bool, integer, enum, float, or double
  template <typename T> void scalar(T Value) {
    if constexpr (std::is_same_v<T, bool>) {
      integer(Value ? 1 : 0, 1);
    } else if constexpr (std::is_enum_v<T>) {
      integer(static_cast<uint32_t>(Value), 4);
    } else if constexpr (std::is_integral_v<T>) {
      integer(static_cast<std::make_unsigned_t<T>>(Value), sizeof(T));
    } else {
      static_assert(std::is_same_v<T, float> || std::is_same_v<T, double>);
      if (!std::isfinite(Value))
        fail("binary scalar must be finite");
      if constexpr (sizeof(T) == 4)
        integer(std::bit_cast<uint32_t>(Value), 4);
      else
        integer(std::bit_cast<uint64_t>(Value), 8);
    }
  }

  // Write a collection length as uint32_t
  void count(size_t Value) {
    if (Value > std::numeric_limits<uint32_t>::max())
      fail("binary collection exceeds format limits");
    scalar(static_cast<uint32_t>(Value));
  }

  // Write UTF-8 text
  void string(std::string_view Value) {
    text(Value);
    count(Value.size());
    raw(std::as_bytes(std::span(Value.data(), Value.size())));
  }

  template <typename T, typename F> void sequence(const T &Values, F Write) {
    count(Values.size());
    for (const auto &Value : Values)
      Write(Value);
  }

private:
  size_t Limit;
};

// Pretty much similar with Writer with an Inverted I/O direction.
class Reader {
public:
  explicit Reader(std::span<const std::byte> Bytes) : Bytes(Bytes) {}

  size_t remaining() const { return Bytes.size() - Cursor; }

  uint64_t integer(unsigned Width) {
    if (Width > remaining())
      fail("truncated binary scalar");
    uint64_t Value = 0;
    for (unsigned I = 0; I < Width; ++I)
      Value |= uint64_t(std::to_integer<uint8_t>(Bytes[Cursor++])) << (I * 8);
    return Value;
  }

  template <typename T> T scalar() {
    if constexpr (std::is_same_v<T, bool>) {
      const auto Value = integer(1);
      if (Value > 1)
        fail("invalid binary boolean");
      return Value != 0;
    } else if constexpr (std::is_enum_v<T>) {
      return static_cast<T>(integer(4));
    } else if constexpr (std::is_integral_v<T>) {
      const auto Value =
          static_cast<std::make_unsigned_t<T>>(integer(sizeof(T)));
      if constexpr (std::is_signed_v<T>)
        return std::bit_cast<T>(Value);
      else
        return Value;
    } else {
      static_assert(std::is_same_v<T, float> || std::is_same_v<T, double>);
      T Value;
      if constexpr (sizeof(T) == 4)
        Value = std::bit_cast<float>(static_cast<uint32_t>(integer(4)));
      else
        Value = std::bit_cast<double>(integer(8));
      if (!std::isfinite(Value))
        fail("non-finite binary scalar");
      return Value;
    }
  }

  size_t count(size_t MinimumBytes = 1) {
    // Bound collection counts by the input before allocating.
    const auto Count = scalar<uint32_t>();
    if (!MinimumBytes || Count > remaining() / MinimumBytes)
      fail("binary collection count exceeds remaining input");
    return Count;
  }

  std::string string() {
    const auto Count = count();
    std::string Value(reinterpret_cast<const char *>(Bytes.data() + Cursor),
                      Count);
    Cursor += Count;
    text(Value);
    return Value;
  }

  template <typename T, typename F>
  std::vector<T> sequence(size_t MinimumBytes, F Read) {
    const auto Count = count(MinimumBytes);
    std::vector<T> Values;
    if (Count > Values.max_size())
      fail("binary collection exceeds allocation limits");
    Values.reserve(Count < 4096 ? Count : 4096);
    for (size_t I = 0; I < Count; ++I)
      Values.push_back(Read());
    return Values;
  }

  void finish() const {
    if (remaining())
      fail("unexpected trailing binary data");
  }

private:
  std::span<const std::byte> Bytes;
  size_t Cursor = 0;
};

inline constexpr size_t HeaderSize = 20;

inline std::vector<std::byte> packet(std::string_view Magic, uint32_t Version,
                                     const Writer &Payload, size_t Limit) {
  if (Magic.size() != 8)
    fail("invalid binary format magic");
  Writer Output(Limit);
  Output.raw(std::as_bytes(std::span(Magic.data(), Magic.size())));
  Output.scalar(Version);
  Output.scalar(static_cast<uint64_t>(Payload.Bytes.size()));
  Output.raw(Payload.Bytes);
  return std::move(Output.Bytes);
}

struct Packet {
  uint32_t Version;
  std::span<const std::byte> Payload;
};

inline Packet unpack(std::span<const std::byte> Bytes, std::string_view Magic,
                     size_t Limit) {
  if (Bytes.size() > Limit || Bytes.size() < HeaderSize || Magic.size() != 8 ||
      std::memcmp(Bytes.data(), Magic.data(), 8) != 0)
    fail("invalid binary header or file size");

  // Validate the declared payload length before exposing its bytes.
  Reader Header(Bytes.subspan(8, 12));
  const auto Version = Header.scalar<uint32_t>();
  const auto Length = Header.scalar<uint64_t>();
  if (Length != Bytes.size() - HeaderSize)
    fail("binary payload length does not match file size");
  return {Version, Bytes.subspan(HeaderSize)};
}
} // namespace tengine::detail::binary

#endif // TENGINE_LIB_SUPPORT_BINARYIO_H

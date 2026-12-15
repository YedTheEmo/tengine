#include "tengine/Assets/Audio/Audio.h"

#include <algorithm>
#include <array>
#include <bit>
#include <cmath>
#include <cstring>
#include <limits>

namespace tengine::assets {

static uint16_t little16(std::span<const uint8_t> Bytes, size_t Offset) {
  return uint16_t(Bytes[Offset]) | (uint16_t(Bytes[Offset + 1]) << 8);
}

static uint32_t little32(std::span<const uint8_t> Bytes, size_t Offset) {
  uint32_t Value = 0;
  for (unsigned I = 0; I < 4; ++I)
    Value |= uint32_t(Bytes[Offset + I]) << (I * 8);
  return Value;
}

static uint64_t little64(std::span<const uint8_t> Bytes, size_t Offset) {
  uint64_t Value = 0;
  for (unsigned I = 0; I < 8; ++I)
    Value |= uint64_t(Bytes[Offset + I]) << (I * 8);
  return Value;
}

static bool tag(std::span<const uint8_t> Bytes, size_t Offset,
                const char *Name) {
  return std::memcmp(Bytes.data() + Offset, Name, 4) == 0;
}

Error validate(const AudioData &Audio) {
  if (!Audio.SampleRate ||
      Audio.SampleRate >
          static_cast<uint32_t>(std::numeric_limits<int>::max()) ||
      Audio.Channels == 0 || Audio.Channels > 8 ||
      Audio.InterleavedSamples.empty() ||
      Audio.InterleavedSamples.size() % Audio.Channels != 0 ||
      !std::all_of(Audio.InterleavedSamples.begin(),
                   Audio.InterleavedSamples.end(),
                   [](float Sample) { return std::isfinite(Sample); }))
    return makeError("tengine: invalid audio format, frames or samples");
  return Error::success();
}

Expected<AudioData> decodeWav(std::span<const uint8_t> Bytes) {
  if (Bytes.size() < 12 || !tag(Bytes, 0, "RIFF") || !tag(Bytes, 8, "WAVE"))
    return makeError("tengine: expected a RIFF/WAVE file");
  const uint64_t DeclaredEnd = uint64_t(little32(Bytes, 4)) + 8;
  if (DeclaredEnd < 12 || DeclaredEnd > Bytes.size())
    return makeError("tengine: truncated WAV container");
  const auto End = static_cast<size_t>(DeclaredEnd);
  std::span<const uint8_t> Format;
  std::span<const uint8_t> Samples;
  bool HasData = false;

  // Find format and sample chunks; RIFF chunks include padding for odd lengths.
  size_t Cursor = 12;
  while (Cursor < End) {
    if (End - Cursor < 8)
      return makeError("tengine: truncated WAV chunk header");
    const auto Length = little32(Bytes, Cursor + 4);
    const uint64_t Padded = uint64_t(Length) + (Length & 1);
    if (Padded > End - Cursor - 8)
      return makeError("tengine: WAV chunk exceeds container bounds");
    if (tag(Bytes, Cursor, "fmt ")) {
      if (!Format.empty() || Length < 16)
        return makeError("tengine: duplicate or incomplete WAV format");
      Format = Bytes.subspan(Cursor + 8, Length);
    } else if (tag(Bytes, Cursor, "data")) {
      if (HasData)
        return makeError("tengine: multiple WAV data chunks are unsupported");
      HasData = true;
      Samples = Bytes.subspan(Cursor + 8, Length);
    }
    Cursor += 8 + static_cast<size_t>(Padded);
  }
  if (Format.empty() || !HasData || Samples.empty())
    return makeError("tengine: WAV needs format and nonempty sample data");

  uint32_t Encoding = little16(Format, 0);
  const uint32_t Channels = little16(Format, 2);
  const uint32_t SampleRate = little32(Format, 4);
  const uint32_t ByteRate = little32(Format, 8);
  const uint32_t Alignment = little16(Format, 12);
  const uint32_t Bits = little16(Format, 14);
  if (Encoding == 0xfffe) {
    if (Format.size() < 40 || little16(Format, 16) < 22 ||
        uint64_t(little16(Format, 16)) + 18 > Format.size())
      return makeError("tengine: invalid extensible WAV format");
    constexpr std::array<uint8_t, 12> Tail{0, 0,    0x10, 0,    0x80, 0,
                                           0, 0xaa, 0,    0x38, 0x9b, 0x71};
    if (!std::equal(Tail.begin(), Tail.end(), Format.begin() + 28))
      return makeError("tengine: unsupported extensible WAV encoding");
    Encoding = little32(Format, 24);
    const auto ValidBits = little16(Format, 18);
    const auto Mask = little32(Format, 20);
    if (!ValidBits || ValidBits > Bits ||
        (Encoding == 3 && ValidBits != Bits) ||
        (Mask && static_cast<uint32_t>(std::popcount(Mask)) != Channels))
      return makeError("tengine: invalid WAV valid bits or channel mask");
  }
  if ((Encoding != 1 && Encoding != 3) || !Channels || Channels > 8 ||
      !SampleRate ||
      SampleRate > static_cast<uint32_t>(std::numeric_limits<int>::max()) ||
      (Encoding == 1 && Bits != 8 && Bits != 16 && Bits != 24 && Bits != 32) ||
      (Encoding == 3 && Bits != 32 && Bits != 64))
    return makeError("tengine: unsupported WAV sample format");

  const size_t SampleBytes = Bits / 8;
  if (Alignment != Channels * SampleBytes ||
      uint64_t(SampleRate) * Alignment != ByteRate ||
      Samples.size() % Alignment != 0)
    return makeError("tengine: invalid WAV frame alignment or byte rate");

  // Convert supported PCM and floating-point samples to interleaved floats.
  AudioData Result;
  Result.SampleRate = SampleRate;
  Result.Channels = Channels;
  Result.InterleavedSamples.resize(Samples.size() / SampleBytes);
  for (size_t I = 0; I < Result.InterleavedSamples.size(); ++I) {
    const size_t Offset = I * SampleBytes;
    double Value = 0;
    if (Encoding == 3) {
      Value = Bits == 32 ? static_cast<double>(
                               std::bit_cast<float>(little32(Samples, Offset)))
                         : std::bit_cast<double>(little64(Samples, Offset));
    } else if (Bits == 8) {
      Value = (int(Samples[Offset]) - 128) / 128.0;
    } else {
      uint32_t Raw = 0;
      for (size_t J = 0; J < SampleBytes; ++J)
        Raw |= uint32_t(Samples[Offset + J]) << (J * 8);
      const int64_t Signed = Raw & (uint32_t(1) << (Bits - 1))
                                 ? int64_t(Raw) - (int64_t(1) << Bits)
                                 : int64_t(Raw);
      Value = static_cast<double>(Signed) /
              static_cast<double>(uint64_t(1) << (Bits - 1));
    }
    if (!std::isfinite(Value) ||
        std::abs(Value) > std::numeric_limits<float>::max())
      return makeError("tengine: WAV contains non-finite or oversized samples");
    Result.InterleavedSamples[I] = static_cast<float>(Value);
  }
  if (auto Failure = validate(Result))
    return Failure;
  return Result;
}
} // namespace tengine::assets

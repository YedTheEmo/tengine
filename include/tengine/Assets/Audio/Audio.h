#ifndef TENGINE_ASSETS_AUDIO_AUDIO_H
#define TENGINE_ASSETS_AUDIO_AUDIO_H

// TODO: interface for audio is fine; however, internals should be simplified by
// using dr_wav or SDL directly instead of maintaining custom implementation. -
// 12/10/2026

#include "tengine/Support/Error.h"

#include <cstdint>
#include <span>
#include <vector>

namespace tengine::assets {
struct AudioData {
  uint32_t SampleRate = 48000;
  uint32_t Channels = 2;
  std::vector<float> InterleavedSamples;
};

Expected<AudioData> decodeWav(std::span<const uint8_t> Bytes);
Error validate(const AudioData &Audio);
} // namespace tengine::assets

#endif // TENGINE_ASSETS_AUDIO_AUDIO_H

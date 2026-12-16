//==----------------------- Audio.h - Audio playback -----------------------==//
//
// Play, mix, pause, and stop loaded audio.
//
//==------------------------------------------------------------------------==//

#ifndef TENGINE_PLATFORM_AUDIO_AUDIO_H
#define TENGINE_PLATFORM_AUDIO_AUDIO_H

#include "tengine/Assets/Asset.h"
#include "tengine/Math/Math.h"
#include "tengine/Support/Error.h"

#include <cstdint>
#include <memory>

namespace tengine::assets {
class AssetManager;
} // namespace tengine::assets

namespace tengine::platform::audio {
struct Options {
  uint32_t SampleRate = 48000;
  uint32_t Channels = 2;
  float MasterVolume = 1;
};

struct Listener {
  math::Vector3 Position{0, 0, 0};
  math::Vector3 Forward{0, 0, -1};
  math::Vector3 Up{0, 1, 0};
};

struct PlaybackOptions {
  float Volume = 1;
  float Pitch = 1;
  bool Loop = false;
  bool Spatial = false;
  math::Vector3 Position{0, 0, 0};
  float MinDistance = 1;
  float MaxDistance = 30;
};

class PlaybackHandle {
public:
  PlaybackHandle() = default;
  bool operator==(const PlaybackHandle &) const = default;

private:
  friend class AudioService;
  uint64_t Owner = 0;
  uint64_t Generation = 0;
  uint32_t Index = 0;
};
enum class PlaybackState { Playing, Paused, Stopped };

class AudioService {
public:
  static Expected<std::unique_ptr<AudioService>>
  create(const Options &Options = {});
  ~AudioService();
  AudioService(const AudioService &) = delete;
  AudioService &operator=(const AudioService &) = delete;
  Expected<PlaybackHandle> play(assets::AudioHandle Audio,
                                const assets::AssetManager &Assets,
                                const PlaybackOptions &Options = {});
  Error pause(PlaybackHandle Playback);
  Error resume(PlaybackHandle Playback);
  Error stop(PlaybackHandle Playback);
  Expected<PlaybackState> state(PlaybackHandle Playback) const;
  Error setListener(const Listener &State);
  Error setVolume(PlaybackHandle Playback, float Volume);
  Error setPitch(PlaybackHandle Playback, float Pitch);
  Error setPosition(PlaybackHandle Playback, const math::Vector3 &Position);
  Error setMasterVolume(float Volume);
  float masterVolume() const;
  void stopScope(assets::ScopeID Scope);
  void stopAll();

private:
  struct Impl;
  explicit AudioService(std::unique_ptr<Impl> State);
  std::unique_ptr<Impl> State;
};
} // namespace tengine::platform::audio

#endif // TENGINE_PLATFORM_AUDIO_AUDIO_H

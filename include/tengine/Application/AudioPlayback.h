//==----------------- AudioPlayback.h - Game audio access ------------------==//
//
// Control audio playback through the application.
//
//==------------------------------------------------------------------------==//

#ifndef TENGINE_APPLICATION_AUDIOPLAYBACK_H
#define TENGINE_APPLICATION_AUDIOPLAYBACK_H

#include "tengine/Application/Context.h"
#include "tengine/Platform/Audio/Audio.h"

namespace tengine::application {
class AudioPlayback {
public:
  ~AudioPlayback();
  AudioPlayback(const AudioPlayback &) = delete;
  AudioPlayback &operator=(const AudioPlayback &) = delete;
  Expected<platform::audio::PlaybackHandle>
  play(assets::AudioHandle Audio,
       const platform::audio::PlaybackOptions &Options = {});
  Error pause(platform::audio::PlaybackHandle Playback);
  Error resume(platform::audio::PlaybackHandle Playback);
  Error stop(platform::audio::PlaybackHandle Playback);
  Expected<platform::audio::PlaybackState>
  state(platform::audio::PlaybackHandle Playback) const;
  Error setListener(const platform::audio::Listener &State);
  Error setVolume(platform::audio::PlaybackHandle Playback, float Volume);
  Error setPitch(platform::audio::PlaybackHandle Playback, float Pitch);
  Error setPosition(platform::audio::PlaybackHandle Playback,
                    const math::Vector3 &Position);

private:
  friend class detail::Runtime;
  explicit AudioPlayback(detail::Runtime &Owner);
  detail::Runtime &Owner;
};
} // namespace tengine::application

#endif // TENGINE_APPLICATION_AUDIOPLAYBACK_H

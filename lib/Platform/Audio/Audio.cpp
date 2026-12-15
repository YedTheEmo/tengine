#include "tengine/Platform/Audio/Audio.h"

#include "SDLSession.h"
#include "tengine/Assets/AssetManager.h"

#include <algorithm>
#include <array>
#include <atomic>
#include <cmath>
#include <cstring>
#include <iterator>
#include <limits>
#include <utility>
#include <vector>

namespace tengine::platform::audio {

static bool validGain(float Gain) {
  return std::isfinite(Gain) && Gain >= 0 && Gain <= 1;
}

static uint64_t nextOwner() {
  static std::atomic<uint64_t> Next{0};
  return ++Next;
}

namespace {
class StreamLock {
public:
  explicit StreamLock(SDL_AudioStream *Stream)
      : Stream(Stream), Locked(SDL_LockAudioStream(Stream)) {}

  ~StreamLock() {
    if (Locked)
      SDL_UnlockAudioStream(Stream);
  }

  StreamLock(const StreamLock &) = delete;
  StreamLock &operator=(const StreamLock &) = delete;

  explicit operator bool() const { return Locked; }

private:
  SDL_AudioStream *Stream;
  bool Locked;
};
} // namespace

struct AudioService::Impl {
  struct Voice {
    uint64_t Generation = 0;
    assets::ScopeID Scope;
    std::vector<float> Samples;
    size_t Cursor = 0;
    float Volume = 1;
    bool Loop = false;
    PlaybackState Playback = PlaybackState::Stopped;
  };

  std::shared_ptr<detail::SDLSession> Session;
  SDL_AudioStream *Stream = nullptr;
  SDL_AudioSpec Format{};
  uint64_t Owner = nextOwner();
  float MasterVolume = 1;
  bool Failed = false;
  std::vector<Voice> Voices;

  ~Impl() {
    if (Stream)
      SDL_DestroyAudioStream(Stream);
  }

  Voice *find(PlaybackHandle Playback) {
    if (Playback.Owner != Owner || Playback.Index >= Voices.size())
      return nullptr;
    auto &Voice = Voices[Playback.Index];
    return Playback.Generation != 0 && Playback.Generation == Voice.Generation
               ? &Voice
               : nullptr;
  }

  static void SDLCALL mix(void *Userdata, SDL_AudioStream *Stream,
                          int AdditionalAmount, int TotalAmount) {
    static_cast<void>(TotalAmount);
    auto &State = *static_cast<Impl *>(Userdata);
    if (AdditionalAmount <= 0 || State.Failed)
      return;
    constexpr size_t Capacity = 4096;
    std::array<double, Capacity> Mixed{};
    std::array<float, Capacity> Output{};
    const auto Channels = static_cast<size_t>(State.Format.channels);
    const auto FrameBytes = Channels * sizeof(float);
    size_t Remaining =
        ((static_cast<size_t>(AdditionalAmount) + FrameBytes - 1) /
         FrameBytes) *
        Channels;
    const size_t BlockSize = Capacity / Channels * Channels;

    // Mix complete audio frames in fixed-size blocks.
    while (Remaining > 0) {
      const size_t Count = std::min(Remaining, BlockSize);
      std::fill_n(Mixed.begin(), Count, 0);
      for (auto &Voice : State.Voices) {
        if (Voice.Playback != PlaybackState::Playing)
          continue;
        size_t Offset = 0;
        while (Offset < Count) {
          const size_t Available = Voice.Samples.size() - Voice.Cursor;
          const size_t Take = std::min(Count - Offset, Available);
          for (size_t I = 0; I < Take; ++I)
            Mixed[Offset + I] +=
                static_cast<double>(Voice.Samples[Voice.Cursor + I]) *
                Voice.Volume;
          Offset += Take;
          Voice.Cursor += Take;
          if (Voice.Cursor == Voice.Samples.size()) {
            if (Voice.Loop)
              Voice.Cursor = 0;
            else {
              Voice.Playback = PlaybackState::Stopped;
              break;
            }
          }
        }
      }

      // Apply master volume and clamp the mixed output.
      for (size_t I = 0; I < Count; ++I)
        Output[I] = static_cast<float>(
            std::clamp(Mixed[I] * State.MasterVolume, -1.0, 1.0));
      if (!SDL_PutAudioStreamData(Stream, Output.data(),
                                  static_cast<int>(Count * sizeof(float)))) {
        State.Failed = true;
        for (auto &Voice : State.Voices)
          Voice.Playback = PlaybackState::Stopped;
        return;
      }
      Remaining -= Count;
    }
  }
};

Expected<std::unique_ptr<AudioService>>
AudioService::create(const Options &Options) {
  if (!Options.SampleRate ||
      Options.SampleRate >
          static_cast<uint32_t>(std::numeric_limits<int>::max()) ||
      !Options.Channels || Options.Channels > 8 ||
      !validGain(Options.MasterVolume))
    return makeError("tengine: invalid audio sample rate, channels or volume");
  auto Session = detail::SDLSession::create(SDL_INIT_AUDIO);
  if (!Session)
    return Session.takeError();
  auto State = std::make_unique<Impl>();
  State->Session = std::move(*Session);
  State->MasterVolume = Options.MasterVolume;
  State->Format.format = SDL_AUDIO_F32;
  State->Format.channels = static_cast<int>(Options.Channels);
  State->Format.freq = static_cast<int>(Options.SampleRate);
  State->Stream =
      SDL_OpenAudioDeviceStream(SDL_AUDIO_DEVICE_DEFAULT_PLAYBACK,
                                &State->Format, Impl::mix, State.get());
  if (!State->Stream)
    return detail::sdlError("cannot open audio output");
  if (!SDL_ResumeAudioStreamDevice(State->Stream))
    return detail::sdlError("cannot start audio output");
  return std::unique_ptr<AudioService>(new AudioService(std::move(State)));
}

AudioService::AudioService(std::unique_ptr<Impl> State)
    : State(std::move(State)) {}

AudioService::~AudioService() = default;

Expected<PlaybackHandle> AudioService::play(assets::AudioHandle Audio,
                                            const assets::AssetManager &Assets,
                                            const PlaybackOptions &Options) {
  if (!validGain(Options.Volume))
    return makeError("tengine: playback volume must be in [0, 1]");
  auto Resource = Assets.audio(Audio);
  if (!Resource)
    return Resource.takeError();
  const auto &Data = **Resource;
  if (!Data.SampleRate ||
      Data.SampleRate >
          static_cast<uint32_t>(std::numeric_limits<int>::max()) ||
      !Data.Channels || Data.Channels > 8 || Data.InterleavedSamples.empty() ||
      Data.InterleavedSamples.size() % Data.Channels != 0 ||
      Data.InterleavedSamples.size() >
          static_cast<size_t>(std::numeric_limits<int>::max()) /
              sizeof(float) ||
      !std::all_of(Data.InterleavedSamples.begin(),
                   Data.InterleavedSamples.end(),
                   [](float Sample) { return std::isfinite(Sample); }))
    return makeError("tengine: invalid or oversized audio asset");

  // Convert samples to the output format before mixing.
  SDL_AudioSpec Source{};
  Source.format = SDL_AUDIO_F32;
  Source.channels = static_cast<int>(Data.Channels);
  Source.freq = static_cast<int>(Data.SampleRate);
  Uint8 *Converted = nullptr;
  int ConvertedLength = 0;
  if (!SDL_ConvertAudioSamples(
          &Source,
          reinterpret_cast<const Uint8 *>(Data.InterleavedSamples.data()),
          static_cast<int>(Data.InterleavedSamples.size() * sizeof(float)),
          &State->Format, &Converted, &ConvertedLength))
    return detail::sdlError("cannot convert audio asset");
  const std::unique_ptr<Uint8, decltype(&SDL_free)> Owner(Converted, SDL_free);
  const auto FrameBytes =
      static_cast<size_t>(State->Format.channels) * sizeof(float);
  if (!Converted || ConvertedLength <= 0 ||
      static_cast<size_t>(ConvertedLength) % FrameBytes != 0)
    return makeError("tengine: converted audio contains no complete frames");
  std::vector<float> Samples(static_cast<size_t>(ConvertedLength) /
                             sizeof(float));
  std::memcpy(Samples.data(), Converted, static_cast<size_t>(ConvertedLength));
  if (!std::all_of(Samples.begin(), Samples.end(),
                   [](float Sample) { return std::isfinite(Sample); }))
    return makeError("tengine: converted audio contains non-finite samples");

  StreamLock Lock(State->Stream);
  if (!Lock)
    return detail::sdlError("cannot lock audio output");
  if (State->Failed)
    return makeError("tengine: audio output stream has failed");

  // Reuse a stopped voice; change its generation to invalidate old handles.
  auto VoiceEntry = std::find_if(
      State->Voices.begin(), State->Voices.end(), [](const Impl::Voice &Voice) {
        return Voice.Playback == PlaybackState::Stopped;
      });
  if (VoiceEntry == State->Voices.end()) {
    if (State->Voices.size() >= std::numeric_limits<uint32_t>::max())
      return makeError("tengine: audio playback handle capacity exhausted");
    State->Voices.emplace_back();
    VoiceEntry = std::prev(State->Voices.end());
  }

  if (++VoiceEntry->Generation == 0)
    ++VoiceEntry->Generation;
  VoiceEntry->Scope = Audio.scope();
  VoiceEntry->Samples = std::move(Samples);
  VoiceEntry->Cursor = 0;
  VoiceEntry->Volume = Options.Volume;
  VoiceEntry->Loop = Options.Loop;
  VoiceEntry->Playback = PlaybackState::Playing;
  PlaybackHandle Result;
  Result.Owner = State->Owner;
  Result.Index = static_cast<uint32_t>(VoiceEntry - State->Voices.begin());
  Result.Generation = VoiceEntry->Generation;
  return Result;
}

Error AudioService::pause(PlaybackHandle Playback) {
  StreamLock Lock(State->Stream);
  if (!Lock)
    return detail::sdlError("cannot lock audio output");
  auto *Voice = State->find(Playback);
  if (!Voice || Voice->Playback == PlaybackState::Stopped)
    return makeError("tengine: cannot pause invalid or stopped playback");
  Voice->Playback = PlaybackState::Paused;
  return Error::success();
}

Error AudioService::resume(PlaybackHandle Playback) {
  StreamLock Lock(State->Stream);
  if (!Lock)
    return detail::sdlError("cannot lock audio output");
  auto *Voice = State->find(Playback);
  if (!Voice || Voice->Playback == PlaybackState::Stopped)
    return makeError("tengine: cannot resume invalid or stopped playback");
  Voice->Playback = PlaybackState::Playing;
  return Error::success();
}

Error AudioService::stop(PlaybackHandle Playback) {
  StreamLock Lock(State->Stream);
  if (!Lock)
    return detail::sdlError("cannot lock audio output");
  auto *Voice = State->find(Playback);
  if (!Voice)
    return makeError("tengine: invalid playback handle");
  Voice->Playback = PlaybackState::Stopped;
  Voice->Samples.clear();
  return Error::success();
}

Expected<PlaybackState> AudioService::state(PlaybackHandle Playback) const {
  StreamLock Lock(State->Stream);
  if (!Lock)
    return detail::sdlError("cannot lock audio output");
  auto *Voice = State->find(Playback);
  if (!Voice)
    return makeError("tengine: invalid playback handle");
  return Voice->Playback;
}

Error AudioService::setVolume(PlaybackHandle Playback, float Volume) {
  if (!validGain(Volume))
    return makeError("tengine: playback volume must be in [0, 1]");
  StreamLock Lock(State->Stream);
  if (!Lock)
    return detail::sdlError("cannot lock audio output");
  auto *Voice = State->find(Playback);
  if (!Voice)
    return makeError("tengine: invalid playback handle");
  Voice->Volume = Volume;
  return Error::success();
}

Error AudioService::setMasterVolume(float Volume) {
  if (!validGain(Volume))
    return makeError("tengine: master volume must be in [0, 1]");
  StreamLock Lock(State->Stream);
  if (!Lock)
    return detail::sdlError("cannot lock audio output");
  State->MasterVolume = Volume;
  return Error::success();
}

float AudioService::masterVolume() const {
  StreamLock Lock(State->Stream);
  return Lock ? State->MasterVolume : 0;
}

void AudioService::stopScope(assets::ScopeID Scope) {
  StreamLock Lock(State->Stream);
  if (!Lock) {
    SDL_LogError(SDL_LOG_CATEGORY_APPLICATION, "%s", SDL_GetError());
    return;
  }
  for (auto &Voice : State->Voices)
    if (Voice.Scope == Scope) {
      Voice.Playback = PlaybackState::Stopped;
      Voice.Samples.clear();
    }
}

void AudioService::stopAll() {
  StreamLock Lock(State->Stream);
  if (!Lock) {
    SDL_LogError(SDL_LOG_CATEGORY_APPLICATION, "%s", SDL_GetError());
    return;
  }
  for (auto &Voice : State->Voices) {
    Voice.Playback = PlaybackState::Stopped;
    Voice.Samples.clear();
  }
}
} // namespace tengine::platform::audio

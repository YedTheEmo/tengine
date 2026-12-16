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

static bool validPitch(float Pitch) {
  return std::isfinite(Pitch) && Pitch > 0;
}

static bool validListener(const Listener &State) {
  if (!math::isFinite(State.Position) || !math::isFinite(State.Forward) ||
      !math::isFinite(State.Up))
    return false;
  auto ForwardNorm = math::normalized(State.Forward);
  auto UpNorm = math::normalized(State.Up);
  if (!ForwardNorm || !UpNorm)
    return false;
  auto RightNorm = math::normalized(math::cross(*ForwardNorm, *UpNorm));
  return static_cast<bool>(RightNorm);
}

static bool validSpatialOptions(const PlaybackOptions &Options) {
  if (!Options.Spatial)
    return true;
  return math::isFinite(Options.Position) &&
         std::isfinite(Options.MinDistance) && Options.MinDistance >= 0 &&
         std::isfinite(Options.MaxDistance) &&
         Options.MaxDistance > Options.MinDistance;
}

static float sampleCatmullRom(const std::vector<float> &Samples,
                              size_t FrameCount, size_t Channels,
                              size_t Channel, double FrameCursor, bool Loop) {
  const auto Count = static_cast<ptrdiff_t>(FrameCount);
  const auto Base = static_cast<ptrdiff_t>(std::floor(FrameCursor));
  const float T = static_cast<float>(FrameCursor - static_cast<double>(Base));
  auto SampleAt = [&](ptrdiff_t Frame) {
    ptrdiff_t Index = 0;
    if (Loop) {
      Index = Frame % Count;
      if (Index < 0)
        Index += Count;
    } else {
      Index = std::clamp<ptrdiff_t>(Frame, 0, Count - 1);
    }
    return Samples[static_cast<size_t>(Index) * Channels + Channel];
  };
  const float P0 = SampleAt(Base - 1);
  const float P1 = SampleAt(Base);
  const float P2 = SampleAt(Base + 1);
  const float P3 = SampleAt(Base + 2);
  const float T2 = T * T;
  const float T3 = T2 * T;
  return 0.5f * ((2.0f * P1) + (-P0 + P2) * T +
                 (2.0f * P0 - 5.0f * P1 + 4.0f * P2 - P3) * T2 +
                 (-P0 + 3.0f * P1 - 3.0f * P2 + P3) * T3);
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
    double FrameCursor = 0;
    float Volume = 1;
    float Pitch = 1;
    bool Loop = false;
    bool Spatial = false;
    math::Vector3 Position{0, 0, 0};
    float MinDistance = 1;
    float MaxDistance = 30;
    float LowPassState = 0;
    PlaybackState Playback = PlaybackState::Stopped;
  };

  std::shared_ptr<detail::SDLSession> Session;
  SDL_AudioStream *Stream = nullptr;
  SDL_AudioSpec Format{};
  uint64_t Owner = nextOwner();
  float MasterVolume = 1;
  Listener ListenerState;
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
    auto ForwardNorm = math::normalized(State.ListenerState.Forward);
    const math::Vector3 ListenerForward =
        ForwardNorm ? *ForwardNorm : math::Vector3{0, 0, -1};
    auto RightNorm = math::normalized(
        math::cross(ListenerForward, State.ListenerState.Up));
    const math::Vector3 ListenerRight =
        RightNorm ? *RightNorm : math::Vector3{1, 0, 0};

    // Mix complete audio frames in fixed-size blocks.
    while (Remaining > 0) {
      const size_t Count = std::min(Remaining, BlockSize);
      const size_t BlockFrames = Count / Channels;
      std::fill_n(Mixed.begin(), Count, 0);
      for (auto &Voice : State.Voices) {
        if (Voice.Playback != PlaybackState::Playing)
          continue;
        const size_t FrameCount = Voice.Samples.size() / Channels;
        if (FrameCount == 0) {
          Voice.Playback = PlaybackState::Stopped;
          continue;
        }
        float Attenuation = 1.0f;
        float Pan = 0.0f;
        float RearBlend = 0.0f;
        if (Voice.Spatial) {
          const math::Vector3 Offset =
              Voice.Position - State.ListenerState.Position;
          const float DistSq = math::dot(Offset, Offset);
          if (DistSq > 1e-12f) {
            const float Dist = std::sqrt(DistSq);
            const math::Vector3 Dir = Offset * (1.0f / Dist);
            const float Range = Voice.MaxDistance - Voice.MinDistance;
            const float NormDist =
                std::clamp((Dist - Voice.MinDistance) / Range, 0.0f, 1.0f);
            Attenuation = (1.0f - NormDist) * (1.0f - NormDist);
            Pan = std::clamp(math::dot(Dir, ListenerRight), -1.0f, 1.0f);
            RearBlend =
                std::clamp(-math::dot(Dir, ListenerForward), 0.0f, 1.0f);
          }
        }
        const float RearGain = 1.0f - 0.15f * RearBlend;
        const float LowPassAlpha = 1.0f - 0.75f * RearBlend;
        constexpr float QuarterPi = 0.7853981633974483f;
        const float Angle = (Pan + 1.0f) * QuarterPi;
        const float LeftGain =
            std::cos(Angle) * Attenuation * RearGain * Voice.Volume;
        const float RightGain =
            std::sin(Angle) * Attenuation * RearGain * Voice.Volume;
        const float MonoGain = Attenuation * RearGain * Voice.Volume;

        for (size_t Frame = 0; Frame < BlockFrames; ++Frame) {
          if (!Voice.Spatial) {
            for (size_t Ch = 0; Ch < Channels; ++Ch) {
              const float Sample =
                  sampleCatmullRom(Voice.Samples, FrameCount, Channels, Ch,
                                   Voice.FrameCursor, Voice.Loop);
              Mixed[Frame * Channels + Ch] +=
                  static_cast<double>(Sample) * Voice.Volume;
            }
          } else {
            float Mono = 0.0f;
            for (size_t Ch = 0; Ch < Channels; ++Ch)
              Mono += sampleCatmullRom(Voice.Samples, FrameCount, Channels, Ch,
                                       Voice.FrameCursor, Voice.Loop);
            Mono /= static_cast<float>(Channels);
            if (RearBlend > 0.0f) {
              Voice.LowPassState += LowPassAlpha * (Mono - Voice.LowPassState);
              Mono = Voice.LowPassState;
            } else {
              Voice.LowPassState = Mono;
            }
            if (Channels >= 2) {
              Mixed[Frame * Channels] += static_cast<double>(Mono) * LeftGain;
              Mixed[Frame * Channels + 1] +=
                  static_cast<double>(Mono) * RightGain;
            } else {
              Mixed[Frame] += static_cast<double>(Mono) * MonoGain;
            }
          }

          Voice.FrameCursor += static_cast<double>(Voice.Pitch);
          if (Voice.FrameCursor >= static_cast<double>(FrameCount)) {
            if (Voice.Loop)
              Voice.FrameCursor = std::fmod(Voice.FrameCursor,
                                            static_cast<double>(FrameCount));
            else {
              Voice.Playback = PlaybackState::Stopped;
              break;
            }
          }
        }
      }

      // Apply master volume and soft-limit the mixed output.
      for (size_t I = 0; I < Count; ++I)
        Output[I] = static_cast<float>(std::tanh(Mixed[I] * State.MasterVolume));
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
  if (!validPitch(Options.Pitch))
    return makeError("tengine: playback pitch must be finite and > 0");
  if (!validSpatialOptions(Options))
    return makeError("tengine: invalid spatial audio options");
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
  VoiceEntry->FrameCursor = 0;
  VoiceEntry->Volume = Options.Volume;
  VoiceEntry->Pitch = Options.Pitch;
  VoiceEntry->Loop = Options.Loop;
  VoiceEntry->Spatial = Options.Spatial;
  VoiceEntry->Position = Options.Position;
  VoiceEntry->MinDistance = Options.MinDistance;
  VoiceEntry->MaxDistance = Options.MaxDistance;
  VoiceEntry->LowPassState = 0;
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

Error AudioService::setListener(const Listener &State) {
  if (!validListener(State))
    return makeError("tengine: invalid audio listener orientation");
  StreamLock Lock(this->State->Stream);
  if (!Lock)
    return detail::sdlError("cannot lock audio output");
  this->State->ListenerState = State;
  return Error::success();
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

Error AudioService::setPitch(PlaybackHandle Playback, float Pitch) {
  if (!validPitch(Pitch))
    return makeError("tengine: playback pitch must be finite and > 0");
  StreamLock Lock(State->Stream);
  if (!Lock)
    return detail::sdlError("cannot lock audio output");
  auto *Voice = State->find(Playback);
  if (!Voice)
    return makeError("tengine: invalid playback handle");
  Voice->Pitch = Pitch;
  return Error::success();
}

Error AudioService::setPosition(PlaybackHandle Playback,
                                const math::Vector3 &Position) {
  if (!math::isFinite(Position))
    return makeError("tengine: audio position must be finite");
  StreamLock Lock(State->Stream);
  if (!Lock)
    return detail::sdlError("cannot lock audio output");
  auto *Voice = State->find(Playback);
  if (!Voice)
    return makeError("tengine: invalid playback handle");
  Voice->Position = Position;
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

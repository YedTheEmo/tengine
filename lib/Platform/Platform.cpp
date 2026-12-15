#include "tengine/Platform/Platform.h"

#include "PlatformAccess.h"

#include <utility>

namespace tengine::platform {
struct Platform::Impl {
  std::shared_ptr<input::InputService> Input =
      std::make_shared<input::InputService>();
  window::WindowService Windows;
  std::unique_ptr<audio::AudioService> Audio;
};

Expected<std::unique_ptr<Platform>> Platform::create(const Options &Options) {
  auto State = std::make_unique<Impl>();

  // Connect window events to the input service.
  detail::Access::connect(State->Windows, State->Input);
  if (auto Failure = detail::Access::initialize(State->Windows))
    return Failure;

  auto Audio = audio::AudioService::create(Options.Audio);
  if (!Audio)
    return Audio.takeError();
  State->Audio = std::move(*Audio);
  return std::unique_ptr<Platform>(new Platform(std::move(State)));
}

Platform::Platform(std::unique_ptr<Impl> State) : State(std::move(State)) {}

Platform::~Platform() = default;

input::InputService &Platform::input() { return *State->Input; }

window::WindowService &Platform::windows() { return State->Windows; }

audio::AudioService &Platform::audio() { return *State->Audio; }
} // namespace tengine::platform

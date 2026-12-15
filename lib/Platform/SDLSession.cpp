#include "SDLSession.h"

#define SDL_MAIN_HANDLED
#include <SDL3/SDL_main.h>

#include <mutex>

namespace tengine::platform::detail {
Error sdlError(const std::string &Operation) {
  return makeError("tengine: " + Operation + ": " + SDL_GetError());
}

Expected<std::shared_ptr<SDLSession>> SDLSession::create(SDL_InitFlags Flags) {
  // We provide main(), so tell SDL its main setup is handled.
  static std::once_flag MainReady;
  std::call_once(MainReady, [] { SDL_SetMainReady(); });

  if (!SDL_InitSubSystem(Flags))
    return sdlError("SDL initialization failed");
  return std::shared_ptr<SDLSession>(new SDLSession(Flags));
}

SDLSession::SDLSession(SDL_InitFlags Flags) : Flags(Flags) {}

SDLSession::~SDLSession() { SDL_QuitSubSystem(Flags); }
} // namespace tengine::platform::detail

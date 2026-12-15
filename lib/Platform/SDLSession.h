#ifndef TENGINE_LIB_PLATFORM_SDLSESSION_H
#define TENGINE_LIB_PLATFORM_SDLSESSION_H

#include "tengine/Support/Error.h"

#include <SDL3/SDL.h>

#include <memory>
#include <string>

namespace tengine::platform::detail {
Error sdlError(const std::string &Operation);

class SDLSession {
public:
  static Expected<std::shared_ptr<SDLSession>> create(SDL_InitFlags Flags);
  ~SDLSession();
  SDLSession(const SDLSession &) = delete;
  SDLSession &operator=(const SDLSession &) = delete;

private:
  explicit SDLSession(SDL_InitFlags Flags);
  SDL_InitFlags Flags;
};
} // namespace tengine::platform::detail

#endif // TENGINE_LIB_PLATFORM_SDLSESSION_H

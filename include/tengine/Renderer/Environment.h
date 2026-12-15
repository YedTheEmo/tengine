//==------------------ Environment.h - Shader environment ------------------==//
//
// Resolution, time, pointer, and custom values passed to shaders.
//
//==------------------------------------------------------------------------==//

#ifndef TENGINE_RENDERER_ENVIRONMENT_H
#define TENGINE_RENDERER_ENVIRONMENT_H

#include <array>
#include <cstdint>

namespace tengine::renderer {
struct Environment {
  std::array<float, 2> Resolution{};
  float RealTime = 0;
  uint32_t FrameIndex = 0;
  std::array<float, 2> Pointer{};
  std::array<float, 2> Custom{};
};
} // namespace tengine::renderer

#endif // TENGINE_RENDERER_ENVIRONMENT_H

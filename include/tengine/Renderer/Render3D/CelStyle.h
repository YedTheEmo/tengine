//==----------------------- CelStyle.h - Cel shading -----------------------==//
//
// Lighting bands, colors, and outlines for cel shading.
//
//==------------------------------------------------------------------------==//

#ifndef TENGINE_RENDERER_RENDER3D_CELSTYLE_H
#define TENGINE_RENDERER_RENDER3D_CELSTYLE_H

#include "tengine/Math/Math.h"

#include <array>
#include <cstdint>

namespace tengine::renderer {
struct OutlineStyle {
  uint32_t WidthPixels = 2;
  std::array<float, 4> Color = {0, 0, 0, 1};
  float SharpAngleDegrees = 45;
  float DepthSensitivity = .02f;
};

struct CelStyle {
  math::Vector3 DirectionToLight = {-.4f, .8f, .6f};
  std::array<float, 3> LightColor = {1, 1, 1};
  std::array<std::array<float, 3>, 3> Bands = {
      {{.25f, .25f, .25f}, {.6f, .6f, .6f}, {1, 1, 1}}};
  std::array<float, 2> Thresholds = {.35f, .7f};
  OutlineStyle Outline;
};

Error validate(const CelStyle &Style);
} // namespace tengine::renderer

#endif // TENGINE_RENDERER_RENDER3D_CELSTYLE_H

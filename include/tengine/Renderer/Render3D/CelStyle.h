//==----------------------- CelStyle.h - Cel shading -----------------------==//
//
// Lighting bands, colors, and outlines for cel shading.
//
//==------------------------------------------------------------------------==//

#ifndef TENGINE_RENDERER_RENDER3D_CELSTYLE_H
#define TENGINE_RENDERER_RENDER3D_CELSTYLE_H

#include "tengine/Assets/Asset.h"
#include "tengine/Math/Math.h"
#include "tengine/Renderer/ShaderInterface.h"

#include <array>
#include <cstdint>
#include <optional>

namespace tengine::renderer {
struct OutlineStyle {
  uint32_t WidthPixels = 2;
  std::array<float, 4> Color = {0, 0, 0, 1};
  float SharpAngleDegrees = 45;
  float DepthSensitivity = .02f;
};

struct FogStyle {
  std::array<float, 3> Color = {0, 0, 0};
  float StartDistance = 0;
  float EndDistance = 0;
  float HeightBottom = 0;
  float HeightTop = 0;
  float HeightDensity = 0;
};

struct CelStyle {
  math::Vector3 DirectionToLight = {-.4f, .8f, .6f};
  std::array<float, 3> LightColor = {1, 1, 1};
  std::array<float, 3> AmbientColor = {0, 0, 0};
  std::array<std::array<float, 3>, 3> Bands = {
      {{.25f, .25f, .25f}, {.6f, .6f, .6f}, {1, 1, 1}}};
  std::array<float, 2> Thresholds = {.35f, .7f};
  float ShadowVisibility = .35f;
  float ShadowDistance = 40.0f;
  OutlineStyle Outline;
  FogStyle Fog;
};

struct PointLight {
  math::Vector3 Position;
  float Radius = 10.0f;
  std::array<float, 3> Color = {1, 1, 1};
  float Intensity = 1.0f;
  bool CastShadows = false;
};

struct SpotLight {
  math::Vector3 Position;
  math::Vector3 Direction = {0, -1, 0};
  float Range = 15.0f;
  float InnerAngleDegrees = 20.0f;
  float OuterAngleDegrees = 35.0f;
  std::array<float, 3> Color = {1, 1, 1};
  float Intensity = 1.0f;
  bool CastShadows = false;
};

enum class SkyMode { None, Gradient, Texture2D };

enum class SkyProjection { Equirectangular, Screen };

struct SkyStyle {
  SkyMode Mode = SkyMode::None;
  SkyProjection Projection = SkyProjection::Equirectangular;
  std::array<float, 3> TopColor = {.15f, .35f, .7f};
  std::array<float, 3> HorizonColor = {.6f, .75f, .9f};
  std::array<float, 3> BottomColor = {.2f, .2f, .25f};
  assets::TextureHandle Texture;
  std::optional<ShaderProgram> ProgramOverride;
};

enum class PostProcessStage { BeforeOverlays, BeforeUI, AfterUI };

struct PostProcessStyle {
  PostProcessStage Stage = PostProcessStage::BeforeUI;
  std::optional<ShaderProgram> ProgramOverride;
};

Error validate(const CelStyle &Style);
Error validate(const PointLight &Light);
Error validate(const SpotLight &Light);
Error validate(const SkyStyle &Style);
Error validate(const PostProcessStyle &Style);
} // namespace tengine::renderer

#endif // TENGINE_RENDERER_RENDER3D_CELSTYLE_H

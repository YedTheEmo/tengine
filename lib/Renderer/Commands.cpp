#include "tengine/Renderer/Frame.h"

#include <cmath>

namespace tengine::renderer {
void Draw3D::mesh(const MeshDraw &Draw) { Commands.emplace_back(Draw); }

void Draw3D::model(const ModelDraw &Draw) { Commands.emplace_back(Draw); }

void Draw3D::sprite(const SpriteDraw &Draw) { Commands.emplace_back(Draw); }

std::span<const WorldDraw> Draw3D::commands() const { return Commands; }

void Draw3D::clear() { Commands.clear(); }

void Draw2D::setCanvas(float Width, float Height) {
  Canvas = {Width, Height};
  for (auto &Value : CommandCanvases)
    Value = Canvas;
}

std::array<float, 2> Draw2D::canvas() const { return Canvas; }

void Draw2D::quad(const Quad &Value) {
  // Keep command and canvas arrays aligned if allocation fails.
  CommandCanvases.push_back(Canvas);
  try {
    Commands.push_back(Value);
  } catch (...) {
    CommandCanvases.pop_back();
    throw;
  }
}

std::span<const Quad> Draw2D::commands() const { return Commands; }

void Draw2D::clear() {
  Commands.clear();
  CommandCanvases.clear();
}

void Draw2D::append(const Draw2D &Other) {
  if (this == &Other) {
    const auto Copy = Other;
    append(Copy);
    return;
  }
  if (Commands.empty()) {
    Canvas = Other.Canvas;
    Commands = Other.Commands;
    CommandCanvases = Other.CommandCanvases;
    return;
  }

  // Convert appended bounds into this canvas when both canvas sizes are set.
  for (size_t I = 0; I < Other.Commands.size(); ++I) {
    auto Command = Other.Commands[I];
    const auto Source = Other.CommandCanvases[I];
    const bool Scale =
        Canvas[0] > 0 && Canvas[1] > 0 && Source[0] > 0 && Source[1] > 0;
    auto Convert = [&](Rect &Bounds) {
      if (Scale) {
        Bounds.X *= Canvas[0] / Source[0];
        Bounds.Width *= Canvas[0] / Source[0];
        Bounds.Y *= Canvas[1] / Source[1];
        Bounds.Height *= Canvas[1] / Source[1];
      }
    };
    Convert(Command.Bounds);
    if (Command.Clip)
      Convert(*Command.Clip);
    CommandCanvases.push_back(Scale ? Canvas : Source);
    try {
      Commands.push_back(std::move(Command));
    } catch (...) {
      CommandCanvases.pop_back();
      throw;
    }
  }
}

Error validate(const CelStyle &Style) {
  if (!math::normalized(Style.DirectionToLight))
    return makeError("tengine: cel light direction must be finite and nonzero");
  auto Color = [](const auto &Values) {
    for (float Value : Values)
      if (!std::isfinite(Value) || Value < 0 || Value > 1)
        return false;
    return true;
  };
  if (!Color(Style.LightColor) || !Color(Style.AmbientColor) ||
      !Color(Style.Outline.Color))
    return makeError("tengine: cel colors must be within [0,1]");
  for (const auto &Band : Style.Bands)
    if (!Color(Band))
      return makeError("tengine: cel band colors must be within [0,1]");
  if (!std::isfinite(Style.Thresholds[0]) ||
      !std::isfinite(Style.Thresholds[1]) || Style.Thresholds[0] < 0 ||
      Style.Thresholds[0] >= Style.Thresholds[1] || Style.Thresholds[1] > 1)
    return makeError("tengine: cel thresholds must be ordered within [0,1]");
  if (!std::isfinite(Style.ShadowVisibility) || Style.ShadowVisibility < 0 ||
      Style.ShadowVisibility > 1)
    return makeError("tengine: cel shadow visibility must be within [0,1]");
  if (!std::isfinite(Style.ShadowDistance) || Style.ShadowDistance <= 0)
    return makeError("tengine: cel shadow distance must be positive");
  const auto &O = Style.Outline;
  if (O.WidthPixels > 8 || !std::isfinite(O.SharpAngleDegrees) ||
      O.SharpAngleDegrees <= 0 || O.SharpAngleDegrees > 180 ||
      !std::isfinite(O.DepthSensitivity) || O.DepthSensitivity <= 0)
    return makeError("tengine: invalid cel outline parameters");
  const auto &F = Style.Fog;
  if (!Color(F.Color))
    return makeError("tengine: fog color must be within [0,1]");
  if (!std::isfinite(F.StartDistance) || !std::isfinite(F.EndDistance) ||
      F.StartDistance < 0 || F.EndDistance < 0 ||
      (F.EndDistance > 0 && F.StartDistance >= F.EndDistance))
    return makeError("tengine: invalid cel fog distance range");
  if (!std::isfinite(F.HeightBottom) || !std::isfinite(F.HeightTop) ||
      !std::isfinite(F.HeightDensity) || F.HeightDensity < 0 ||
      F.HeightDensity > 1 ||
      (F.HeightDensity > 0 && F.HeightBottom >= F.HeightTop))
    return makeError("tengine: invalid cel fog height parameters");
  return Error::success();
}

Error validate(const PointLight &Light) {
  if (!math::isFinite(Light.Position))
    return makeError("tengine: point light position must be finite");
  if (!std::isfinite(Light.Radius) || Light.Radius <= 0)
    return makeError("tengine: point light radius must be positive");
  for (float Value : Light.Color)
    if (!std::isfinite(Value) || Value < 0 || Value > 1)
      return makeError("tengine: point light color must be within [0,1]");
  if (!std::isfinite(Light.Intensity) || Light.Intensity < 0)
    return makeError("tengine: point light intensity must be non-negative");
  return Error::success();
}

Error validate(const SpotLight &Light) {
  if (!math::isFinite(Light.Position) || !math::isFinite(Light.Direction))
    return makeError(
        "tengine: spot light position and direction must be finite");
  if (!math::normalized(Light.Direction))
    return makeError("tengine: spot light direction must be non-zero");
  if (!std::isfinite(Light.Range) || Light.Range <= 0)
    return makeError("tengine: spot light range must be positive");
  if (!std::isfinite(Light.InnerAngleDegrees) ||
      !std::isfinite(Light.OuterAngleDegrees) || Light.InnerAngleDegrees < 0 ||
      Light.OuterAngleDegrees < Light.InnerAngleDegrees ||
      Light.OuterAngleDegrees > 90)
    return makeError("tengine: invalid spot light cone angles");
  for (float Value : Light.Color)
    if (!std::isfinite(Value) || Value < 0 || Value > 1)
      return makeError("tengine: spot light color must be within [0,1]");
  if (!std::isfinite(Light.Intensity) || Light.Intensity < 0)
    return makeError("tengine: spot light intensity must be non-negative");
  return Error::success();
}

Error validate(const SkyStyle &Style) {
  if (Style.Mode != SkyMode::None && Style.Mode != SkyMode::Gradient &&
      Style.Mode != SkyMode::Texture2D)
    return makeError("tengine: unsupported sky mode");
  if (Style.Projection != SkyProjection::Equirectangular &&
      Style.Projection != SkyProjection::Screen)
    return makeError("tengine: unsupported sky projection");
  auto Color = [](const auto &Values) {
    for (float Value : Values)
      if (!std::isfinite(Value) || Value < 0 || Value > 1)
        return false;
    return true;
  };
  if (!Color(Style.TopColor) || !Color(Style.HorizonColor) ||
      !Color(Style.BottomColor))
    return makeError("tengine: sky colors must be within [0,1]");
  if (Style.ProgramOverride &&
      (!Style.ProgramOverride->Vertex || !Style.ProgramOverride->Fragment))
    return makeError("tengine: custom sky program requires vertex and fragment "
                     "shaders");
  return Error::success();
}

Error validate(const PostProcessStyle &Style) {
  if (Style.Stage != PostProcessStage::BeforeOverlays &&
      Style.Stage != PostProcessStage::BeforeUI &&
      Style.Stage != PostProcessStage::AfterUI)
    return makeError("tengine: unsupported post-process stage");
  if (Style.ProgramOverride &&
      (!Style.ProgramOverride->Vertex || !Style.ProgramOverride->Fragment))
    return makeError(
        "tengine: custom post-process program requires vertex and fragment "
        "shaders");
  return Error::success();
}
} // namespace tengine::renderer

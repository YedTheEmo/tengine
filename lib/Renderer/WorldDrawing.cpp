#include "RendererInternal.h"

#include <cmath>
#include <limits>
#include <numbers>
#include <type_traits>

namespace tengine::renderer::detail {

static math::Vector3 column(const math::Matrix4 &M, unsigned I) {
  return {M.Elements[I * 4], M.Elements[I * 4 + 1], M.Elements[I * 4 + 2]};
}

static math::Matrix4 spritePlacementForTarget(const SpriteDraw &Draw,
                                              math::Vector3 TargetDirection,
                                              math::Vector3 FallbackRight,
                                              math::Vector3 FallbackUp) {
  const auto &Options = Draw.Options;
  auto Placement = Draw.Placement;
  normalMatrix(Placement);
  if (Options.Orientation != scene::SpriteOrientation::Fixed) {
    math::Vector3 Right;
    math::Vector3 Up;
    math::Vector3 Normal;
    if (Options.Orientation == scene::SpriteOrientation::Full) {
      Normal = take(math::normalized(TargetDirection));
      const math::Vector3 Hint =
          std::abs(Normal.Y) > .99f ? math::Vector3{0, 0, 1} : FallbackUp;
      Right = take(math::normalized(math::cross(Hint, Normal)));
      Up = take(math::normalized(math::cross(Normal, Right)));
    } else {
      auto Direction = TargetDirection;
      Direction.Y = 0;
      if (math::dot(Direction, Direction) < 1e-12f)
        Direction = FallbackRight;
      Normal = take(math::normalized(Direction));
      Up = {0, 1, 0};
      Right = take(math::normalized(math::cross(Up, Normal)));
    }
    math::Matrix4 Facing;
    const math::Vector3 Basis[]{Right, Up, Normal};
    for (unsigned I = 0; I < 3; ++I) {
      Facing.Elements[I * 4] = Basis[I].X;
      Facing.Elements[I * 4 + 1] = Basis[I].Y;
      Facing.Elements[I * 4 + 2] = Basis[I].Z;
    }

    // Replace authored facing while retaining the rest of the placement.
    const auto Authored =
        take(math::Transform{{}, Draw.FacingRotation, {1, 1, 1}}.matrix());
    auto Local = Draw.Placement;
    Local.Elements[12] = Local.Elements[13] = Local.Elements[14] = 0;
    Placement = Facing * take(math::inverse(Authored)) * Local;
    for (unsigned I = 12; I < 15; ++I)
      Placement.Elements[I] = Draw.Placement.Elements[I];
  }
  return Placement *
         take(math::Transform{{-Options.Pivot[0] * Options.Size[0],
                               -Options.Pivot[1] * Options.Size[1], 0},
                              {},
                              {Options.Size[0], Options.Size[1], 1}}
                  .matrix());
}

static math::Matrix4 spritePlacement(const SpriteDraw &Draw,
                                     const Frame &Frame) {
  const math::Vector3 Position{Draw.Placement.Elements[12],
                               Draw.Placement.Elements[13],
                               Draw.Placement.Elements[14]};
  const auto Camera = take(math::inverse(Frame.View));
  const auto CamForward = take(math::normalized(column(Camera, 2)));
  const auto CamUp = take(math::normalized(column(Camera, 1)));
  return spritePlacementForTarget(Draw,
                                  Draw.Options.Orientation ==
                                          scene::SpriteOrientation::Full
                                      ? CamForward
                                      : Frame.CameraPosition - Position,
                                  CamForward, CamUp);
}

static math::Matrix4 spriteShadowPlacement(const SpriteDraw &Draw,
                                           const Frame &Frame) {
  const auto LightDir = take(math::normalized(Frame.Cel.DirectionToLight));
  return spritePlacementForTarget(Draw, LightDir, {0, 0, 1}, {0, 1, 0});
}

static WorldItem sprite(const SpriteDraw &Draw, const Frame &Frame,
                        Resources &Resources, uint32_t Group) {
  require(scene::validate(Draw.Options));
  const auto Facing = take(math::normalized(Draw.FacingRotation));
  const auto Data = take(Resources.Assets.sprite(Draw.Sprite));
  if (Draw.Frame >= Data->Frames.size() ||
      Data->Frames[Draw.Frame].Views.empty())
    throw Failure{makeError("tengine: sprite draw references a missing frame")};
  const auto &Views = Data->Frames[Draw.Frame].Views;
  const math::Vector3 Position{Draw.Placement.Elements[12],
                               Draw.Placement.Elements[13],
                               Draw.Placement.Elements[14]};
  const auto Direction =
      take(math::rotate({-Facing.X, -Facing.Y, -Facing.Z, Facing.W},
                        Frame.CameraPosition - Position));

  // Choose the nearest directional view in the authored facing space.
  double Angle = std::atan2(double(Direction.X), double(Direction.Z));
  if (Angle < 0)
    Angle += 2 * std::numbers::pi;
  const auto Index = static_cast<size_t>(std::floor(
                         Angle * Views.size() / (2 * std::numbers::pi) + .5)) %
                     Views.size();
  const auto &View = Views[Index];
  const auto Texture = take(Resources.Assets.texture(View.Texture));
  const auto Image = take(Resources.Assets.image(Texture->Image));
  const auto &Region = View.Region;
  if (!Region.Width || !Region.Height || Region.X > Image->Width ||
      Region.Y > Image->Height || Region.Width > Image->Width - Region.X ||
      Region.Height > Image->Height - Region.Y)
    throw Failure{makeError("tengine: sprite draw region exceeds its image")};
  Record Record;
  Record.Model = spritePlacement(Draw, Frame);
  Record.ShadowModel = spriteShadowPlacement(Draw, Frame);
  Record.NormalMatrix = normalMatrix(Record.Model);
  Record.Tint = Draw.Options.Tint;
  const auto Width = static_cast<float>(Image->Width);
  const auto Height = static_cast<float>(Image->Height);
  Record.UVRect = {Region.X / Width, Region.Y / Height, Region.Width / Width,
                   Region.Height / Height};
  if (View.FlipHorizontal) {
    Record.UVRect[0] += Record.UVRect[2];
    Record.UVRect[2] = -Record.UVRect[2];
  }
  const auto Normal = take(math::normalized(
      take(math::rotate(Facing, Draw.Options.LightingNormal))));
  Record.LightingNormal = {Normal.X, Normal.Y, Normal.Z,
                           Draw.Options.AlphaCutoff};
  Record.Flags = {
      Group,
      Draw.Options.Shading == scene::SpriteShading::AuthoredColor ? 1u : 0u,
      Draw.Options.Outlined ? 1u : 0u, 1};
  return {Resources.SpriteQuad.get(), &Resources.texture(View.Texture), Record};
}

std::vector<WorldItem> world(const Frame &Frame, Resources &Resources) {
  std::vector<WorldItem> Result;
  uint64_t NextGroup = 1;
  auto Add = [&](assets::MeshHandle Mesh, const math::Matrix4 &Placement,
                 const assets::Material &Material, uint32_t Group) {
    if (!finite(Material.Tint))
      throw Failure{makeError("tengine: non-finite world material tint")};
    Record Record;
    Record.Model = Placement;
    Record.ShadowModel = Placement;
    Record.NormalMatrix = normalMatrix(Placement);
    Record.Tint = Material.Tint;
    Record.Flags = {Group, Material.Unlit ? 1u : 0u,
                    Material.Outlined ? 1u : 0u, 0};
    Result.push_back(
        {&Resources.mesh(Mesh), &Resources.texture(Material.Texture), Record});
  };
  for (const auto &Command : Frame.World.commands()) {
    if (NextGroup > std::numeric_limits<uint32_t>::max())
      throw Failure{makeError("tengine: frame exceeds outline group capacity")};
    const auto Group = static_cast<uint32_t>(NextGroup++);
    std::visit(
        [&](const auto &Draw) {
          using T = std::decay_t<decltype(Draw)>;
          if constexpr (std::is_same_v<T, MeshDraw>) {
            Add(Draw.Mesh, Draw.Placement, Draw.Material, Group);
          } else if constexpr (std::is_same_v<T, ModelDraw>) {
            if (!finite(Draw.Tint))
              throw Failure{makeError("tengine: non-finite model tint")};
            normalMatrix(Draw.Placement);
            const auto Model = take(Resources.Assets.model(Draw.Model));
            for (const auto &Part : Model->Parts) {
              auto Material = Part.Surface;
              for (unsigned I = 0; I < 4; ++I)
                Material.Tint[I] *= Draw.Tint[I];
              Material.Outlined = Material.Outlined && Draw.Outlined;
              if (Draw.TextureOverride)
                Material.Texture = *Draw.TextureOverride;
              if (Draw.Unlit)
                Material.Unlit = *Draw.Unlit;
              Add(Part.Mesh, Draw.Placement * Part.Placement, Material, Group);
            }
          } else {
            Result.push_back(sprite(Draw, Frame, Resources, Group));
          }
        },
        Command);
  }
  if (Result.size() > std::numeric_limits<uint32_t>::max())
    throw Failure{
        makeError("tengine: world draw count exceeds GPU indexing capacity")};
  return Result;
}

static math::Matrix4 lightViewProjection(const Frame &Frame,
                                         math::Vector3 LightDirection) {
  const float Half = Frame.Cel.ShadowDistance;
  const math::Vector3 Hint = std::abs(LightDirection.Y) > .99f
                                 ? math::Vector3{0, 0, 1}
                                 : math::Vector3{0, 1, 0};
  const auto Forward = LightDirection * -1.0f;
  const auto Right = take(math::normalized(math::cross(Forward, Hint)));
  const auto Up = math::cross(Right, Forward);
  const float Texel = (2.0f * Half) / static_cast<float>(ShadowMapResolution);
  const float SnapX =
      std::floor(math::dot(Frame.CameraPosition, Right) / Texel) * Texel;
  const float SnapY =
      std::floor(math::dot(Frame.CameraPosition, Up) / Texel) * Texel;
  const float SnapZ = math::dot(Frame.CameraPosition, Forward);
  const math::Vector3 Center = Right * SnapX + Up * SnapY + Forward * SnapZ;
  const math::Vector3 Eye = Center + LightDirection * Half;
  math::Matrix4 View;
  View.Elements = {Right.X,
                   Up.X,
                   -Forward.X,
                   0,
                   Right.Y,
                   Up.Y,
                   -Forward.Y,
                   0,
                   Right.Z,
                   Up.Z,
                   -Forward.Z,
                   0,
                   -math::dot(Right, Eye),
                   -math::dot(Up, Eye),
                   math::dot(Forward, Eye),
                   1};
  const float Near = 0.0f;
  const float Far = 2.0f * Half;
  math::Matrix4 Projection;
  Projection.Elements = {1.0f / Half,
                         0,
                         0,
                         0,
                         0,
                         -1.0f / Half,
                         0,
                         0,
                         0,
                         0,
                         1.0f / (Near - Far),
                         0,
                         0,
                         0,
                         Near / (Near - Far),
                         1};
  return Projection * View;
}

std::vector<PointLightRecord> pointLights(const Frame &Frame) {
  std::vector<PointLightRecord> Result;
  Result.reserve(Frame.PointLights.size());
  for (const auto &Light : Frame.PointLights) {
    require(validate(Light));
    Result.push_back(
        {{Light.Position.X, Light.Position.Y, Light.Position.Z, Light.Radius},
         {Light.Color[0], Light.Color[1], Light.Color[2], Light.Intensity}});
  }
  return Result;
}

std::vector<SpotLightRecord> spotLights(const Frame &Frame) {
  std::vector<SpotLightRecord> Result;
  Result.reserve(Frame.SpotLights.size());
  constexpr float DegToRad = std::numbers::pi_v<float> / 180;
  for (const auto &Light : Frame.SpotLights) {
    require(validate(Light));
    const auto Dir = take(math::normalized(Light.Direction));
    const float InnerCos = std::cos(Light.InnerAngleDegrees * DegToRad);
    const float OuterCos = std::cos(Light.OuterAngleDegrees * DegToRad);
    Result.push_back(
        {{Light.Position.X, Light.Position.Y, Light.Position.Z, Light.Range},
         {Dir.X, Dir.Y, Dir.Z, InnerCos},
         {Light.Color[0], Light.Color[1], Light.Color[2], Light.Intensity},
         {OuterCos, 0, 0, 0}});
  }
  return Result;
}

Globals globals(const Frame &Frame, VkExtent2D Extent) {
  require(validate(Frame.Cel));
  require(validate(Frame.Sky));
  if (!math::isFinite(Frame.ViewProjection) || !math::isFinite(Frame.View) ||
      !math::isFinite(Frame.CameraPosition))
    throw Failure{makeError("tengine: frame has non-finite camera data")};
  normalMatrix(Frame.View);
  Globals Value;
  Value.ViewProjection = Frame.ViewProjection;
  Value.InverseViewProjection = take(math::inverse(Frame.ViewProjection));
  const auto Direction = take(math::normalized(Frame.Cel.DirectionToLight));
  Value.LightViewProjection = lightViewProjection(Frame, Direction);
  Value.Camera = {Frame.CameraPosition.X, Frame.CameraPosition.Y,
                  Frame.CameraPosition.Z, 1};
  Value.LightDirection = {Direction.X, Direction.Y, Direction.Z, 0};
  for (unsigned I = 0; I < 3; ++I) {
    Value.LightColor[I] = Frame.Cel.LightColor[I];
    Value.AmbientColor[I] = Frame.Cel.AmbientColor[I];
    Value.SkyTop[I] = Frame.Sky.TopColor[I];
    Value.SkyHorizon[I] = Frame.Sky.HorizonColor[I];
    Value.SkyBottom[I] = Frame.Sky.BottomColor[I];
    Value.FogColor[I] = Frame.Cel.Fog.Color[I];
    for (unsigned J = 0; J < 3; ++J)
      Value.Bands[I][J] = Frame.Cel.Bands[I][J];
  }
  Value.FogColor[3] = Frame.Cel.Fog.HeightDensity;
  Value.FogDistance = {Frame.Cel.Fog.StartDistance, Frame.Cel.Fog.EndDistance,
                       Frame.Cel.Fog.HeightBottom, Frame.Cel.Fog.HeightTop};
  Value.Parameters = {Frame.Cel.Thresholds[0], Frame.Cel.Thresholds[1],
                      std::cos(Frame.Cel.Outline.SharpAngleDegrees *
                               std::numbers::pi_v<float> / 180),
                      Frame.Cel.Outline.DepthSensitivity};
  Value.OutlineColor = Frame.Cel.Outline.Color;
  Value.Shadow = {Frame.Cel.ShadowVisibility, 0,
                  static_cast<float>(ShadowMapResolution),
                  static_cast<float>(Frame.PointLights.size())};
  Value.Info = {Extent.width, Extent.height, Frame.Cel.Outline.WidthPixels,
                static_cast<uint32_t>(Frame.SpotLights.size())};
  Value.SkyInfo = {static_cast<uint32_t>(Frame.Sky.Mode),
                   static_cast<uint32_t>(Frame.Sky.Projection), 0, 0};
  return Value;
}

void recordShadow(Backend &GPU, Pipelines &Programs, Slot &Slot,
                  std::span<const WorldItem> Items) {
  VkClearValue Clear{};
  Clear.depthStencil = {1, 0};
  VkRenderPassBeginInfo Begin{VK_STRUCTURE_TYPE_RENDER_PASS_BEGIN_INFO};
  Begin.renderPass = GPU.ShadowPass;
  Begin.framebuffer = Slot.ShadowFramebuffer;
  Begin.renderArea.extent = {ShadowMapResolution, ShadowMapResolution};
  Begin.clearValueCount = 1;
  Begin.pClearValues = &Clear;
  vkCmdBeginRenderPass(Slot.Command, &Begin, VK_SUBPASS_CONTENTS_INLINE);
  const VkViewport Viewport{0,
                            0,
                            static_cast<float>(ShadowMapResolution),
                            static_cast<float>(ShadowMapResolution),
                            0,
                            1};
  const VkRect2D Scissor{{0, 0}, {ShadowMapResolution, ShadowMapResolution}};
  vkCmdSetViewport(Slot.Command, 0, 1, &Viewport);
  vkCmdSetScissor(Slot.Command, 0, 1, &Scissor);
  vkCmdBindPipeline(Slot.Command, VK_PIPELINE_BIND_POINT_GRAPHICS,
                    Programs.Shadow);
  vkCmdBindDescriptorSets(Slot.Command, VK_PIPELINE_BIND_POINT_GRAPHICS,
                          Programs.ShadowLayout, 0, 1, &Slot.SceneSet, 0,
                          nullptr);
  for (uint32_t I = 0; I < Items.size(); ++I) {
    const auto &Item = Items[I];
    const VkDeviceSize Offset = 0;
    vkCmdBindVertexBuffers(Slot.Command, 0, 1, &Item.Geometry->Vertices->Handle,
                           &Offset);
    vkCmdBindDescriptorSets(Slot.Command, VK_PIPELINE_BIND_POINT_GRAPHICS,
                            Programs.ShadowLayout, 1, 1, &Item.Surface->Set, 0,
                            nullptr);
    vkCmdPushConstants(Slot.Command, Programs.ShadowLayout,
                       VK_SHADER_STAGE_VERTEX_BIT, 0, 4, &I);
    if (Item.Geometry->IndexCount) {
      vkCmdBindIndexBuffer(Slot.Command, Item.Geometry->Indices->Handle, 0,
                           VK_INDEX_TYPE_UINT32);
      vkCmdDrawIndexed(Slot.Command, Item.Geometry->IndexCount, 1, 0, 0, 0);
    } else {
      vkCmdDraw(Slot.Command, Item.Geometry->VertexCount, 1, 0, 0);
    }
  }
  vkCmdEndRenderPass(Slot.Command);
}

void recordWorld(Backend &GPU, Pipelines &Programs, Slot &Slot,
                 std::span<const WorldItem> Items) {
  std::array<VkClearValue, 4> Clears{};
  Clears[3].depthStencil = {1, 0};
  VkRenderPassBeginInfo Begin{VK_STRUCTURE_TYPE_RENDER_PASS_BEGIN_INFO};
  Begin.renderPass = GPU.CelPass;
  Begin.framebuffer = Slot.CelFramebuffer;
  Begin.renderArea.extent = GPU.Extent;
  Begin.clearValueCount = 4;
  Begin.pClearValues = Clears.data();
  vkCmdBeginRenderPass(Slot.Command, &Begin, VK_SUBPASS_CONTENTS_INLINE);
  VkViewport Viewport{0,
                      0,
                      static_cast<float>(GPU.Extent.width),
                      static_cast<float>(GPU.Extent.height),
                      0,
                      1};
  const VkRect2D Scissor{{0, 0}, GPU.Extent};
  vkCmdSetViewport(Slot.Command, 0, 1, &Viewport);
  vkCmdSetScissor(Slot.Command, 0, 1, &Scissor);
  vkCmdBindPipeline(Slot.Command, VK_PIPELINE_BIND_POINT_GRAPHICS,
                    Programs.Surface);
  vkCmdBindDescriptorSets(Slot.Command, VK_PIPELINE_BIND_POINT_GRAPHICS,
                          Programs.SurfaceLayout, 0, 1, &Slot.SceneSet, 0,
                          nullptr);
  for (uint32_t I = 0; I < Items.size(); ++I) {
    const auto &Item = Items[I];
    const VkDeviceSize Offset = 0;
    vkCmdBindVertexBuffers(Slot.Command, 0, 1, &Item.Geometry->Vertices->Handle,
                           &Offset);
    vkCmdBindDescriptorSets(Slot.Command, VK_PIPELINE_BIND_POINT_GRAPHICS,
                            Programs.SurfaceLayout, 1, 1, &Item.Surface->Set, 0,
                            nullptr);
    vkCmdPushConstants(Slot.Command, Programs.SurfaceLayout,
                       VK_SHADER_STAGE_VERTEX_BIT, 0, 4, &I);
    if (Item.Geometry->IndexCount) {
      vkCmdBindIndexBuffer(Slot.Command, Item.Geometry->Indices->Handle, 0,
                           VK_INDEX_TYPE_UINT32);
      vkCmdDrawIndexed(Slot.Command, Item.Geometry->IndexCount, 1, 0, 0, 0);
    } else {
      vkCmdDraw(Slot.Command, Item.Geometry->VertexCount, 1, 0, 0);
    }
  }
  vkCmdEndRenderPass(Slot.Command);
}
} // namespace tengine::renderer::detail

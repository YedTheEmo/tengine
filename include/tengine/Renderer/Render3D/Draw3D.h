//==----------------------- Draw3D.h - World drawing -----------------------==//
//
// Collect mesh, model, and sprite drawing commands.
//
//==------------------------------------------------------------------------==//

#ifndef TENGINE_RENDERER_RENDER3D_DRAW3D_H
#define TENGINE_RENDERER_RENDER3D_DRAW3D_H

#include "tengine/Assets/Model/Model.h"
#include "tengine/Renderer/Render3D/CelStyle.h"
#include "tengine/Scene/Sprite.h"

#include <optional>
#include <span>
#include <variant>
#include <vector>

namespace tengine::renderer {
struct MeshDraw {
  assets::MeshHandle Mesh;
  math::Matrix4 Placement;
  assets::Material Material;
};

struct ModelDraw {
  assets::ModelHandle Model;
  math::Matrix4 Placement;
  std::array<float, 4> Tint = {1, 1, 1, 1};
  std::optional<assets::TextureHandle> TextureOverride;
  std::optional<bool> Unlit;
  bool Outlined = true;
};

struct SpriteDraw {
  assets::SpriteHandle Sprite;
  math::Matrix4 Placement;
  math::Quaternion FacingRotation;
  uint32_t Frame = 0;
  scene::SpriteOptions Options;
};

using WorldDraw = std::variant<MeshDraw, ModelDraw, SpriteDraw>;

class Draw3D {
public:
  void mesh(const MeshDraw &Draw);
  void model(const ModelDraw &Draw);
  void sprite(const SpriteDraw &Draw);
  std::span<const WorldDraw> commands() const;
  void clear();

private:
  std::vector<WorldDraw> Commands;
};
} // namespace tengine::renderer

#endif // TENGINE_RENDERER_RENDER3D_DRAW3D_H

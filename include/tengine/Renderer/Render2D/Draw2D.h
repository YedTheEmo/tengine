//==---------------------- Draw2D.h - Screen drawing -----------------------==//
//
// Collect screen quads with textures, colors, and clipping.
//
//==------------------------------------------------------------------------==//

#ifndef TENGINE_RENDERER_RENDER2D_DRAW2D_H
#define TENGINE_RENDERER_RENDER2D_DRAW2D_H

#include "tengine/Assets/Asset.h"
#include "tengine/Math/Math.h"
#include "tengine/Renderer/ShaderInterface.h"

#include <array>
#include <optional>
#include <span>
#include <vector>

namespace tengine::renderer {
namespace detail {
class DrawAccess;
} // namespace detail

using Color = std::array<float, 4>;

struct Rect {
  float X = 0;
  float Y = 0;
  float Width = 0;
  float Height = 0;
  bool operator==(const Rect &) const = default;
};

struct Quad {
  Rect Bounds;
  Rect UV = {0, 0, 1, 1};
  Color Tint = {1, 1, 1, 1};
  assets::TextureHandle Texture;
  std::optional<Rect> Clip;
  std::optional<ShaderProgram> ProgramOverride;
};

class Draw2D {
public:
  void setCanvas(float Width, float Height);
  std::array<float, 2> canvas() const;
  void quad(const Quad &Quad);
  void append(const Draw2D &Other);
  std::span<const Quad> commands() const;
  void clear();

private:
  friend class detail::DrawAccess;
  std::array<float, 2> Canvas{};
  std::vector<Quad> Commands;
  std::vector<std::array<float, 2>> CommandCanvases;
};
} // namespace tengine::renderer

#endif // TENGINE_RENDERER_RENDER2D_DRAW2D_H

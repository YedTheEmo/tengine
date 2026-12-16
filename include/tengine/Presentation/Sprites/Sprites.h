//==------------------- Sprites.h - 2D sprite playback ---------------------==//
//
// Draw sprite frames and clips onto Draw2D.
//
//==------------------------------------------------------------------------==//

#ifndef TENGINE_PRESENTATION_SPRITES_SPRITES_H
#define TENGINE_PRESENTATION_SPRITES_SPRITES_H

#include "tengine/Assets/AssetManager.h"
#include "tengine/Renderer/Render2D/Draw2D.h"
#include "tengine/Scene/Sprite.h"
#include "tengine/Support/Error.h"

#include <cstddef>
#include <optional>

namespace tengine::presentation::sprites {
struct Sprite2DOptions {
  renderer::Rect Bounds;
  renderer::Color Tint = {1, 1, 1, 1};
  std::optional<renderer::Rect> Clip;
  std::optional<renderer::ShaderProgram> ProgramOverride;
  size_t ViewIndex = 0;
};

Error drawSprite(renderer::Draw2D &Screen, const assets::AssetManager &Assets,
                 const assets::SpriteData &Data,
                 const scene::SpritePlayback &Playback,
                 const Sprite2DOptions &Options);
} // namespace tengine::presentation::sprites

#endif // TENGINE_PRESENTATION_SPRITES_SPRITES_H

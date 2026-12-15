//==------------------------ Sprite.h - Sprite data ------------------------==//
//
// Sprite frames, directional views, and animation clips.
//
//==------------------------------------------------------------------------==//

#ifndef TENGINE_ASSETS_SPRITE_SPRITE_H
#define TENGINE_ASSETS_SPRITE_SPRITE_H

#include "tengine/Assets/Asset.h"
#include "tengine/Support/Error.h"

#include <cstdint>
#include <string>
#include <vector>

namespace tengine::assets {
struct SpriteRegion {
  uint32_t X = 0;
  uint32_t Y = 0;
  uint32_t Width = 0;
  uint32_t Height = 0;
};

struct SpriteView {
  TextureHandle Texture;
  SpriteRegion Region;
  bool FlipHorizontal = false;
};

struct SpriteFrame {
  float DurationSeconds = .1f;
  std::vector<SpriteView> Views;
};

struct SpriteClip {
  std::string Name;
  std::vector<uint32_t> Frames;
};

struct SpriteData {
  std::vector<SpriteFrame> Frames;
  std::vector<SpriteClip> Clips;
};

Error validate(const SpriteData &Sprite, const AssetManager &Assets,
               ScopeID OwnerScope);
} // namespace tengine::assets

#endif // TENGINE_ASSETS_SPRITE_SPRITE_H

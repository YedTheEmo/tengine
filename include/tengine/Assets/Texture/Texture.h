//==----------------------- Texture.h - Texture data -----------------------==//
//
// Pair an image with its sampling settings.
//
//==------------------------------------------------------------------------==//

#ifndef TENGINE_ASSETS_TEXTURE_TEXTURE_H
#define TENGINE_ASSETS_TEXTURE_TEXTURE_H

#include "tengine/Assets/Asset.h"

namespace tengine::assets {
enum class TextureFilter { Nearest, Linear };
enum class TextureWrap { Repeat, ClampToEdge, MirroredRepeat };

struct TextureOptions {
  TextureFilter Minification = TextureFilter::Linear;
  TextureFilter Magnification = TextureFilter::Linear;
  TextureWrap U = TextureWrap::Repeat;
  TextureWrap V = TextureWrap::Repeat;
  bool Mipmaps = true;
};

struct TextureData {
  ImageHandle Image;
  TextureOptions Sampling;
};
} // namespace tengine::assets

#endif // TENGINE_ASSETS_TEXTURE_TEXTURE_H

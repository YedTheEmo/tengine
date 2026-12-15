//==-------------------------- Font.h - Font data --------------------------==//
//
// Font loading, glyph metrics, and texture atlases.
//
//==------------------------------------------------------------------------==//

#ifndef TENGINE_ASSETS_FONT_FONT_H
#define TENGINE_ASSETS_FONT_FONT_H

#include "tengine/Assets/Asset.h"
#include "tengine/Support/Error.h"

#include <cstdint>
#include <span>
#include <unordered_map>

namespace tengine::assets {
enum class BuiltinFontFace { LexendRegular, LexendSemibold };

struct FontPair {
  FontHandle Body;
  FontHandle Heading;
};

struct FontOptions {
  float RasterSize = 64;
  bool Smooth = true;
};

struct Glyph {
  float Advance = 0;
  float X0 = 0;
  float Y0 = 0;
  float X1 = 0;
  float Y1 = 0;
  float U0 = 0;
  float V0 = 0;
  float U1 = 0;
  float V1 = 0;
};

struct FontData {
  TextureHandle Atlas;
  FontOptions Options;
  float Ascent = 0;
  float LineHeight = 0;
  std::unordered_map<uint32_t, Glyph> Glyphs;
  std::unordered_map<uint64_t, float> Kerning;
};

Error validate(const FontOptions &Options);
} // namespace tengine::assets

#endif // TENGINE_ASSETS_FONT_FONT_H

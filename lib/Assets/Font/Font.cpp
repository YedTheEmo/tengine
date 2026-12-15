#include "AssetInternals.h"

#define STB_TRUETYPE_IMPLEMENTATION
#include <stb_truetype.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <map>
#include <utility>
#include <vector>

namespace tengine::assets {
Error validate(const FontOptions &Options) {
  if (!std::isfinite(Options.RasterSize) || Options.RasterSize < 4 ||
      Options.RasterSize > 128)
    return makeError("tengine: font raster size must be in [4, 128]");
  return Error::success();
}

namespace detail {

static uint32_t big(std::span<const uint8_t> Bytes, size_t Offset,
                    unsigned Count) {
  uint32_t Value = 0;
  for (unsigned I = 0; I < Count; ++I)
    Value = (Value << 8) | Bytes[Offset + I];
  return Value;
}

static std::vector<int> glyphCoverage() {
  std::vector<int> Result;
  for (int Code = 0x20; Code <= 0x7e; ++Code)
    Result.push_back(Code);
  for (int Code = 0xa0; Code <= 0xff; ++Code)
    Result.push_back(Code);
  for (int Code = 0x2010; Code <= 0x2014; ++Code)
    Result.push_back(Code);
  for (int Code = 0x2018; Code <= 0x201a; ++Code)
    Result.push_back(Code);
  for (int Code = 0x201c; Code <= 0x201e; ++Code)
    Result.push_back(Code);
  for (int Code : {0x2022, 0x2026, 0x2032, 0x2033, 0x20ac})
    Result.push_back(Code);
  return Result;
}

Error validateFontData(const FontData &Font) {
  if (auto Failure = validate(Font.Options))
    return Failure;
  if (!std::isfinite(Font.Ascent) || !std::isfinite(Font.LineHeight) ||
      Font.LineHeight <= 0 || !Font.Glyphs.contains('?') ||
      !Font.Glyphs.contains(' '))
    return makeError("tengine: invalid font metrics or required glyphs");
  for (const auto &[Code, Glyph] : Font.Glyphs) {
    const std::array<float, 9> Values{Glyph.Advance, Glyph.X0, Glyph.Y0,
                                      Glyph.X1,      Glyph.Y1, Glyph.U0,
                                      Glyph.V0,      Glyph.U1, Glyph.V1};
    if (Code > 0x10ffff || (Code >= 0xd800 && Code <= 0xdfff) ||
        !std::all_of(Values.begin(), Values.end(),
                     [](float Value) { return std::isfinite(Value); }) ||
        Glyph.X1 < Glyph.X0 || Glyph.Y1 < Glyph.Y0 || Glyph.U0 < 0 ||
        Glyph.V0 < 0 || Glyph.U1 > 1 || Glyph.V1 > 1 || Glyph.U1 < Glyph.U0 ||
        Glyph.V1 < Glyph.V0)
      return makeError("tengine: invalid glyph metrics or atlas coordinates");
  }
  for (const auto &[Pair, Amount] : Font.Kerning)
    if (!std::isfinite(Amount) ||
        !Font.Glyphs.contains(static_cast<uint32_t>(Pair >> 32)) ||
        !Font.Glyphs.contains(static_cast<uint32_t>(Pair)))
      return makeError("tengine: invalid font kerning data");
  return Error::success();
}

Expected<FontHandle> rasterizeFont(AssetScope &Scope,
                                   std::span<const uint8_t> Bytes,
                                   const FontOptions &Options) {
  if (auto Failure = validate(Options))
    return Failure;
  if (Bytes.size() < 12 || Bytes.size() > 16 * 1024 * 1024)
    return makeError("tengine: invalid font file size");
  const auto Signature = big(Bytes, 0, 4);
  if (Signature != 0x00010000 && Signature != 0x4f54544f &&
      Signature != 0x74727565)
    return makeError("tengine: expected an outline TrueType/OpenType font");

  // Check table bounds before passing the font bytes to stb.
  const auto Tables = big(Bytes, 4, 2);
  if (!Tables || 12 + size_t(Tables) * 16 > Bytes.size())
    return makeError("tengine: invalid font table directory");
  for (size_t I = 12; I < 12 + size_t(Tables) * 16; I += 16) {
    const auto Offset = big(Bytes, I + 8, 4);
    const auto Length = big(Bytes, I + 12, 4);
    if (Offset > Bytes.size() || Length > Bytes.size() - Offset)
      return makeError("tengine: font table exceeds file bounds");
  }
  stbtt_fontinfo Info{};
  if (!stbtt_InitFont(&Info, Bytes.data(), 0))
    return makeError("tengine: unsupported font data");
  if (!stbtt_FindGlyphIndex(&Info, '?') || !stbtt_FindGlyphIndex(&Info, ' '))
    return makeError("tengine: font requires space and question-mark glyphs");

  // Use the question mark for requested characters missing from this font.
  const auto Requested = glyphCoverage();
  std::vector<int> Supported;
  std::map<int, int> Actual;
  for (const auto Code : Requested) {
    const bool Available = stbtt_FindGlyphIndex(&Info, Code) != 0;
    Actual.emplace(Code, Available ? Code : '?');
    if (Available)
      Supported.push_back(Code);
  }
  std::vector<stbtt_packedchar> Packed(Supported.size());
  std::vector<uint8_t> Alpha;
  int AtlasSize = 0;

  // Try larger atlases until all supported glyphs fit.
  for (const int Size : {1024, 2048, 4096}) {
    Alpha.assign(size_t(Size) * Size, 0);
    stbtt_pack_context Context{};
    if (!stbtt_PackBegin(&Context, Alpha.data(), Size, Size, 0, 1, nullptr))
      return makeError("tengine: cannot initialize font atlas packing");
    stbtt_pack_range Range{};
    Range.font_size = Options.RasterSize;
    Range.array_of_unicode_codepoints = Supported.data();
    Range.num_chars = static_cast<int>(Supported.size());
    Range.chardata_for_range = Packed.data();
    const bool Fits =
        stbtt_PackFontRanges(&Context, Bytes.data(), 0, &Range, 1) != 0;
    stbtt_PackEnd(&Context);
    if (Fits) {
      AtlasSize = Size;
      break;
    }
  }
  if (!AtlasSize)
    return makeError("tengine: font glyphs exceed the maximum atlas size");

  FontData Font;
  Font.Options = Options;
  int Ascent = 0;
  int Descent = 0;
  int Gap = 0;
  stbtt_GetFontVMetrics(&Info, &Ascent, &Descent, &Gap);
  const float Scale = stbtt_ScaleForPixelHeight(&Info, Options.RasterSize);
  Font.Ascent = static_cast<float>(double(Ascent) * Scale);
  Font.LineHeight =
      static_cast<float>((double(Ascent) - Descent + Gap) * Scale);
  const float Extent = static_cast<float>(AtlasSize);
  for (size_t I = 0; I < Supported.size(); ++I) {
    const auto &Glyph = Packed[I];
    Font.Glyphs.emplace(static_cast<uint32_t>(Supported[I]),
                        assets::Glyph{Glyph.xadvance, Glyph.xoff, Glyph.yoff,
                                      Glyph.xoff2, Glyph.yoff2,
                                      Glyph.x0 / Extent, Glyph.y0 / Extent,
                                      Glyph.x1 / Extent, Glyph.y1 / Extent});
  }
  for (const auto Code : Requested)
    if (!Font.Glyphs.contains(static_cast<uint32_t>(Code)))
      Font.Glyphs.emplace(static_cast<uint32_t>(Code), Font.Glyphs.at('?'));

  for (const auto LeftCodePoint : Requested)
    for (const auto RightCodePoint : Requested) {
      const float Amount =
          stbtt_GetCodepointKernAdvance(&Info, Actual.at(LeftCodePoint),
                                        Actual.at(RightCodePoint)) *
          Scale;
      if (Amount != 0)
        Font.Kerning.emplace(
            (uint64_t(LeftCodePoint) << 32) | uint32_t(RightCodePoint), Amount);
    }
  if (auto Failure = validateFontData(Font))
    return Failure;

  ImageData Image;
  Image.Width = Image.Height = static_cast<uint32_t>(AtlasSize);
  Image.RGBA.assign(Alpha.size() * 4, 255);
  for (size_t I = 0; I < Alpha.size(); ++I)
    Image.RGBA[I * 4 + 3] = Alpha[I];
  auto AtlasImage = Scope.createImage(std::move(Image));
  if (!AtlasImage)
    return AtlasImage.takeError();
  TextureOptions Sampling;
  Sampling.Minification = Sampling.Magnification =
      Options.Smooth ? TextureFilter::Linear : TextureFilter::Nearest;
  Sampling.U = Sampling.V = TextureWrap::ClampToEdge;
  auto Atlas = Scope.createTexture({*AtlasImage, Sampling});
  if (!Atlas)
    return Atlas.takeError();
  Font.Atlas = *Atlas;
  return AssetAccess::createFont(Scope, std::move(Font));
}
} // namespace detail
} // namespace tengine::assets

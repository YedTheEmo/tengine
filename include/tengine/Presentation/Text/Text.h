//==---------------------- Text.h - Text presentation ----------------------==//
//
// Lay out text and draw its glyphs.
//
//==------------------------------------------------------------------------==//

#ifndef TENGINE_PRESENTATION_TEXT_TEXT_H
#define TENGINE_PRESENTATION_TEXT_TEXT_H

#include "tengine/Assets/Font/Font.h"
#include "tengine/Renderer/Render2D/Draw2D.h"

#include <cstddef>
#include <limits>
#include <string_view>
#include <vector>

namespace tengine::presentation::text {
enum class Alignment { Left, Center, Right };

struct Options {
  float Size = 24;
  float WrapWidth = std::numeric_limits<float>::infinity();
  Alignment Align = Alignment::Left;
};

struct LineRange {
  size_t Begin = 0;
  size_t End = 0;
  size_t Next = 0;
};

struct PlacedGlyph {
  assets::Glyph Glyph;
  float X = 0;
  float Y = 0;
  uint32_t Line = 0;
};

struct Layout {
  std::vector<PlacedGlyph> Glyphs;
  std::vector<LineRange> Lines;
  std::vector<float> LineWidths;
  std::vector<float> LineOffsets;
  Alignment Align = Alignment::Left;
  float Width = 0;
  float Height = 0;
};

Expected<Layout> layout(const assets::FontData &Font, std::string_view Text,
                        const Options &Options = {});
Error draw(renderer::Draw2D &Screen, const assets::FontData &Font,
           const Layout &Layout, const renderer::Rect &Bounds,
           renderer::Color Color = {.88f, .85f, .79f, 1},
           std::optional<renderer::Rect> Clip = {});
} // namespace tengine::presentation::text

#endif // TENGINE_PRESENTATION_TEXT_TEXT_H

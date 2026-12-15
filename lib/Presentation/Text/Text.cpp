#include "tengine/Presentation/Text/Text.h"

#include "../PresentationInternal.h"

namespace tengine::presentation::text {
namespace ui = presentation::detail;

static assets::Glyph glyph(const assets::FontData &Font, uint32_t Code,
                           float Scale) {
  const auto Found = Font.Glyphs.find(Code);
  auto Value = Found == Font.Glyphs.end() ? Font.Glyphs.at('?') : Found->second;
  const float Values[]{Value.Advance, Value.X0, Value.Y0, Value.X1, Value.Y1,
                       Value.U0,      Value.V0, Value.U1, Value.V1};
  if (!ui::finite(Values) || Value.X1 < Value.X0 || Value.Y1 < Value.Y0 ||
      Value.U0 < 0 || Value.V0 < 0 || Value.U1 > 1 || Value.V1 > 1 ||
      Value.U1 < Value.U0 || Value.V1 < Value.V0)
    ui::fail("invalid text glyph");
  Value.Advance *= Scale;
  Value.X0 *= Scale;
  Value.X1 *= Scale;
  Value.Y0 *= Scale;
  Value.Y1 *= Scale;
  const float Scaled[]{Value.Advance, Value.X0, Value.X1, Value.Y0, Value.Y1};
  if (!ui::finite(Scaled))
    ui::fail("scaled glyph metric overflow");
  return Value;
}

static bool alignment(Alignment Value) {
  return Value == Alignment::Left || Value == Alignment::Center ||
         Value == Alignment::Right;
}

Expected<Layout> layout(const assets::FontData &Font, std::string_view Text,
                        const Options &Options) {
  return ui::guard([&]() -> Expected<Layout> {
    ui::font(Font);
    if (!std::isfinite(Options.Size) || Options.Size <= 0 ||
        std::isnan(Options.WrapWidth) || Options.WrapWidth <= 0 ||
        !alignment(Options.Align))
      return makeError("tengine: invalid text size, wrap width or alignment");
    Layout Result;
    Result.Align = Options.Align;
    if (Text.empty())
      return Result;
    const float Scale = Options.Size / Font.Options.RasterSize;
    const float LineHeight = Font.LineHeight * Scale;
    if (!std::isfinite(Scale) || !std::isfinite(LineHeight) || LineHeight <= 0)
      return makeError("tengine: text metric overflow");
    auto Codes = ui::decode(Text);

    // Normalize line endings and replace unsupported characters before layout.
    std::vector<ui::CodePoint> Normalized;
    for (size_t I = 0; I < Codes.size(); ++I) {
      auto Code = Codes[I];
      if (Code.Value == '\r') {
        Code.Value = '\n';
        if (I + 1 < Codes.size() && Codes[I + 1].Value == '\n')
          Code.End = Codes[++I].End;
      }
      if (Code.Value != '\n' && Code.Value != '\t' &&
          !Font.Glyphs.contains(Code.Value))
        Code.Value = '?';
      Normalized.push_back(Code);
    }
    Codes = std::move(Normalized);
    float X = 0;
    float Y = 0;
    float Left = 0;
    float Right = 0;
    size_t LineGlyph = 0;
    size_t SourceBegin = 0;
    uint32_t Previous = 0;
    auto Kern = [&](uint32_t A, uint32_t B) {
      const auto Found = Font.Kerning.find((uint64_t(A) << 32) | B);
      const auto Value =
          Found == Font.Kerning.end() ? 0.f : Found->second * Scale;
      if (!std::isfinite(Value))
        ui::fail("text kerning overflow");
      return Value;
    };
    auto Finish = [&](size_t End, size_t Next) {
      if (Result.Lines.size() >= std::numeric_limits<uint32_t>::max())
        ui::fail("text exceeds line indexing capacity");
      const float Width = std::max(X, Right) - Left;
      if (!std::isfinite(Width) || !std::isfinite(Y))
        ui::fail("text layout overflow");
      for (size_t I = LineGlyph; I < Result.Glyphs.size(); ++I)
        Result.Glyphs[I].X -= Left;
      Result.Lines.push_back({SourceBegin, End, Next});
      Result.LineWidths.push_back(Width);
      Result.LineOffsets.push_back(Y);
      Result.Width = std::max(Result.Width, Width);
      SourceBegin = Next;
      LineGlyph = Result.Glyphs.size();
      X = Left = Right = 0;
      Previous = 0;
    };
    auto NewLine = [&](size_t End, size_t Next) {
      Finish(End, Next);
      Y += LineHeight;
    };
    for (size_t I = 0; I < Codes.size(); ++I) {
      const auto &Code = Codes[I];
      if (Code.Value == '\n') {
        NewLine(Code.Begin, Code.End);
        continue;
      }
      const auto GlyphCode = Code.Value == '\t' ? uint32_t(' ') : Code.Value;
      const auto Glyph = glyph(Font, GlyphCode, Scale);

      // Try wrapping the whole word before falling back to individual glyphs.
      if (GlyphCode != ' ' &&
          (I == 0 || Codes[I - 1].Value == ' ' || Codes[I - 1].Value == '\t' ||
           Codes[I - 1].Value == '\n')) {
        float Cursor = X;
        float WordLeft = Left;
        float WordRight = Right;
        uint32_t Last = Previous;
        for (size_t J = I; J < Codes.size() && Codes[J].Value != ' ' &&
                           Codes[J].Value != '\t' && Codes[J].Value != '\n';
             ++J) {
          const auto Next = glyph(Font, Codes[J].Value, Scale);
          Cursor += Kern(Last, Codes[J].Value);
          WordLeft = std::min(WordLeft, Cursor + Next.X0);
          WordRight =
              std::max({WordRight, Cursor + Next.X1, Cursor + Next.Advance});
          Cursor += Next.Advance;
          Last = Codes[J].Value;
        }
        if (X > 0 && WordRight - WordLeft > Options.WrapWidth)
          NewLine(Code.Begin, Code.Begin);
      }
      const float Advance = Glyph.Advance * (Code.Value == '\t' ? 4.f : 1.f);
      float KerningOffset = Kern(Previous, GlyphCode);
      const auto NextLeft = std::min(Left, X + KerningOffset + Glyph.X0);
      const auto NextRight = std::max(
          {Right, X + KerningOffset + Glyph.X1, X + KerningOffset + Advance});
      if (X > 0 && NextRight - NextLeft > Options.WrapWidth) {
        NewLine(Code.Begin, GlyphCode == ' ' ? Code.End : Code.Begin);
        KerningOffset = 0;
        if (GlyphCode == ' ')
          continue;
      }
      X += KerningOffset;
      if (GlyphCode != ' ') {
        Result.Glyphs.push_back({Glyph, X, Y + Font.Ascent * Scale,
                                 static_cast<uint32_t>(Result.Lines.size())});
        Left = std::min(Left, X + Glyph.X0);
        Right = std::max(Right, X + Glyph.X1);
      }
      X += Advance;
      Right = std::max(Right, X);
      Previous = GlyphCode;
    }
    Finish(Text.size(), Text.size());

    float Top = 0;
    float Bottom = Y + LineHeight;
    for (const auto &PlacedGlyph : Result.Glyphs) {
      Top = std::min(Top, PlacedGlyph.Y + PlacedGlyph.Glyph.Y0);
      Bottom = std::max(Bottom, PlacedGlyph.Y + PlacedGlyph.Glyph.Y1);
    }
    for (auto &PlacedGlyph : Result.Glyphs)
      PlacedGlyph.Y -= Top;
    for (auto &Offset : Result.LineOffsets)
      Offset -= Top;
    Result.Height = Bottom - Top;
    if (!std::isfinite(Result.Height))
      ui::fail("text height overflow");
    for (const auto &PlacedGlyph : Result.Glyphs) {
      const float Position[]{PlacedGlyph.X, PlacedGlyph.Y};
      if (!ui::finite(Position))
        ui::fail("positioned glyph overflow");
    }
    return Result;
  });
}

Error draw(renderer::Draw2D &Screen, const assets::FontData &Font,
           const Layout &Layout, const renderer::Rect &Bounds,
           renderer::Color Color, std::optional<renderer::Rect> Clip) {
  return ui::guard([&]() -> Error {
    ui::font(Font);
    if (!ui::rectangle(Bounds) || !ui::color(Color) ||
        (Clip && !ui::rectangle(*Clip)) || !alignment(Layout.Align) ||
        Layout.Lines.size() != Layout.LineWidths.size() ||
        Layout.Lines.size() != Layout.LineOffsets.size() ||
        !std::isfinite(Layout.Width) || !std::isfinite(Layout.Height) ||
        Layout.Width < 0 || Layout.Height < 0)
      return makeError("tengine: invalid text drawing arguments");

    // Stage glyph drawing so a failure cannot append partial text.
    const auto Clipped = Clip ? ui::intersect(Bounds, *Clip) : Bounds;
    renderer::Draw2D Pending;
    Pending.setCanvas(Screen.canvas()[0], Screen.canvas()[1]);
    for (const auto &Placed : Layout.Glyphs) {
      if (!Font.Atlas || Placed.Line >= Layout.LineWidths.size())
        ui::fail("text drawing requires a valid atlas and line index");
      const auto Width = Layout.LineWidths[Placed.Line];
      const float Offset =
          Layout.Align == Alignment::Left
              ? 0
              : std::max(0.f, Bounds.Width - Width) *
                    (Layout.Align == Alignment::Center ? .5f : 1.f);
      const auto &Glyph = Placed.Glyph;
      const renderer::Rect Box{Bounds.X + Offset + Placed.X + Glyph.X0,
                               Bounds.Y + Placed.Y + Glyph.Y0,
                               Glyph.X1 - Glyph.X0, Glyph.Y1 - Glyph.Y0};
      const renderer::Rect UV{Glyph.U0, Glyph.V0, Glyph.U1 - Glyph.U0,
                              Glyph.V1 - Glyph.V0};
      if (!std::isfinite(Width) || Width < 0 || !ui::rectangle(Box) ||
          !ui::rectangle(UV))
        ui::fail("invalid positioned text glyph");
      const auto Visible = ui::intersect(Box, Clipped);
      if (Visible.Width > 0 && Visible.Height > 0)
        Pending.quad({Box, UV, Color, Font.Atlas, Clipped, {}});
    }
    Screen.append(Pending);
    return Error::success();
  });
}
} // namespace tengine::presentation::text

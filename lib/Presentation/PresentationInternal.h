#ifndef TENGINE_LIB_PRESENTATION_PRESENTATIONINTERNAL_H
#define TENGINE_LIB_PRESENTATION_PRESENTATIONINTERNAL_H

#include "tengine/Presentation/Widgets/Widgets.h"

#include <algorithm>
#include <cmath>
#include <exception>
#include <limits>
#include <span>

namespace tengine::presentation::detail {
struct Failure {
  Error Value;
};

[[noreturn]] inline void fail(std::string Message) {
  throw Failure{makeError("tengine: " + std::move(Message))};
}

inline void require(Error Value) {
  if (Value)
    throw Failure{std::move(Value)};
}

template <typename T> T take(Expected<T> Value) {
  if (!Value)
    throw Failure{Value.takeError()};
  return std::move(*Value);
}

template <typename F> auto guard(F &&Function) -> decltype(Function()) {
  try {
    return Function();
  } catch (const Failure &Failure) {
    return Failure.Value;
  } catch (const std::exception &Failure) {
    return makeError(std::string("tengine: presentation: ") + Failure.what());
  }
}

inline bool finite(std::span<const float> Values) {
  return std::all_of(Values.begin(), Values.end(),
                     [](float Component) { return std::isfinite(Component); });
}

inline bool color(renderer::Color Value) {
  return finite(Value) &&
         std::all_of(Value.begin(), Value.end(), [](float Component) {
           return Component >= 0 && Component <= 1;
         });
}

inline bool rectangle(renderer::Rect Bounds) {
  const float Values[]{Bounds.X,
                       Bounds.Y,
                       Bounds.Width,
                       Bounds.Height,
                       Bounds.X + Bounds.Width,
                       Bounds.Y + Bounds.Height};
  return finite(Values) && Bounds.Width >= 0 && Bounds.Height >= 0;
}

inline renderer::Rect intersect(renderer::Rect FirstBounds,
                                renderer::Rect SecondBounds) {
  const auto X = std::max(FirstBounds.X, SecondBounds.X);
  const auto Y = std::max(FirstBounds.Y, SecondBounds.Y);
  return {X, Y,
          std::max(0.f, std::min(FirstBounds.X + FirstBounds.Width,
                                 SecondBounds.X + SecondBounds.Width) -
                            X),
          std::max(0.f, std::min(FirstBounds.Y + FirstBounds.Height,
                                 SecondBounds.Y + SecondBounds.Height) -
                            Y)};
}

inline bool inside(renderer::Rect Bounds, float X, float Y) {
  return Bounds.Width > 0 && Bounds.Height > 0 && X >= Bounds.X &&
         Y >= Bounds.Y && X < Bounds.X + Bounds.Width &&
         Y < Bounds.Y + Bounds.Height;
}

inline void quad(renderer::Draw2D &Draw, renderer::Rect Bounds,
                 renderer::Color Color,
                 std::optional<renderer::Rect> Clip = {}) {
  if (Bounds.Width > 0 && Bounds.Height > 0)
    Draw.quad({Bounds, {0, 0, 1, 1}, Color, {}, Clip, {}});
}

struct CodePoint {
  uint32_t Value;
  size_t Begin;
  size_t End;
  bool Valid;
};

inline std::vector<CodePoint> decode(std::string_view Text) {
  std::vector<CodePoint> Result;
  for (size_t I = 0; I < Text.size();) {
    const auto Begin = I;
    const auto First = static_cast<unsigned char>(Text[I++]);
    uint32_t Value = First;
    unsigned Count = 0;
    uint32_t Minimum = 0;
    bool Valid = First < 0x80 && First != 0;
    if (First >= 0xc2 && First <= 0xdf) {
      Value = First & 31;
      Count = 1;
      Minimum = 0x80;
    } else if (First >= 0xe0 && First <= 0xef) {
      Value = First & 15;
      Count = 2;
      Minimum = 0x800;
    } else if (First >= 0xf0 && First <= 0xf4) {
      Value = First & 7;
      Count = 3;
      Minimum = 0x10000;
    }
    if (Count && Count <= Text.size() - I) {
      Valid = true;
      for (unsigned J = 0; J < Count; ++J)
        if ((static_cast<unsigned char>(Text[I + J]) & 0xc0) != 0x80)
          Valid = false;
      if (Valid) {
        for (unsigned J = 0; J < Count; ++J)
          Value = (Value << 6) | (static_cast<unsigned char>(Text[I++]) & 63);
        Valid = Value >= Minimum && Value <= 0x10ffff &&
                !(Value >= 0xd800 && Value <= 0xdfff);
      }
    }
    Result.push_back({Valid ? Value : uint32_t('?'), Begin, I, Valid});
  }
  return Result;
}

inline void identifier(std::string_view ID) {
  if (ID.empty())
    fail("presentation IDs cannot be empty");
  for (const auto &Code : decode(ID))
    if (!Code.Valid)
      fail("presentation IDs require UTF-8 without NUL");
}

inline void theme(const widgets::Theme &Theme) {
  for (auto C : {Theme.Text, Theme.SecondaryText, Theme.Panel, Theme.Control,
                 Theme.Accent, Theme.Destructive, Theme.MarkerOutline})
    if (!color(C))
      fail("invalid presentation theme color");
  const float Values[]{
      Theme.FontSize, Theme.HeadingSize,   Theme.Padding,     Theme.Gap,
      Theme.Margin,   Theme.ControlHeight, Theme.MarkerWidth, Theme.Scale};
  if (!finite(Values) || Theme.FontSize <= 0 || Theme.HeadingSize <= 0 ||
      Theme.Padding < 0 || Theme.Gap < 0 || Theme.Margin < 0 ||
      Theme.ControlHeight <= 0 || Theme.MarkerWidth < 0 || Theme.Scale <= 0)
    fail("invalid presentation theme dimensions");
  for (const auto *Slice : {&Theme.PanelBackground, &Theme.ControlBackground,
                            &Theme.HoverBackground, &Theme.PressedBackground}) {
    if (!*Slice)
      continue;
    if (!(*Slice)->Texture || !std::isfinite((*Slice)->BorderPixels) ||
        (*Slice)->BorderPixels < 0 || !color((*Slice)->Tint))
      fail("invalid presentation nine-slice background");
  }
  if (Theme.ProgramOverride &&
      (!Theme.ProgramOverride->Vertex || !Theme.ProgramOverride->Fragment))
    fail("invalid presentation shader override");
}

struct Canvas {
  float Width = 0;
  float Height = 0;
  float PixelScale = 1;
};

struct WidgetFrame {
  widgets::Context &Context;

  explicit WidgetFrame(widgets::Context &Context) : Context(Context) {}

  ~WidgetFrame() {
    try {
      Context.endFrame();
    } catch (...) {
    }
  }
};

inline Canvas canvas(const widgets::Viewport &View, float Scale) {
  const float Values[]{View.WindowWidth, View.WindowHeight, View.DrawableWidth,
                       View.DrawableHeight, Scale};
  if (!finite(Values) || View.WindowWidth < 0 || View.WindowHeight < 0 ||
      View.DrawableWidth < 0 || View.DrawableHeight < 0 || Scale <= 0)
    fail("invalid presentation viewport or scale");
  if (!View.WindowWidth || !View.WindowHeight || !View.DrawableWidth ||
      !View.DrawableHeight)
    return {};
  const float Effective =
      std::min(View.DrawableWidth / 1280, View.DrawableHeight / 720) * Scale;
  const Canvas Result{View.DrawableWidth / Effective,
                      View.DrawableHeight / Effective, Effective};
  const float Output[]{Result.Width, Result.Height, Result.PixelScale};
  if (!finite(Output) || Effective <= 0)
    fail("presentation canvas overflow");
  return Result;
}

inline void font(const assets::FontData &Font) {
  require(assets::validate(Font.Options));
  if (!std::isfinite(Font.Ascent) || !std::isfinite(Font.LineHeight) ||
      Font.LineHeight <= 0 || !Font.Glyphs.contains('?') ||
      !Font.Glyphs.contains(' '))
    fail("invalid presentation font metrics");
}
} // namespace tengine::presentation::detail

#endif // TENGINE_LIB_PRESENTATION_PRESENTATIONINTERNAL_H

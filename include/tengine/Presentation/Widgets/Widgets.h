//==------------------- Widgets.h - Interactive controls -------------------==//
//
// Build interactive controls; handle layout, focus, and input.
//
//==------------------------------------------------------------------------==//

#ifndef TENGINE_PRESENTATION_WIDGETS_WIDGETS_H
#define TENGINE_PRESENTATION_WIDGETS_WIDGETS_H

#include "tengine/Assets/AssetManager.h"
#include "tengine/Platform/Input/Input.h"
#include "tengine/Presentation/Text/Text.h"
#include "tengine/Renderer/Render2D/Draw2D.h"

#include <memory>
#include <optional>
#include <string>
#include <unordered_map>
#include <unordered_set>

namespace tengine::presentation::widgets {
namespace detail {
class Access;
} // namespace detail

struct NineSlice {
  assets::TextureHandle Texture;
  float BorderPixels = 8;
  renderer::Color Tint = {1, 1, 1, 1};
};

struct Theme {
  renderer::Color Text = {.88f, .85f, .79f, 1};
  renderer::Color SecondaryText = {.57f, .54f, .49f, 1};
  renderer::Color Panel = {.035f, .032f, .029f, .96f};
  renderer::Color Control = {.075f, .068f, .058f, 1};
  renderer::Color Accent = {.70f, .32f, .12f, 1};
  renderer::Color Destructive = {.55f, .14f, .12f, 1};
  renderer::Color MarkerOutline = {.16f, .14f, .11f, 1};
  float FontSize = 24;
  float HeadingSize = 32;
  float Padding = 16;
  float Gap = 8;
  float Margin = 24;
  float ControlHeight = 48;
  float MarkerWidth = 2;
  float Scale = 1;
  std::optional<NineSlice> PanelBackground;
  std::optional<NineSlice> ControlBackground;
  std::optional<NineSlice> HoverBackground;
  std::optional<NineSlice> PressedBackground;
  std::optional<renderer::ShaderProgram> ProgramOverride;
};
enum class Anchor {
  TopLeft,
  TopCenter,
  TopRight,
  CenterLeft,
  Center,
  CenterRight,
  BottomLeft,
  BottomCenter,
  BottomRight
};
enum class FontRole { Body, Heading };
enum class Tone { Normal, Secondary, Destructive };

struct Viewport {
  float WindowWidth = 0;
  float WindowHeight = 0;
  float DrawableWidth = 0;
  float DrawableHeight = 0;
};

struct InputOptions {
  bool Interactive = true;
  bool Modal = false;
  bool Focused = true;
  bool MouseCaptured = false;
};

struct WidgetOptions {
  std::optional<renderer::Rect> Bounds;
  std::optional<assets::FontHandle> Font;
  std::optional<renderer::Color> TextColor;
  float Width = 0;
  float Height = 0;
  float FontSize = 0;
  bool Enabled = true;
  FontRole Role = FontRole::Body;
  Tone TextTone = Tone::Normal;
  text::Alignment Alignment = text::Alignment::Left;
  std::optional<NineSlice> Background;
  std::optional<renderer::ShaderProgram> ProgramOverride;
};

struct PanelOptions {
  Anchor Placement = Anchor::TopLeft;
  float Width = 480;
  std::optional<renderer::Rect> Bounds;
};

struct ScrollOptions {
  float Width = 0;
  float Height = 0;
  float WheelStep = 48;
  bool KeyboardNavigation = true;
};

struct ScrollState {
  float Offset = 0;
  float ContentHeight = 0;
  float ViewHeight = 0;
  bool AtEnd = true;
};

struct Results {
  std::unordered_set<std::string> Clicked;
  std::unordered_map<std::string, bool> Checked;
  std::unordered_map<std::string, float> Values;
  bool WantsMouse = false;
  bool WantsKeyboard = false;
  std::string Focused;
  bool clicked(const std::string &ID) const;
};

class Context {
public:
  static Expected<std::unique_ptr<Context>>
  create(assets::AssetManager &Assets, const assets::FontPair &Fonts,
         const Theme &Theme = {});
  ~Context();
  Context(const Context &) = delete;
  Context &operator=(const Context &) = delete;

  Error beginFrame(const platform::input::InputSnapshot &Input,
                   const Viewport &Viewport, double RealDeltaTime,
                   const InputOptions &Options = {});

  void beginPanel(const std::string &ID, const PanelOptions &Options = {});
  void beginRow(const std::string &ID);
  void beginColumn(const std::string &ID);
  void beginScroll(const std::string &ID, const ScrollOptions &Options = {});
  void endContainer();

  void label(std::string Text, const WidgetOptions &Options = {});
  void heading(std::string Text, const WidgetOptions &Options = {});
  void separator();
  void image(assets::TextureHandle Texture, float Aspect,
             const WidgetOptions &Options = {});

  void button(const std::string &ID, std::string Text,
              const WidgetOptions &Options = {});
  void checkbox(const std::string &ID, std::string Text, bool Value,
                const WidgetOptions &Options = {});
  void slider(const std::string &ID, std::string Text, float Value,
              float Min = 0, float Max = 1, float Step = 0,
              const WidgetOptions &Options = {});

  Expected<Results> endFrame();
  Error appendTo(renderer::Draw2D &Screen) const;

  Expected<ScrollState> scrollState(const std::string &ID) const;
  Error setScrollOffset(const std::string &ID, float Offset);
  Error scrollToEnd(const std::string &ID);
  Error reveal(const std::string &ContainerID, const std::string &WidgetID);

  void cancelInteraction();
  void requestFocus(std::string ID);
  std::string focused() const;

  Error setScale(float Scale);
  std::optional<renderer::Rect> bounds(const std::string &ID) const;

private:
  friend class detail::Access;
  struct Impl;
  explicit Context(std::unique_ptr<Impl> State);
  std::unique_ptr<Impl> State;
};
} // namespace tengine::presentation::widgets

#endif // TENGINE_PRESENTATION_WIDGETS_WIDGETS_H

//==----------------------- HUD.h - Heads-up display -----------------------==//
//
// Display status text and interaction prompts over the scene.
//
//==------------------------------------------------------------------------==//

#ifndef TENGINE_PRESENTATION_HUD_HUD_H
#define TENGINE_PRESENTATION_HUD_HUD_H

#include "tengine/Platform/Input/ActionMap.h"
#include "tengine/Presentation/Widgets/Widgets.h"

#include <memory>
#include <optional>
#include <string>

namespace tengine::presentation::hud {
struct Prompt {
  std::string Action;
  platform::input::Button Button;
};

struct Options {
  widgets::Theme Theme;
  bool Crosshair = true;
  std::optional<assets::TextureHandle> CrosshairTexture;
  renderer::Color CrosshairColor = {.88f, .85f, .79f, 1};
  float CrosshairSize = 12;
  float CrosshairThickness = 2;
};

class HUD {
public:
  static Expected<std::unique_ptr<HUD>> create(assets::AssetManager &Assets,
                                               const assets::FontPair &Fonts,
                                               const Options &Options = {});
  ~HUD();
  HUD(const HUD &) = delete;
  HUD &operator=(const HUD &) = delete;
  Error update(const widgets::Viewport &Viewport,
               const std::optional<Prompt> &Prompt = {}, bool Visible = true);
  Error appendTo(renderer::Draw2D &Screen) const;
  Error setScale(float Scale);

private:
  struct Impl;
  explicit HUD(std::unique_ptr<Impl> State);
  std::unique_ptr<Impl> State;
};
} // namespace tengine::presentation::hud

#endif // TENGINE_PRESENTATION_HUD_HUD_H

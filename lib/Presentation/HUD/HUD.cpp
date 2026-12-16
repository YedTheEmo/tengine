#include "tengine/Presentation/HUD/HUD.h"

#include "../PresentationInternal.h"

namespace tengine::presentation::hud {
namespace ui = presentation::detail;

struct HUD::Impl {
  assets::AssetManager &Assets;
  assets::FontPair Fonts;
  hud::Options Config;
  std::unique_ptr<widgets::Context> Widgets;
  renderer::Draw2D Draw;
  float Scale = 1;
  bool Ready = false;

  explicit Impl(assets::AssetManager &Assets) : Assets(Assets) {}
};

HUD::HUD(std::unique_ptr<Impl> State) : State(std::move(State)) {}

HUD::~HUD() = default;

Expected<std::unique_ptr<HUD>> HUD::create(assets::AssetManager &Assets,
                                           const assets::FontPair &Fonts,
                                           const hud::Options &Options) {
  return ui::guard([&]() -> Expected<std::unique_ptr<HUD>> {
    if (!ui::color(Options.CrosshairColor) ||
        !std::isfinite(Options.CrosshairSize) ||
        !std::isfinite(Options.CrosshairThickness) ||
        Options.CrosshairSize <= 0 || Options.CrosshairThickness <= 0 ||
        Options.CrosshairThickness > Options.CrosshairSize)
      return makeError("tengine: invalid HUD crosshair options");
    auto State = std::make_unique<Impl>(Assets);
    State->Fonts = Fonts;
    State->Config = Options;
    State->Widgets =
        ui::take(widgets::Context::create(Assets, Fonts, Options.Theme));
    return std::unique_ptr<HUD>(new HUD(std::move(State)));
  });
}

Error HUD::update(const widgets::Viewport &Viewport,
                  const std::optional<hud::Prompt> &Prompt, bool Visible) {
  return ui::guard([&]() -> Error {
    auto &HUDState = *State;
    HUDState.Ready = false;
    HUDState.Draw = {};
    const auto Canvas =
        ui::canvas(Viewport, HUDState.Config.Theme.Scale * HUDState.Scale);
    HUDState.Draw.setCanvas(Canvas.Width, Canvas.Height);
    ui::require(HUDState.Widgets->beginFrame({}, Viewport, 0,
                                             {false, false, true, false}));
    ui::WidgetFrame Frame(*HUDState.Widgets);
    if (Visible && Canvas.Width && Canvas.Height && Prompt) {
      if (!Prompt->Button.isValid()) {
        ui::take(HUDState.Widgets->endFrame());
        return makeError("tengine: invalid HUD prompt button");
      }
      const auto Font = ui::take(HUDState.Assets.font(HUDState.Fonts.Body));
      const auto Message = platform::input::buttonLabel(Prompt->Button) +
                           " \xe2\x80\x94 " + Prompt->Action;
      const auto Width =
          std::max(1.f, std::min(600.f, Canvas.Width -
                                            2 * HUDState.Config.Theme.Margin));
      const auto Layout = ui::take(text::layout(
          *Font, Message,
          {HUDState.Config.Theme.FontSize,
           std::max(1.f, Width - 2 * HUDState.Config.Theme.Padding),
           text::Alignment::Center}));
      const auto Height = Layout.Height + 2 * HUDState.Config.Theme.Padding;
      widgets::PanelOptions Panel;
      Panel.Bounds = renderer::Rect{
          (Canvas.Width - Width) / 2,
          std::max(0.f, Canvas.Height - Height - HUDState.Config.Theme.Margin),
          Width, Height};
      HUDState.Widgets->beginPanel("hud/prompt", Panel);
      widgets::WidgetOptions Label;
      Label.Alignment = text::Alignment::Center;
      HUDState.Widgets->label(Message, Label);
      HUDState.Widgets->endContainer();
    }
    ui::take(HUDState.Widgets->endFrame());
    ui::require(HUDState.Widgets->appendTo(HUDState.Draw));

    // Draw the crosshair after the prompt widgets.
    if (Visible && Canvas.Width && Canvas.Height && HUDState.Config.Crosshair) {
      const auto X = Canvas.Width / 2;
      const auto Y = Canvas.Height / 2;
      const auto HalfSize = HUDState.Config.CrosshairSize / 2;
      if (HUDState.Config.CrosshairTexture) {
        ui::take(HUDState.Assets.texture(*HUDState.Config.CrosshairTexture));
        HUDState.Draw.quad(
            {{X - HalfSize, Y - HalfSize, 2 * HalfSize, 2 * HalfSize},
             {0, 0, 1, 1},
             HUDState.Config.CrosshairColor,
             *HUDState.Config.CrosshairTexture});
      } else {
        const auto HalfThickness = HUDState.Config.CrosshairThickness / 2;
        ui::quad(
            HUDState.Draw,
            {X - HalfSize, Y - HalfThickness, 2 * HalfSize, 2 * HalfThickness},
            HUDState.Config.CrosshairColor);
        ui::quad(
            HUDState.Draw,
            {X - HalfThickness, Y - HalfSize, 2 * HalfThickness, 2 * HalfSize},
            HUDState.Config.CrosshairColor);
      }
    }
    HUDState.Ready = true;
    return Error::success();
  });
}

Error HUD::appendTo(renderer::Draw2D &Screen) const {
  return ui::guard([&]() -> Error {
    if (!State->Ready)
      return makeError("tengine: HUD requires a successful update");
    ui::take(State->Assets.font(State->Fonts.Body));
    ui::take(State->Assets.font(State->Fonts.Heading));
    Screen.append(State->Draw);
    return Error::success();
  });
}

Error HUD::setScale(float Scale) {
  if (auto Failure = State->Widgets->setScale(Scale))
    return Failure;
  State->Scale = Scale;
  State->Ready = false;
  return Error::success();
}
} // namespace tengine::presentation::hud

#include "tengine/Presentation/Menus/Menus.h"

#include "../PresentationAccess.h"
#include "../PresentationInternal.h"
#include "../Widgets/WidgetAccess.h"
#include "tengine/Platform/Input/ActionMap.h"

#include <chrono>
#include <functional>
#include <iomanip>
#include <locale>
#include <map>
#include <set>
#include <sstream>
#include <type_traits>

namespace tengine::presentation::menus {
namespace ui = presentation::detail;
using platform::input::KeyCode;

static bool settingsPage(Screen TargetScreen) {
  return TargetScreen == Screen::Settings || TargetScreen == Screen::Display ||
         TargetScreen == Screen::Audio || TargetScreen == Screen::Controls;
}

static std::string date(int64_t Seconds) {
  if (Seconds < 0 || Seconds > 253402300799ll)
    return "Unknown date";
  const std::chrono::sys_seconds Time{std::chrono::seconds{Seconds}};
  const auto Day = std::chrono::floor<std::chrono::days>(Time);
  const std::chrono::year_month_day YMD{Day};
  const std::chrono::hh_mm_ss Clock{Time - Day};
  std::ostringstream Out;
  Out.imbue(std::locale::classic());
  Out << std::setfill('0') << std::setw(4) << int(YMD.year()) << '-'
      << std::setw(2) << unsigned(YMD.month()) << '-' << std::setw(2)
      << unsigned(YMD.day()) << ' ' << std::setw(2) << Clock.hours().count()
      << ':' << std::setw(2) << Clock.minutes().count() << " UTC";
  return Out.str();
}

struct Menu::Impl {
  assets::AssetManager &Assets;
  assets::FontPair Fonts;
  menus::Options Config;
  std::unique_ptr<widgets::Context> Widgets;
  renderer::Draw2D Draw;
  Screen Current = Screen::Main;
  Screen Origin = Screen::Main;
  Screen ConfirmReturn = Screen::Main;
  bool Visible = false;
  bool Ready = false;
  SessionState Session;
  LoadingScreen Loading;
  std::vector<SaveRow> Saves;
  std::vector<Setting> Baseline;
  std::vector<Setting> Draft;
  std::optional<std::string> Selected;
  std::optional<Confirmation> Confirm;
  std::vector<Command> Pending;
  std::string Listening;
  std::string Status;
  uint64_t Through = 0;
  uint64_t Reset = 0;
  float Scale = 1;
  double Time = 0;
  uint64_t Generation = 0;
  Error Failure;

  explicit Impl(assets::AssetManager &Assets) : Assets(Assets) {}

  void change(Screen TargetScreen) {
    Current = TargetScreen;
    Ready = false;
    Listening.clear();
    Widgets->cancelInteraction();
  }

  const SaveRow *selected() const {
    if (Selected)
      for (const auto &Save : Saves)
        if (Save.SlotID == *Selected)
          return &Save;
    return nullptr;
  }

  bool loadable() const {
    return std::any_of(Saves.begin(), Saves.end(), [](const auto &Save) {
      return Save.Availability == SaveAvailability::Loadable;
    });
  }

  bool allowed(const Command &Command) const {
    if (Session.Busy)
      return false;
    switch (Command.Type) {
    case Action::Resume:
    case Action::ReturnToMain:
      return Session.ActiveSession;
    case Action::Continue:
      return Session.ActiveSession ||
             (Session.PersistenceEnabled && loadable());
    case Action::SaveGame:
      if (!Session.ActiveSession || !Session.PersistenceEnabled ||
          !Session.CheckpointAvailable)
        return false;
      if (Command.SlotID)
        return std::any_of(Saves.begin(), Saves.end(), [&](const auto &Save) {
          return Save.SlotID == *Command.SlotID;
        });
      return true;
    case Action::LoadGame:
      return Session.PersistenceEnabled && Command.SlotID &&
             std::any_of(Saves.begin(), Saves.end(), [&](const auto &Save) {
               return Save.SlotID == *Command.SlotID &&
                      Save.Availability == SaveAvailability::Loadable;
             });
    default:
      return true;
    }
  }

  void command(Command Command) {
    if (!allowed(Command)) {
      Status = "This action is currently unavailable.";
      return;
    }
    std::optional<ConfirmationReason> Reason;
    if (Command.Type == Action::SaveGame && Command.SlotID)
      Reason = ConfirmationReason::OverwriteSave;
    if (Session.ActiveSession) {
      if (Command.Type == Action::NewGame)
        Reason = ConfirmationReason::NewGame;
      if (Command.Type == Action::LoadGame)
        Reason = ConfirmationReason::LoadGame;
      if (Command.Type == Action::ReturnToMain)
        Reason = ConfirmationReason::ReturnToMain;
      if (Command.Type == Action::Quit)
        Reason = ConfirmationReason::QuitSession;
    }
    if (!Reason) {
      Pending.push_back(std::move(Command));
      return;
    }
    Confirmation Value;
    Value.Reason = *Reason;
    Value.Pending = std::move(Command);
    Value.Title = *Reason == ConfirmationReason::OverwriteSave
                      ? "Overwrite this save?"
                      : "Leave this session?";
    Value.Message = *Reason == ConfirmationReason::OverwriteSave
                        ? "The selected save will be replaced."
                        : "Progress since the current checkpoint may be lost.";
    ConfirmReturn = Current;
    Confirm = std::move(Value);
    change(Screen::Confirm);
  }

  void back() {
    if (!Listening.empty()) {
      Listening.clear();
      Widgets->cancelInteraction();
      return;
    }
    if (Current == Screen::Loading)
      return;
    if (Current == Screen::Confirm) {
      Confirm.reset();
      change(ConfirmReturn);
    } else if (Current == Screen::Display || Current == Screen::Audio ||
               Current == Screen::Controls) {
      change(Screen::Settings);
    } else if (Current == Screen::Settings) {
      Draft = Baseline;
      Pending.push_back({Action::CancelSettings, {}, {}});
      change(Origin);
    } else if (Current == Screen::Save || Current == Screen::Load) {
      change(Origin);
    } else if (Current == Screen::Pause) {
      command({Action::Resume, {}, {}});
    }
  }
};

Menu::Menu(std::unique_ptr<Impl> State) : State(std::move(State)) {}

Menu::~Menu() = default;

Expected<std::unique_ptr<Menu>> Menu::create(assets::AssetManager &Assets,
                                             const assets::FontPair &Fonts,
                                             const menus::Options &Options) {
  return ui::guard([&]() -> Expected<std::unique_ptr<Menu>> {
    const float Sizes[]{Options.MenuWidth, Options.TitleSize,
                        Options.PauseDimOpacity};
    if (!ui::finite(Sizes) || Options.MenuWidth <= 0 ||
        Options.TitleSize <= 0 || Options.PauseDimOpacity < 0 ||
        Options.PauseDimOpacity > 1)
      return makeError("tengine: invalid menu options");
    auto State = std::make_unique<Impl>(Assets);
    State->Fonts = Fonts;
    State->Config = Options;
    State->Widgets =
        ui::take(widgets::Context::create(Assets, Fonts, Options.Theme));
    return std::unique_ptr<Menu>(new Menu(std::move(State)));
  });
}

void Menu::show(Screen Screen) {
  State->Failure = ui::guard([&]() -> Error {
    if (static_cast<unsigned>(Screen) >
        static_cast<unsigned>(menus::Screen::Loading))
      return makeError("tengine: invalid menu screen");
    if (Screen == menus::Screen::Main || Screen == menus::Screen::Pause) {
      State->Origin = Screen;
      State->Confirm.reset();
    }
    if (settingsPage(Screen) && !settingsPage(State->Current))
      State->Draft = State->Baseline;
    State->Visible = true;
    State->change(Screen);
    return Error::success();
  });
}

void Menu::hide() {
  State->Visible = false;
  State->Ready = false;
  State->Listening.clear();
  State->Widgets->cancelInteraction();
}

void Menu::back() {
  State->Failure = ui::guard([&]() -> Error {
    State->back();
    return Error::success();
  });
}

bool Menu::visible() const { return State->Visible; }

Screen Menu::screen() const { return State->Current; }

Screen Menu::returnScreen() const { return State->Origin; }

void Menu::setSessionState(const SessionState &State) {
  this->State->Session = State;
}

Error Menu::setSaves(std::span<const SaveRow> Saves) {
  return ui::guard([&]() -> Error {
    std::set<std::string> IDs;
    for (const auto &Save : Saves) {
      ui::identifier(Save.SlotID);
      if (!IDs.insert(Save.SlotID).second ||
          (Save.Availability != SaveAvailability::Loadable &&
           Save.Availability != SaveAvailability::Incompatible &&
           Save.Availability != SaveAvailability::Unreadable))
        return makeError("tengine: invalid or duplicate save row");
    }
    std::vector<SaveRow> Copy(Saves.begin(), Saves.end());
    State->Saves.swap(Copy);
    if (State->Selected && !State->selected())
      State->Selected.reset();
    if (!State->Selected && !State->Saves.empty())
      State->Selected = State->Saves.front().SlotID;
    return Error::success();
  });
}

std::optional<std::string> Menu::selectedSlot() const {
  return State->Selected;
}

Error Menu::selectSlot(const std::string &SlotID) {
  for (const auto &Save : State->Saves)
    if (Save.SlotID == SlotID) {
      State->Selected = SlotID;
      return Error::success();
    }
  return makeError("tengine: unknown save row");
}

const Confirmation *Menu::confirmation() const {
  return State->Confirm ? &*State->Confirm : nullptr;
}

Error Menu::setSettings(std::span<const Setting> Settings) {
  return ui::guard([&]() -> Error {
    std::set<std::string> IDs;
    for (const auto &Setting : Settings) {
      ui::identifier(Setting.ID);
      if (!IDs.insert(Setting.ID).second || !settingsPage(Setting.Page) ||
          Setting.Value.valueless_by_exception())
        return makeError("tengine: invalid or duplicate menu setting");
      std::visit(
          [](const auto &Value) {
            using T = std::decay_t<decltype(Value)>;
            if constexpr (std::is_same_v<T, Slider>) {
              const float Values[]{Value.Value, Value.Min, Value.Max,
                                   Value.Step, Value.Max - Value.Min};
              if (!ui::finite(Values) || Value.Min >= Value.Max ||
                  Value.Step < 0 || Value.Value < Value.Min ||
                  Value.Value > Value.Max)
                ui::fail("invalid menu slider");
            } else if constexpr (std::is_same_v<T, Binding>) {
              if (!Value.Value.isValid())
                ui::fail("invalid menu binding");
            }
          },
          Setting.Value);
    }
    std::vector<Setting> Baseline(Settings.begin(), Settings.end()),
        Draft = Baseline;
    State->Baseline.swap(Baseline);
    State->Draft.swap(Draft);
    State->Listening.clear();
    State->Widgets->cancelInteraction();
    return Error::success();
  });
}

void Menu::setLoading(const LoadingScreen &Loading) {
  State->Failure = ui::guard([&]() -> Error {
    if (!std::isfinite(Loading.Progress))
      return makeError("tengine: invalid loading progress");
    State->Loading = Loading;
    State->Loading.Progress = std::clamp(Loading.Progress, 0.f, 1.f);
    return Error::success();
  });
}

void Menu::setStatus(std::string Message) {
  State->Status = std::move(Message);
}

Error Menu::setScale(float Scale) {
  if (auto Failure = State->Widgets->setScale(Scale))
    return Failure;
  State->Scale = Scale;
  State->Ready = false;
  return Error::success();
}

Expected<Results> Menu::update(const platform::input::InputSnapshot &Input,
                               const widgets::Viewport &Viewport,
                               double RealDeltaTime,
                               const widgets::InputOptions &Options) {
  return updateImpl(Input, Viewport, RealDeltaTime, Options, false);
}

Expected<Results> Menu::updateImpl(const platform::input::InputSnapshot &Input,
                                   const widgets::Viewport &Viewport,
                                   double RealDeltaTime,
                                   const widgets::InputOptions &Options,
                                   bool DrawingOnly) {
  return ui::guard([&]() -> Expected<Results> {
    auto &MenuState = *State;
    MenuState.Ready = false;
    if (MenuState.Failure)
      return MenuState.Failure;
    if (!std::isfinite(RealDeltaTime) || RealDeltaTime < 0)
      return makeError("tengine: invalid menu elapsed time");
    if (!MenuState.Visible)
      return Results{};

    // Refresh drawing without advancing time or repeating input.
    if (!DrawingOnly && (MenuState.Generation != Input.generation() ||
                         MenuState.Reset != Input.resetGeneration()))
      MenuState.Time += std::min(RealDeltaTime, .25);
    if (!DrawingOnly) {
      MenuState.Generation = Input.generation();
      if (MenuState.Reset != Input.resetGeneration()) {
        MenuState.Listening.clear();
        MenuState.Through = Input.sequence();
        MenuState.Reset = Input.resetGeneration();
      }
    }
    const auto Canvas =
        ui::canvas(Viewport, MenuState.Config.Theme.Scale * MenuState.Scale);
    const bool Interactive = !DrawingOnly && Options.Interactive &&
                             Options.Focused && !MenuState.Session.Busy &&
                             Canvas.Width > 0 && Canvas.Height > 0;
    if (!Interactive && !DrawingOnly) {
      MenuState.Listening.clear();
      MenuState.Through = Input.sequence();
    }
    if (Interactive) {
      for (const auto &Event : Input.transitions()) {
        if (Event.Sequence <= MenuState.Through || !Event.Down)
          continue;

        // Consume the next control for binding capture.
        if (!MenuState.Listening.empty()) {
          if (Event.Control.Key == KeyCode::Escape) {
            MenuState.Listening.clear();
            MenuState.Widgets->cancelInteraction();
            break;
          }
          if (!Event.Control.isValid() ||
              (Options.MouseCaptured &&
               Event.Control.Mouse != platform::input::MouseButton::Unknown))
            continue;
          for (auto &Setting : MenuState.Draft)
            if (Setting.ID == MenuState.Listening && Setting.Enabled) {
              if (auto *Binding = std::get_if<menus::Binding>(&Setting.Value))
                Binding->Value = Event.Control;
              break;
            }
          MenuState.Widgets->requestFocus("menu/setting/" +
                                          MenuState.Listening);
          MenuState.Listening.clear();
          MenuState.Status.clear();
          MenuState.Widgets->cancelInteraction();
          break;
        }
        if (Event.Control.Key == KeyCode::Escape) {
          MenuState.back();
          break;
        }
      }
    }
    if (!DrawingOnly)
      MenuState.Through = std::max(MenuState.Through, Input.sequence());

    auto Mode = Options;
    Mode.Modal = true;
    Mode.Interactive = Interactive && MenuState.Listening.empty();
    if (DrawingOnly)
      ui::require(
          widgets::detail::Access::beginDrawing(*MenuState.Widgets, Viewport));
    else
      ui::require(
          MenuState.Widgets->beginFrame(Input, Viewport, RealDeltaTime, Mode));
    ui::WidgetFrame Frame(*MenuState.Widgets);
    MenuState.Draw = {};
    MenuState.Draw.setCanvas(Canvas.Width, Canvas.Height);

    std::map<std::string, std::function<void()>> Actions;
    const auto &Theme = MenuState.Config.Theme;
    auto Button = [&](const std::string &ID, const std::string &Text,
                      bool Enabled, std::function<void()> Action,
                      widgets::Tone Tone = widgets::Tone::Normal) {
      widgets::WidgetOptions Options;
      Options.Enabled = Enabled;
      Options.TextTone = Tone;
      MenuState.Widgets->button(ID, Text, Options);
      if (Enabled)
        Actions.emplace(ID, std::move(Action));
    };
    auto Do = [&](Action Type, std::optional<std::string> Slot = {}) {
      MenuState.command({Type, std::move(Slot), {}});
    };
    if (Canvas.Width && Canvas.Height) {
      const auto Backdrop =
          MenuState.Origin == Screen::Pause
              ? renderer::Color{0, 0, 0, MenuState.Config.PauseDimOpacity}
              : renderer::Color{.015f, .013f, .012f, 1};
      ui::quad(MenuState.Draw, {0, 0, Canvas.Width, Canvas.Height}, Backdrop);
      const float Width =
          std::max(1.f, std::min(MenuState.Config.MenuWidth,
                                 Canvas.Width - 2 * Theme.Margin));
      widgets::PanelOptions Panel;
      Panel.Bounds =
          renderer::Rect{std::min(Theme.Margin, Canvas.Width / 2),
                         std::min(Theme.Margin, Canvas.Height / 2), Width,
                         std::max(1.f, Canvas.Height - 2 * Theme.Margin)};
      MenuState.Widgets->beginPanel("menu/panel", Panel);
      const std::string Title =
          MenuState.Current == Screen::Main      ? MenuState.Config.Title
          : MenuState.Current == Screen::Pause   ? "Paused"
          : MenuState.Current == Screen::Save    ? MenuState.Config.SaveLabel
          : MenuState.Current == Screen::Load    ? MenuState.Config.LoadLabel
          : MenuState.Current == Screen::Loading ? MenuState.Config.LoadingLabel
          : MenuState.Current == Screen::Confirm
              ? (MenuState.Confirm ? MenuState.Confirm->Title : "Confirm")
          : MenuState.Current == Screen::Display ? "Display"
          : MenuState.Current == Screen::Audio   ? "Audio"
          : MenuState.Current == Screen::Controls
              ? "Controls"
              : MenuState.Config.SettingsLabel;
      widgets::WidgetOptions Heading;
      Heading.FontSize = MenuState.Current == Screen::Main
                             ? MenuState.Config.TitleSize
                             : Theme.HeadingSize;
      MenuState.Widgets->heading(Title, Heading);
      MenuState.Widgets->beginScroll("menu/body", {});
      if (MenuState.Current == Screen::Main ||
          MenuState.Current == Screen::Pause) {
        const bool Main = MenuState.Current == Screen::Main;
        if (Main) {
          Button("menu/continue", MenuState.Config.ContinueLabel,
                 MenuState.allowed({Action::Continue, {}, {}}),
                 [&] { Do(Action::Continue); });
          Button("menu/new", MenuState.Config.NewGameLabel,
                 !MenuState.Session.Busy, [&] { Do(Action::NewGame); });
        } else {
          Button("menu/resume", MenuState.Config.ResumeLabel,
                 MenuState.allowed({Action::Resume, {}, {}}),
                 [&] { Do(Action::Resume); });
          Button("menu/save", MenuState.Config.SaveLabel,
                 MenuState.allowed({Action::SaveGame, {}, {}}),
                 [&] { MenuState.change(Screen::Save); });
        }
        Button("menu/load", MenuState.Config.LoadLabel,
               !MenuState.Session.Busy &&
                   MenuState.Session.PersistenceEnabled &&
                   !MenuState.Saves.empty(),
               [&] { MenuState.change(Screen::Load); });
        Button("menu/settings", MenuState.Config.SettingsLabel,
               !MenuState.Session.Busy, [&] {
                 MenuState.Draft = MenuState.Baseline;
                 MenuState.change(Screen::Settings);
                 MenuState.Pending.push_back({Action::OpenSettings, {}, {}});
               });
        if (!Main)
          Button(
              "menu/main", MenuState.Config.ReturnToMainLabel,
              MenuState.allowed({Action::ReturnToMain, {}, {}}),
              [&] { Do(Action::ReturnToMain); }, widgets::Tone::Destructive);
        Button(
            "menu/quit", MenuState.Config.QuitLabel, !MenuState.Session.Busy,
            [&] { Do(Action::Quit); }, widgets::Tone::Destructive);
      } else if (settingsPage(MenuState.Current)) {
        if (MenuState.Current == Screen::Settings) {
          Button("menu/display", "Display", !MenuState.Session.Busy,
                 [&] { MenuState.change(Screen::Display); });
          Button("menu/audio", "Audio", !MenuState.Session.Busy,
                 [&] { MenuState.change(Screen::Audio); });
          Button("menu/controls", "Controls", !MenuState.Session.Busy,
                 [&] { MenuState.change(Screen::Controls); });
        }
        for (const auto &Setting : MenuState.Draft) {
          if (Setting.Page != MenuState.Current)
            continue;
          widgets::WidgetOptions ControlOptions;
          ControlOptions.Enabled = Setting.Enabled && !MenuState.Session.Busy;
          const auto ID = "menu/setting/" + Setting.ID;
          std::visit(
              [&](const auto &Value) {
                using V = std::decay_t<decltype(Value)>;
                if constexpr (std::is_same_v<V, Toggle>) {
                  MenuState.Widgets->checkbox(ID, Setting.Label, Value.Value,
                                              ControlOptions);
                } else if constexpr (std::is_same_v<V, Slider>) {
                  std::ostringstream Label;
                  Label.imbue(std::locale::classic());
                  Label << Setting.Label << "  " << std::setprecision(3)
                        << Value.Value;
                  MenuState.Widgets->slider(ID, Label.str(), Value.Value,
                                            Value.Min, Value.Max, Value.Step,
                                            ControlOptions);
                } else {
                  const auto Text =
                      Setting.Label + "  " +
                      (MenuState.Listening == Setting.ID
                           ? "Press a key or mouse button..."
                           : platform::input::buttonLabel(Value.Value));
                  Button(ID, Text, ControlOptions.Enabled,
                         [&, Name = Setting.ID] {
                           MenuState.Listening = Name;
                           MenuState.Through = Input.sequence();
                           MenuState.Widgets->cancelInteraction();
                         });
                }
              },
              Setting.Value);
        }
        if (!MenuState.Listening.empty())
          MenuState.Widgets->label("Escape cancels rebinding.");
        Button("menu/apply", "Apply",
               !MenuState.Session.Busy && MenuState.Listening.empty(), [&] {
                 MenuState.Pending.push_back(
                     {Action::ApplySettings, {}, MenuState.Draft});
               });
        Button("menu/cancel", "Cancel", !MenuState.Session.Busy, [&] {
          MenuState.Draft = MenuState.Baseline;
          MenuState.Pending.push_back({Action::CancelSettings, {}, {}});
          MenuState.change(MenuState.Origin);
        });
        if (MenuState.Current != Screen::Settings)
          Button("menu/back", "Back", !MenuState.Session.Busy,
                 [&] { MenuState.back(); });
      } else if (MenuState.Current == Screen::Save ||
                 MenuState.Current == Screen::Load) {
        const bool Save = MenuState.Current == Screen::Save;
        MenuState.Widgets->label(MenuState.Config.CheckpointNotice);
        if (Save)
          Button("menu/new-save", MenuState.Config.NewSaveLabel,
                 MenuState.allowed({Action::SaveGame, {}, {}}),
                 [&] { Do(Action::SaveGame); });
        if (MenuState.Saves.empty())
          MenuState.Widgets->label("No saves.");
        for (const auto &Row : MenuState.Saves) {
          std::string Label =
              (MenuState.Selected && *MenuState.Selected == Row.SlotID ? "> "
                                                                       : "") +
              (Row.Name.empty() ? Row.SlotID : Row.Name);
          if (!Row.ChapterName.empty())
            Label += "\n" + Row.ChapterName;
          if (!Row.CheckpointName.empty())
            Label += " / " + Row.CheckpointName;
          Label += "\n" + date(Row.SavedAtUnixSeconds);
          if (Row.Availability != SaveAvailability::Loadable)
            Label += Row.Availability == SaveAvailability::Incompatible
                         ? "\nIncompatible"
                         : "\nUnreadable";
          if (!Row.Status.empty())
            Label += "\n" + Row.Status;
          Button(
              "menu/slot/" + Row.SlotID, Label, !MenuState.Session.Busy,
              [&, ID = Row.SlotID] { MenuState.Selected = ID; },
              Row.Availability == SaveAvailability::Loadable
                  ? widgets::Tone::Normal
                  : widgets::Tone::Secondary);
        }
        const Command Selected{
            Save ? Action::SaveGame : Action::LoadGame, MenuState.Selected, {}};
        Button(
            "menu/selected",
            Save ? "Overwrite selected save" : MenuState.Config.LoadLabel,
            MenuState.Selected.has_value() && MenuState.allowed(Selected),
            [&, Selected] { MenuState.command(Selected); },
            Save ? widgets::Tone::Destructive : widgets::Tone::Normal);
        Button("menu/back", "Back", !MenuState.Session.Busy,
               [&] { MenuState.back(); });
      } else if (MenuState.Current == Screen::Confirm) {
        if (!MenuState.Confirm) {
          MenuState.Widgets->label("No action is awaiting confirmation.");
        } else {
          MenuState.Widgets->label(MenuState.Confirm->Message);
          Button(
              "menu/confirm", "Confirm",
              MenuState.allowed(MenuState.Confirm->Pending),
              [&] {
                MenuState.Pending.push_back(MenuState.Confirm->Pending);
                MenuState.Confirm.reset();
                MenuState.change(MenuState.ConfirmReturn);
              },
              widgets::Tone::Destructive);
        }
        Button("menu/back", "Cancel", true, [&] { MenuState.back(); });
      } else if (MenuState.Current == Screen::Loading) {
        if (!MenuState.Loading.ChapterName.empty())
          MenuState.Widgets->heading(MenuState.Loading.ChapterName);
        if (!MenuState.Loading.NodeName.empty())
          MenuState.Widgets->label(MenuState.Loading.NodeName);
        if (!MenuState.Loading.SceneName.empty())
          MenuState.Widgets->label(MenuState.Loading.SceneName);
        MenuState.Widgets->label(MenuState.Loading.Status);
        if (MenuState.Loading.Indeterminate) {
          const auto Dots = static_cast<size_t>(MenuState.Time * 2) % 4;
          MenuState.Widgets->label("Loading" + std::string(Dots, '.'));
        } else {
          widgets::WidgetOptions Progress;
          Progress.Enabled = false;
          MenuState.Widgets->slider("menu/progress",
                                    std::to_string(static_cast<unsigned>(
                                        MenuState.Loading.Progress * 100)) +
                                        "%",
                                    MenuState.Loading.Progress, 0, 1, .01f,
                                    Progress);
        }
      }
      MenuState.Widgets->endContainer();
      if (!MenuState.Status.empty()) {
        widgets::WidgetOptions Status;
        Status.TextTone = widgets::Tone::Secondary;
        MenuState.Widgets->label(MenuState.Status, Status);
      }
      MenuState.Widgets->endContainer();
    }
    const auto Interaction = ui::take(MenuState.Widgets->endFrame());
    ui::require(MenuState.Widgets->appendTo(MenuState.Draw));
    for (auto &Setting : MenuState.Draft) {
      const auto ID = "menu/setting/" + Setting.ID;
      if (const auto CheckedEntry = Interaction.Checked.find(ID);
          CheckedEntry != Interaction.Checked.end())
        if (auto *Toggle = std::get_if<menus::Toggle>(&Setting.Value))
          Toggle->Value = CheckedEntry->second;
      if (const auto ValueEntry = Interaction.Values.find(ID);
          ValueEntry != Interaction.Values.end())
        if (auto *Slider = std::get_if<menus::Slider>(&Setting.Value))
          Slider->Value = ValueEntry->second;
    }
    if (Interactive && MenuState.Listening.empty())
      for (const auto &[ID, Function] : Actions)
        if (Interaction.clicked(ID)) {
          Function();
          break;
        }
    Results Result;
    Result.WantsMouse =
        Interaction.WantsMouse || (Interactive && !MenuState.Listening.empty());
    Result.WantsKeyboard = Interaction.WantsKeyboard ||
                           (Interactive && !MenuState.Listening.empty());
    if (!DrawingOnly) {
      Result.Commands = std::move(MenuState.Pending);
      MenuState.Pending.clear();
    }
    Result.Draft = MenuState.Draft;
    MenuState.Ready = true;
    return Result;
  });
}

Error Menu::appendTo(renderer::Draw2D &Screen) const {
  return ui::guard([&]() -> Error {
    if (!State->Visible)
      return Error::success();
    if (!State->Ready)
      return makeError("tengine: menu requires a successful update");
    ui::take(State->Assets.font(State->Fonts.Body));
    ui::take(State->Assets.font(State->Fonts.Heading));
    Screen.append(State->Draw);
    return Error::success();
  });
}
} // namespace tengine::presentation::menus

namespace tengine::presentation::detail {
Error Access::refresh(menus::Menu &Menu, const widgets::Viewport &Viewport) {
  auto Result = Menu.updateImpl({}, Viewport, 0, {}, true);
  return Result ? Error::success() : Result.takeError();
}
} // namespace tengine::presentation::detail

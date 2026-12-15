//==----------------------- Menus.h - Default menus ------------------------==//
//
// Default menus, settings, save screens, and emitted commands.
//
//==------------------------------------------------------------------------==//

#ifndef TENGINE_PRESENTATION_MENUS_MENUS_H
#define TENGINE_PRESENTATION_MENUS_MENUS_H

#include "tengine/Presentation/Widgets/Widgets.h"

#include <array>
#include <cstdint>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <variant>
#include <vector>

namespace tengine::presentation::detail {
class Access;
} // namespace tengine::presentation::detail

namespace tengine::presentation::menus {
enum class Screen {
  Main,
  Pause,
  Settings,
  Display,
  Audio,
  Controls,
  Save,
  Load,
  Confirm,
  Loading
};
enum class Action {
  Continue,
  NewGame,
  Resume,
  SaveGame,
  LoadGame,
  OpenSettings,
  ReturnToMain,
  Quit,
  ApplySettings,
  CancelSettings
};
inline constexpr std::array<Action, 5> MainActions = {
    Action::Continue, Action::NewGame, Action::LoadGame, Action::OpenSettings,
    Action::Quit};
inline constexpr std::array<Action, 6> PauseActions = {
    Action::Resume,       Action::SaveGame,     Action::LoadGame,
    Action::OpenSettings, Action::ReturnToMain, Action::Quit};

struct Toggle {
  bool Value = false;
};

struct Slider {
  float Value = 0;
  float Min = 0;
  float Max = 1;
  float Step = 0;
};

struct Binding {
  platform::input::Button Value;
};

using SettingValue = std::variant<Toggle, Slider, Binding>;

struct Setting {
  std::string ID;
  std::string Label;
  Screen Page = Screen::Settings;
  SettingValue Value;
  bool Enabled = true;
};
enum class SaveAvailability { Loadable, Incompatible, Unreadable };

struct SaveRow {
  std::string SlotID;
  std::string Name;
  std::string ChapterName;
  std::string CheckpointName;
  int64_t SavedAtUnixSeconds = 0;
  SaveAvailability Availability = SaveAvailability::Loadable;
  std::string Status;
};

struct SessionState {
  bool ActiveSession = false;
  bool PersistenceEnabled = false;
  bool CheckpointAvailable = false;
  bool Busy = false;
};

struct LoadingScreen {
  std::string ChapterName;
  std::string NodeName;
  std::string SceneName;
  std::string Status;
  float Progress = 0;
  bool Indeterminate = true;
};

struct Command {
  Action Type = Action::Resume;
  std::optional<std::string> SlotID;
  std::vector<Setting> Settings;
};
enum class ConfirmationReason {
  OverwriteSave,
  NewGame,
  LoadGame,
  ReturnToMain,
  QuitSession
};

struct Confirmation {
  ConfirmationReason Reason = ConfirmationReason::OverwriteSave;
  Command Pending;
  std::string Title;
  std::string Message;
};

struct Options {
  std::string Title = "TEngine";
  std::string ContinueLabel = "Continue";
  std::string NewGameLabel = "New Game";
  std::string ResumeLabel = "Resume";
  std::string SaveLabel = "Save Game";
  std::string LoadLabel = "Load Game";
  std::string NewSaveLabel = "New Save";
  std::string SettingsLabel = "Settings";
  std::string ReturnToMainLabel = "Return to Main Menu";
  std::string QuitLabel = "Quit";
  std::string LoadingLabel = "Loading";
  std::string CheckpointNotice = "Loading restarts this story section";
  widgets::Theme Theme;
  float MenuWidth = 420;
  float TitleSize = 64;
  float PauseDimOpacity = .65f;
};

struct Results {
  std::vector<Command> Commands;
  std::vector<Setting> Draft;
  bool WantsMouse = false;
  bool WantsKeyboard = false;
};

class Menu {
public:
  static Expected<std::unique_ptr<Menu>> create(assets::AssetManager &Assets,
                                                const assets::FontPair &Fonts,
                                                const Options &Options = {});
  ~Menu();
  Menu(const Menu &) = delete;
  Menu &operator=(const Menu &) = delete;
  void show(Screen Screen);
  void hide();
  void back();
  bool visible() const;
  Screen screen() const;
  Screen returnScreen() const;
  void setSessionState(const SessionState &State);
  Error setSaves(std::span<const SaveRow> Saves);
  std::optional<std::string> selectedSlot() const;
  Error selectSlot(const std::string &SlotID);
  const Confirmation *confirmation() const;
  Error setSettings(std::span<const Setting> Settings);
  void setLoading(const LoadingScreen &Loading);
  void setStatus(std::string Message);
  Expected<Results> update(const platform::input::InputSnapshot &Input,
                           const widgets::Viewport &Viewport,
                           double RealDeltaTime,
                           const widgets::InputOptions &Options = {});
  Error appendTo(renderer::Draw2D &Screen) const;
  Error setScale(float Scale);

private:
  friend class presentation::detail::Access;
  Expected<Results> updateImpl(const platform::input::InputSnapshot &Input,
                               const widgets::Viewport &Viewport,
                               double RealDeltaTime,
                               const widgets::InputOptions &Options,
                               bool DrawingOnly);
  struct Impl;
  explicit Menu(std::unique_ptr<Impl> State);
  std::unique_ptr<Impl> State;
};
} // namespace tengine::presentation::menus

#endif // TENGINE_PRESENTATION_MENUS_MENUS_H

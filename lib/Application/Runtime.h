#ifndef TENGINE_LIB_APPLICATION_RUNTIME_H
#define TENGINE_LIB_APPLICATION_RUNTIME_H

#include "tengine/Application/Game.h"
#include "tengine/Application/PresentationContext.h"
#include "tengine/Application/RenderContext.h"
#include "tengine/Application/Run.h"
#include "tengine/Application/SceneContext.h"
#include "tengine/Application/Settings/MenuSettings.h"
#include "tengine/Application/SetupContext.h"
#include "tengine/Application/SimulationContext.h"
#include "tengine/Platform/Platform.h"
#include "tengine/Renderer/Renderer.h"
#include "tengine/Scene/SceneManager.h"
#include "tengine/Timing/Timing.h"

#include <deque>
#include <map>
#include <set>
#include <variant>

namespace tengine::application::detail {
class Runtime final : public story::Host {
public:
  Runtime(Game &Game, const Options &Options);
  ~Runtime();
  Error execute();
  Error close();

  struct SceneDefinitionCommand {
    std::unique_ptr<scene::SceneDefinition> Definition;
    std::optional<scene::TransitionOptions> Options;
  };

  struct SceneIDCommand {
    std::string ID;
    std::optional<scene::TransitionOptions> Options;
  };

  struct StartStoryCommand {
    std::string ID;
  };

  struct ContinueCommand {};

  struct SaveCommand {
    std::optional<persistence::SaveSlot> Slot;
    std::string Name;
  };

  struct LoadCommand {
    persistence::SaveSlot Slot;
  };

  struct MenuCommand {
    presentation::menus::Command Value;
  };

  struct PauseCommand {};

  struct ResumeCommand {};

  struct MainMenuCommand {};

  struct SettingsCommand {
    settings::Values Values;
  };

  struct CaptureCommand {
    bool Captured;
  };

  using Command =
      std::variant<SceneDefinitionCommand, SceneIDCommand, StartStoryCommand,
                   ContinueCommand, SaveCommand, LoadCommand, MenuCommand,
                   PauseCommand, ResumeCommand, MainMenuCommand,
                   SettingsCommand, CaptureCommand>;
  static bool isTransition(const Command &Command);
  Error enqueue(Command Command);
  Error dispatch(Command Command);
  Error drain();
  Error report(Error Failure);
  Error setProfile(bool Presentation,
                   const platform::input::BindingProfile &Profile,
                   const std::string &Group);
  Error registerScene(const std::string &ID, StorySceneFactory Factory);
  Error startScene(std::unique_ptr<scene::SceneDefinition> Definition,
                   std::optional<scene::TransitionOptions> Transition = {});
  Error startScene(const std::string &ID,
                   std::optional<scene::TransitionOptions> Transition = {});
  Error startStory(const std::string &ID,
                   const persistence::Checkpoint *Saved = nullptr);
  Error load(const persistence::SaveSlot &Slot);
  Error save(const std::optional<persistence::SaveSlot> &Slot,
             const std::string &Name);
  Error continueSession();
  Error menuCommand(const presentation::menus::Command &Command);
  Error mainMenu();
  Error pause();
  Error resume();
  Error applySettings(const settings::Values &Values, bool Persist);
  std::vector<presentation::menus::Setting> menuSettings() const;
  Expected<platform::input::BindingProfile>
  configuredProfile(const settings::Values &Values);
  Error refreshSaves();
  Error advanceLoading();
  Error loadingFailed(Error Failure);
  Error advanceStory();
  Error synchronizePrompt();
  Error updateUI(double Delta);
  void updateMenuState();
  Error refreshPresentation();
  Error render(double Now);
  Error updateCapture();
  void resetInput();
  bool paused() const;
  bool busy() const;
  const story::Status &storyStatus() const;
  const persistence::Checkpoint *checkpoint() const;
  Error publish(story::Event Event);
  Error requestNodeEntry(const story::NodeEntry &Entry) override;
  Error invoke(const story::ActionInvocation &Action) override;

  struct Session {
    persistence::Bank Bank;
    std::shared_ptr<const story::Program> Program;
    std::unique_ptr<story::Interpreter> Interpreter;
    std::optional<persistence::Checkpoint> Checkpoint;
  };

  Game &Client;
  Options Config;
  std::unique_ptr<platform::Platform> Platform;
  std::unique_ptr<platform::window::Window> Window;
  std::unique_ptr<assets::vfs::FileSystem> Content;
  std::unique_ptr<assets::AssetManager> Assets;
  std::optional<assets::AssetScope> Persistent;
  std::unique_ptr<renderer::Renderer> Renderer;
  std::unique_ptr<scene::SceneManager> Scenes;
  std::unique_ptr<settings::Store> Settings;
  std::unique_ptr<persistence::SaveStore> Saves;
  std::unique_ptr<timing::Scheduler> Scheduler;
  std::unique_ptr<presentation::menus::Menu> Menu;
  std::unique_ptr<presentation::dialogue::DialoguePanel> Dialogue;
  std::unique_ptr<presentation::widgets::Context> Widgets;

  struct TransitionState {
    std::unique_ptr<Session> Candidate;
    std::optional<story::NodeEntry> Entry;
    scene::TransitionOptions Options;
    bool ResetDialogue = false;
  };

  // Keep the active session separate from the pending scene and story entry.
  std::unique_ptr<Session> Active;
  TransitionState Pending;
  persistence::BankSnapshot Defaults;
  std::map<std::string, StorySceneFactory> SceneFactories;
  std::map<std::string, StoryActionHandler> Actions;
  std::map<std::string, assets::vfs::Path> Stories;
  std::set<std::string> DefaultScenes;
  std::set<std::string> DefaultStories;
  std::optional<bool> FullscreenOverride;
  std::string SelectedStory;

  std::deque<Command> Commands;

  std::vector<platform::input::Button> Blocked;
  std::vector<platform::input::Button> PresentationBlocked;
  platform::input::InputBuffer SimulationBuffer;
  platform::input::InputSnapshot RawInput;
  platform::input::InputSnapshot UIInput;
  platform::input::InputSnapshot SimulationInput;
  platform::input::ActionMap SimulationMap;
  platform::input::ActionMap PresentationMap;
  platform::input::BindingProfile SimulationProfile;
  platform::input::BindingProfile PresentationProfile;
  std::string SimulationGroup;
  std::string PresentationGroup;
  platform::input::ActionView SimulationActions;
  platform::input::ActionView PresentationActions;

  presentation::widgets::Viewport Viewport;
  renderer::CelStyle ActiveCelStyle;
  renderer::Color ActiveClearColor{0, 0, 0, 1};
  renderer::SkyStyle ActiveSky;
  renderer::PostProcessStyle ActivePostProcess;
  renderer::Frame *Frame = nullptr;
  DisplayState Display = DisplayState::MainMenu;
  Error LastError;
  bool Quit = false;
  bool Initialized = false;
  bool Closed = false;
  bool Reserved = false;
  bool DesiredCapture = false;
  bool WasPaused = true;
  bool WasFocused = false;
  bool FreshGame = false;
  bool CustomWidgetsValid = false;
  bool Starting = true;
  bool RecoveredPrompt = false;
  std::optional<std::string> ChoiceResponse;
  double PassDelta = 0;
  double RenderDelta = 0;
  double LastRender = 0;
  uint64_t Prompt = 0;
  uint64_t TranscriptID = 0;
  uint64_t PromptEntry = 0;
  uint32_t FrameIndex = 0;

  Requests RequestAPI;
  Bindings BindingAPI;
  StoryBindings StoryAPI;
  AudioPlayback AudioAPI;
  SetupContext SetupAPI;
  SimulationContext SimulationAPI;
  RenderContext RenderAPI;
  PresentationContext PresentationAPI;
  SceneContext SceneAPI;
};

int executeRuntime(Runtime &Runtime);
Error loadLaunch(Runtime &Runtime, int Argc, const char *const *Argv);
} // namespace tengine::application::detail

#endif // TENGINE_LIB_APPLICATION_RUNTIME_H

#include "Runtime.h"

#include "../Platform/PlatformAccess.h"
#include "../Presentation/PresentationAccess.h"
#include "../Presentation/Widgets/WidgetAccess.h"
#include "../Scene/SceneAccess.h"
#include "../Story/StoryAccess.h"

#include <algorithm>
#include <cmath>
#include <exception>
#include <iostream>
#include <limits>
#include <stdexcept>
#include <type_traits>
#include <utility>

namespace tengine::application {

static void require(Error Failure) {
  if (Failure)
    throw std::runtime_error(Failure.toString());
}

template <typename T> static T take(Expected<T> Value) {
  if (!Value)
    throw std::runtime_error(Value.takeError().toString());
  return std::move(*Value);
}

static void diagnose(const Error &Failure) {
  if (Failure)
    std::cerr << Failure.toString() << '\n';
}

int run(Game &Game, const Options &Options) {
  detail::Runtime Runtime(Game, Options);
  return detail::executeRuntime(Runtime);
}

int detail::executeRuntime(Runtime &Runtime) {
  Error Failure;
  try {
    Failure = Runtime.execute();
  } catch (const std::exception &Exception) {
    Failure = makeError(Exception.what());
  } catch (...) {
    Failure = makeError("tengine: unexpected application failure");
  }
  diagnose(Failure);
  auto Cleanup = Runtime.close();
  diagnose(Cleanup);
  return Failure || Cleanup ? 1 : 0;
}
} // namespace tengine::application

namespace tengine::application::detail {
namespace input = platform::input;
namespace menus = presentation::menus;
namespace widgets = presentation::widgets;
namespace dialogue = presentation::dialogue;
using SceneAccess = scene::detail::SceneAccess;

Runtime::Runtime(Game &Game, const Options &Options)
    : Client(Game), Config(Options), SimulationActions(SimulationMap.view()),
      PresentationActions(PresentationMap.view()),
      ActiveCelStyle(Options.Renderer.Cel), RequestAPI(*this),
      BindingAPI(*this), StoryAPI(*this), AudioAPI(*this), SetupAPI(*this),
      SimulationAPI(*this), RenderAPI(*this), PresentationAPI(*this),
      SceneAPI(*this) {}

Runtime::~Runtime() {
  try {
    diagnose(close());
  } catch (...) {
  }
}

Error Runtime::execute() {
  Scheduler = take(timing::Scheduler::create(Config.Timing));
  Settings = take(settings::Store::open(Config.Settings));
  for (const auto &Warning : Settings->warnings())
    std::cerr << Warning << '\n';
  platform::Options PlatformOptions;
  PlatformOptions.Audio.MasterVolume = Settings->values().MasterVolume;
  Platform = take(platform::Platform::create(PlatformOptions));
  const auto &Values = Settings->values();
  Window = take(Platform->windows().create(
      {Config.Title, Values.Width, Values.Height,
       FullscreenOverride.value_or(Values.Fullscreen)}));
  Content = take(assets::vfs::FileSystem::create(Config.Assets.Content));
  Assets = take(assets::AssetManager::create(*Content));
  Persistent.emplace(take(Assets->createScope()));
  require(Persistent->enqueue(Config.PersistentResources));
  assets::AssetManifest Fonts;
  Fonts.Resources.emplace_back(
      assets::DefaultFontRequest{assets::BuiltinFontFace::LexendRegular, {}});
  Fonts.Resources.emplace_back(
      assets::DefaultFontRequest{assets::BuiltinFontFace::LexendSemibold, {}});
  require(Persistent->enqueue(Fonts));

  Renderer =
      take(renderer::Renderer::create(*Window, *Assets, Config.Renderer));

  // Connect scene loading to GPU preparation and scope retirement.
  scene::detail::LoadingHooks Hooks;
  Hooks.Upload =
      [this](
          const scene::Scene &World,
          const assets::AssetScope &Scope) -> Expected<assets::LoadProgress> {
    return take(Renderer->prepareSceneNext(World, Scope));
  };
  Hooks.Retire = [this](assets::ScopeID Scope) {
    Platform->audio().stopScope(Scope);
    require(Renderer->releaseScope(Scope));
    return Error::success();
  };
  Scenes = take(SceneAccess::createManager(*Assets, *Content, std::move(Hooks),
                                           Config.SceneTransitions));
  if (Config.Persistence)
    Saves = take(persistence::SaveStore::open(*Config.Persistence));
  Active = std::make_unique<Session>();

  Initialized = true;
  require(Client.initialize(SetupAPI));
  Starting = false;
  if (Quit)
    return Error::success();

  // Prepare persistent resources before creating the default presentation.
  while (!Persistent->ready()) {
    Platform->windows().pollEvents();
    if (Window->closeRequested() || Quit)
      return Error::success();
    take(Persistent->preloadNext());
  }
  while (!take(Renderer->prepareResourcesNext(*Persistent)).Complete) {
    Platform->windows().pollEvents();
    if (Window->closeRequested() || Quit)
      return Error::success();
  }

  assets::FontPair Pair{
      take(Persistent->defaultFont()),
      take(Persistent->defaultFont(assets::BuiltinFontFace::LexendSemibold))};
  Menu = take(menus::Menu::create(*Assets, Pair, Config.Menus));
  Dialogue = take(
      dialogue::DialoguePanel::create(*Assets, Pair, Config.StoryPresentation));
  Widgets = take(widgets::Context::create(*Assets, Pair, Config.Widgets));
  auto InitialSettings = Settings->values();
  InitialSettings.Fullscreen =
      FullscreenOverride.value_or(InitialSettings.Fullscreen);
  require(applySettings(InitialSettings, false));
  require(Menu->setSettings(menuSettings()));
  Menu->show(menus::Screen::Main);
  report(refreshSaves());
  Window->subscribe({{},
                     {},
                     {},
                     {},
                     [this](bool) { resetInput(); },
                     [this](platform::window::Size Size) {
                       if (!Window->displayState().Fullscreen)
                         Settings->rememberWindow(Size.Width, Size.Height);
                     },
                     [this] { Quit = true; }});

  timing::Clock Clock;
  double Previous = Clock.elapsedSeconds();
  LastRender = Previous;
  WasFocused = Window->focused();
  resetInput();
  require(drain());

  while (!Quit) {
    Platform->windows().pollEvents();
    if (Window->closeRequested() || Quit)
      break;
    const double Now = Clock.elapsedSeconds();
    PassDelta = std::max(0.0, Now - Previous);
    Previous = Now;
    RawInput = Platform->input().snapshot();
    const auto Logical = Window->logicalSize();
    const auto Drawable = Window->drawableSize();
    Viewport = {static_cast<float>(Logical.Width),
                static_cast<float>(Logical.Height),
                static_cast<float>(Drawable.Width),
                static_cast<float>(Drawable.Height)};
    if (Window->focused() != WasFocused) {
      resetInput();
      WasFocused = Window->focused();
    }
    require(updateCapture());
    RawInput = Platform->input().snapshot();
    Scheduler->beginPass(PassDelta, paused());
    require(advanceStory());

    // Let presentation consume input before any simulation tick.
    require(updateUI(PassDelta));
    if (Quit)
      break;
    require(drain());
    if (Quit)
      break;
    require(advanceLoading());
    if (Quit)
      break;
    require(drain());
    if (Quit)
      break;
    require(advanceStory());

    const bool Paused = paused();
    if (Paused != WasPaused) {
      resetInput();
      WasPaused = Paused;
    }
    Scheduler->setSimulationPaused(Paused);

    // Run fixed ticks independently of whether this pass draws a frame.
    while (!Quit && Scheduler->nextSimulationStep()) {
      SimulationInput = SimulationBuffer.consume();
      SimulationMap.update(SimulationInput);
      SimulationActions = SimulationMap.view();
      auto *World = Scenes->active();
      SceneAccess::beginTick(*World);
      Client.simulate(Scheduler->currentPass().SimulationDeltaTime,
                      SimulationAPI);
      SceneAccess::finishTick(*World,
                              Scheduler->currentPass().SimulationDeltaTime);
      if (Quit)
        break;
      require(drain());
      if (Quit)
        break;
      require(advanceStory());
      Scheduler->setSimulationPaused(paused());
      if (paused()) {
        resetInput();
        break;
      }
    }
    Scheduler->finishSimulation();
    if (Quit)
      break;

    if (Scheduler->currentPass().RenderDue) {
      require(refreshPresentation());
      if (!Quit && Scheduler->consumeRenderDeadline())
        require(render(Clock.elapsedSeconds()));
    }
    if (Quit)
      break;
    require(drain());
    require(updateCapture());
    const auto CurrentDrawable = Window->drawableSize();
    const bool CanDraw =
        !Window->minimized() && CurrentDrawable.Width && CurrentDrawable.Height;

    // Subtract work already spent in this pass before waiting.
    double Delay = Scheduler->secondsUntilNextPass(CanDraw);
    if (busy())
      Delay = std::min(Delay, .001);
    Delay = std::max(0.0, Delay - (Clock.elapsedSeconds() - Now));
    if (Delay > 0)
      Platform->windows().waitEvents(std::min(Delay, .05));
  }
  return Error::success();
}

Error Runtime::close() {
  if (Closed)
    return Error::success();
  Closed = true;
  Quit = true;
  Error Failure;
  auto Record = [&](Error Error) {
    if (!Error)
      return;
    Failure = Failure ? makeError(Failure.toString() + "; " + Error.toString())
                      : std::move(Error);
  };

  // Continue cleanup after failures and report them together.
  auto Attempt = [&](auto Function) {
    try {
      auto Error = Function();
      Record(Error);
      return !Error;
    } catch (const std::exception &Error) {
      Record(makeError(Error.what()));
    } catch (...) {
      Record(makeError("tengine: unknown shutdown failure"));
    }
    return false;
  };

  if (Initialized)
    Attempt([&] {
      Client.shutdown();
      return Error::success();
    });
  Commands.clear();
  if (Settings)
    Attempt([&] { return Settings->flushWindow(); });
  if (Window)
    Attempt([&] { return Window->setMouseCaptured(false); });
  if (Platform)
    Attempt([&] {
      Platform->audio().stopAll();
      return Error::success();
    });
  if (Scenes && !Attempt([&] { return SceneAccess::clear(*Scenes); })) {
    Renderer.reset();
    Attempt([&] {
      SceneAccess::abandon(*Scenes);
      return Error::success();
    });
  }

  Scenes.reset();
  Pending.Candidate.reset();
  Active.reset();
  Widgets.reset();
  Dialogue.reset();
  Menu.reset();
  if (Renderer && Persistent) {
    Attempt([&] { return Renderer->releaseScope(Persistent->id()); });
    Attempt([&] { return Renderer->waitIdle(); });
  }

  Renderer.reset();
  Persistent.reset();
  Assets.reset();
  Content.reset();
  Window.reset();
  Platform.reset();
  return Failure;
}

bool Runtime::busy() const {
  return Reserved || Pending.Candidate || Pending.Entry ||
         (Scenes && Scenes->loading());
}

bool Runtime::paused() const {
  const auto State = storyStatus().State;
  return Display != DisplayState::Playing || busy() || !Scenes ||
         !Scenes->active() || State == story::ExecutionState::Dialogue ||
         State == story::ExecutionState::Choice ||
         (Window &&
          ((Config.Timing.PauseWhenUnfocused && !Window->focused()) ||
           (Config.Timing.PauseWhenMinimized && Window->minimized())));
}

const story::Status &Runtime::storyStatus() const {
  static const story::Status Inactive;
  return Active && Active->Interpreter ? Active->Interpreter->status()
                                       : Inactive;
}

const persistence::Checkpoint *Runtime::checkpoint() const {
  return Active && Active->Checkpoint ? &*Active->Checkpoint : nullptr;
}

Error Runtime::report(Error Failure) {
  if (!Failure)
    return Error::success();
  LastError = Failure;
  if (Menu)
    Menu->setStatus(Failure.toString());
  diagnose(Failure);
  return Failure;
}

bool Runtime::isTransition(const Command &Command) {
  return std::holds_alternative<SceneDefinitionCommand>(Command) ||
         std::holds_alternative<SceneIDCommand>(Command) ||
         std::holds_alternative<StartStoryCommand>(Command) ||
         std::holds_alternative<ContinueCommand>(Command) ||
         std::holds_alternative<LoadCommand>(Command);
}

Error Runtime::enqueue(Command Command) {
  if (Quit || Closed)
    return report(makeError("tengine: application is shutting down"));
  const bool Transition = isTransition(Command);
  if (Transition && busy())
    return report(makeError("tengine: session transition is busy"));

  // Reserve a transition only after its command is successfully queued.
  Commands.push_back(std::move(Command));
  if (Transition)
    Reserved = true;
  return Error::success();
}

Error Runtime::dispatch(Command Command) {
  return std::visit(
      [this](auto &Value) -> Error {
        using T = std::decay_t<decltype(Value)>;
        if constexpr (std::is_same_v<T, SceneDefinitionCommand>)
          return startScene(std::move(Value.Definition), Value.Options);
        else if constexpr (std::is_same_v<T, SceneIDCommand>)
          return startScene(Value.ID, Value.Options);
        else if constexpr (std::is_same_v<T, StartStoryCommand>)
          return startStory(Value.ID);
        else if constexpr (std::is_same_v<T, ContinueCommand>)
          return continueSession();
        else if constexpr (std::is_same_v<T, SaveCommand>)
          return save(Value.Slot, Value.Name);
        else if constexpr (std::is_same_v<T, LoadCommand>)
          return load(Value.Slot);
        else if constexpr (std::is_same_v<T, MenuCommand>)
          return menuCommand(Value.Value);
        else if constexpr (std::is_same_v<T, PauseCommand>)
          return pause();
        else if constexpr (std::is_same_v<T, ResumeCommand>)
          return resume();
        else if constexpr (std::is_same_v<T, MainMenuCommand>)
          return mainMenu();
        else if constexpr (std::is_same_v<T, SettingsCommand>)
          return applySettings(Value.Values, true);
        else {
          static_assert(std::is_same_v<T, CaptureCommand>);
          DesiredCapture = Value.Captured;
          return updateCapture();
        }
      },
      Command);
}

Error Runtime::drain() {
  size_t ProcessedCommandCount = 0;
  while (!Commands.empty() && !Quit) {
    ++ProcessedCommandCount;
    if (ProcessedCommandCount > 10000)
      return makeError("tengine: application request loop exceeded its budget");
    auto Command = std::move(Commands.front());
    Commands.pop_front();
    const bool Transition = isTransition(Command);

    // Release the reservation before dispatch so the handler can start loading.
    if (Transition)
      Reserved = false;
    auto Failure = dispatch(std::move(Command));
    if (Transition && Failure) {
      FreshGame = false;
      Client.onSceneLoadFailed(Failure);
    }
    report(Failure);
  }
  return Error::success();
}

void Runtime::resetInput() {
  if (!Platform)
    return;
  const auto Held = Platform->input().snapshot();
  auto Empty = platform::detail::Access::filter(Held, true, true, Blocked);
  platform::detail::Access::filter(Held, true, true, PresentationBlocked);
  SimulationBuffer.discardTransient(Empty);
  SimulationMap.discardTransient(Empty);
  PresentationMap.discardTransient(Empty);
  SimulationInput = Empty;
  SimulationActions = SimulationMap.view();
  PresentationActions = PresentationMap.view();
  if (Widgets)
    Widgets->cancelInteraction();
  if (Scheduler)
    Scheduler->resetSimulationBacklog();
}

Error Runtime::setProfile(bool Presentation,
                          const input::BindingProfile &Profile,
                          const std::string &GroupName) {
  input::ActionMap Map;
  if (auto OperationFailure = Map.importBindings(Profile))
    return OperationFailure;
  if (!GroupName.empty()) {
    if (auto OperationFailure = Map.setActiveGroup(GroupName))
      return OperationFailure;
  }
  if (Presentation) {
    PresentationProfile = Profile;
    PresentationGroup = GroupName;
    PresentationMap = std::move(Map);
  } else {
    SimulationProfile = Profile;
    SimulationGroup = GroupName;
    SimulationMap = std::move(Map);
  }
  resetInput();
  return Error::success();
}

Error Runtime::registerScene(const std::string &ID, StorySceneFactory Factory) {
  if (!Starting || ID.empty() || !Factory ||
      (SceneFactories.contains(ID) && !DefaultScenes.contains(ID)))
    return makeError("tengine: invalid, duplicate or late scene registration");
  SceneFactories.insert_or_assign(ID, std::move(Factory));
  DefaultScenes.erase(ID);
  return Error::success();
}

Error Runtime::startScene(std::unique_ptr<scene::SceneDefinition> Definition,
                          std::optional<scene::TransitionOptions> Transition) {
  if (busy())
    return makeError("tengine: session transition is busy");
  auto Next = std::make_unique<Session>();
  if (auto OperationFailure =
          Next->Bank.restore(FreshGame ? Defaults : Active->Bank.snapshot()))
    return OperationFailure;
  Pending.Options = Transition.value_or(Config.SceneTransitions);
  if (auto OperationFailure = SceneAccess::request(
          *Scenes, std::move(Definition), {}, Pending.Options))
    return OperationFailure;
  Pending.Candidate = std::move(Next);
  Pending.ResetDialogue = true;
  FreshGame = false;
  Display = DisplayState::Loading;
  Menu->show(menus::Screen::Loading);
  CustomWidgetsValid = false;
  resetInput();
  return Error::success();
}

Error Runtime::startScene(const std::string &ID,
                          std::optional<scene::TransitionOptions> Transition) {
  auto SceneFactory = SceneFactories.find(ID);
  if (SceneFactory == SceneFactories.end())
    return makeError("tengine: unknown scene: " + ID);
  auto Definition =
      SceneFactory->second(FreshGame ? Defaults : Active->Bank.snapshot());
  if (!Definition)
    return Definition.takeError();
  return startScene(std::move(*Definition), Transition);
}

Error Runtime::startStory(const std::string &Requested,
                          const persistence::Checkpoint *Saved) {
  if (busy())
    return makeError("tengine: session transition is busy");
  std::string ID = Requested.empty() ? SelectedStory : Requested;
  if (ID.empty() && Stories.size() == 1)
    ID = Stories.begin()->first;
  auto StoryResource = Stories.find(ID);
  if (StoryResource == Stories.end())
    return makeError("tengine: select a registered story before starting");
  auto Loaded = story::loadProgram(*Content, StoryResource->second);
  if (!Loaded)
    return Loaded.takeError();
  if (Loaded->StoryID != ID)
    return makeError("tengine: registered story ID does not match its program");
  for (const auto &Node : Loaded->Nodes) {
    if (!SceneFactories.contains(Node.SceneID))
      return makeError("tengine: story scene has no runtime registration: " +
                       Node.SceneID);
    for (const auto &Instruction : Node.Instructions)
      if (const auto *Action = std::get_if<story::Emit>(&Instruction.Operation);
          Action && !Actions.contains(Action->ActionID))
        return makeError("tengine: story action has no runtime registration: " +
                         Action->ActionID);
  }
  if (Config.Persistence && Loaded->Content != Config.Persistence->Content)
    return makeError(
        "tengine: story content identity does not match persistence options");
  auto Next = std::make_unique<Session>();
  if (auto OperationFailure =
          Next->Bank.restore(Saved ? Saved->entryBank() : Defaults))
    return OperationFailure;
  Next->Program = std::make_shared<const story::Program>(std::move(*Loaded));
  auto Interpreter =
      story::Interpreter::create(Next->Program, Next->Bank, *this);
  if (!Interpreter)
    return Interpreter.takeError();
  Next->Interpreter = std::move(*Interpreter);
  Pending.Candidate = std::move(Next);
  Pending.Options = Config.SceneTransitions;
  const auto Failure = Saved ? Pending.Candidate->Interpreter->restore(*Saved)
                             : Pending.Candidate->Interpreter->start();
  if (Failure) {
    Pending.Candidate.reset();
    Pending.Entry.reset();
    return Failure;
  }
  Pending.ResetDialogue = true;
  FreshGame = false;
  return Error::success();
}

Error Runtime::requestNodeEntry(const story::NodeEntry &Value) {
  if (Pending.Entry || Scenes->loading())
    return makeError("tengine: story scene transition is busy");
  Pending.Entry = Value;
  Pending.Options = Config.SceneTransitions;
  CustomWidgetsValid = false;
  Display = DisplayState::Loading;
  if (Menu)
    Menu->show(menus::Screen::Loading);
  resetInput();
  return Error::success();
}

Error Runtime::loadingFailed(Error Failure) {
  const bool Retained =
      Pending.Options.Policy == scene::TransitionPolicy::RetainUntilReady &&
      Scenes->active();
  if (auto OperationFailure = SceneAccess::cancel(*Scenes))
    return OperationFailure;
  if (!Pending.Candidate && Active->Interpreter && Pending.Entry) {
    Active->Interpreter->failNodeEntry(Failure);
    if (Retained) {
      if (auto OperationFailure =
              story::detail::Access::recover(*Active->Interpreter))
        return OperationFailure;
      RecoveredPrompt = true;
    }
  }
  Pending.Candidate.reset();
  Pending.Entry.reset();
  Pending.ResetDialogue = false;
  FreshGame = false;
  ChoiceResponse.reset();
  CustomWidgetsValid = false;
  if (Retained) {
    Display = DisplayState::Paused;
    Menu->show(menus::Screen::Pause);
  } else {
    if (auto OperationFailure = SceneAccess::clear(*Scenes))
      return OperationFailure;
    Active = std::make_unique<Session>();
    if (auto OperationFailure = Active->Bank.restore(Defaults))
      return OperationFailure;
    Display = DisplayState::MainMenu;
    Menu->show(menus::Screen::Main);
    Dialogue->clear();
    Prompt = TranscriptID = PromptEntry = 0;
  }
  report(Failure);
  resetInput();
  Client.onSceneLoadFailed(Failure);
  return Error::success();
}

Error Runtime::advanceLoading() {
  if (!Pending.Entry && !Scenes->loading())
    return Error::success();
  if (Pending.Entry && !Scenes->loading()) {
    const auto SceneFactory = SceneFactories.find(Pending.Entry->SceneID);
    if (SceneFactory == SceneFactories.end())
      return loadingFailed(makeError("tengine: story scene factory missing"));
    auto Definition = SceneFactory->second(Pending.Entry->EntryBank);
    if (!Definition)
      return loadingFailed(Definition.takeError());
    if (auto OperationFailure =
            SceneAccess::request(*Scenes, std::move(*Definition),
                                 Pending.Entry->Resources, Pending.Options))
      return loadingFailed(OperationFailure);
  }
  if (auto OperationFailure = SceneAccess::advance(*Scenes))
    return loadingFailed(OperationFailure);
  if (Quit)
    return Error::success();
  if (!SceneAccess::ready(*Scenes))
    return Error::success();
  auto *Session = Pending.Candidate ? Pending.Candidate.get() : Active.get();
  std::optional<persistence::Checkpoint> NextCheckpoint;

  // Capture the node-entry bank before running any node instructions.
  if (Pending.Entry) {
    persistence::SaveMetadata Metadata;
    Metadata.Content = Session->Program->Content;
    Metadata.Position = Pending.Entry->Position;
    Metadata.Name = Pending.Entry->NodeName;
    Metadata.ChapterName = Pending.Entry->ChapterName;
    Metadata.NodeName = Pending.Entry->NodeName;
    auto Captured = persistence::Checkpoint::capture(std::move(Metadata),
                                                     Pending.Entry->EntryBank);
    if (!Captured)
      return loadingFailed(Captured.takeError());
    NextCheckpoint.emplace(std::move(*Captured));
    if (auto OperationFailure =
            Session->Interpreter->activateNode(*Pending.Entry))
      return loadingFailed(OperationFailure);
  }

  // Commit the ready scene after activating any pending story entry.
  if (auto OperationFailure = SceneAccess::commit(*Scenes))
    return OperationFailure;
  if (Pending.Candidate)
    Active = std::move(Pending.Candidate);
  if (NextCheckpoint)
    Active->Checkpoint = std::move(NextCheckpoint);
  Pending.Entry.reset();
  if (Pending.ResetDialogue) {
    Dialogue->clear();
    Prompt = TranscriptID = PromptEntry = 0;
    Pending.ResetDialogue = false;
  }
  if (ChoiceResponse) {
    require(Dialogue->append({{++TranscriptID},
                              dialogue::EntryKind::Response,
                              {},
                              std::move(*ChoiceResponse)}));
    ChoiceResponse.reset();
  }
  Display = DisplayState::Playing;
  Menu->hide();
  if (Dialogue->suspended())
    Dialogue->resume();
  CustomWidgetsValid = false;
  resetInput();
  if (Quit)
    return Error::success();
  Client.onSceneActivated(SceneAPI);
  SceneAccess::resetInterpolation(*Scenes->active());
  return Error::success();
}

Error Runtime::advanceStory() {
  if (Quit || Display != DisplayState::Playing || busy() ||
      !Active->Interpreter)
    return Error::success();
  return Active->Interpreter->advance();
}

Error Runtime::publish(story::Event Event) {
  if (!Active->Interpreter)
    return makeError("tengine: no active story");
  return Active->Interpreter->publish(std::move(Event));
}

Error Runtime::synchronizePrompt() {
  const auto &Status = storyStatus();
  uint64_t ID = 0;
  std::string Speaker;
  std::string Text;
  std::vector<dialogue::Choice> Choices;
  if (const auto *DialoguePrompt =
          std::get_if<story::DialoguePrompt>(&Status.Presentation)) {
    ID = DialoguePrompt->ID.Value;
    Speaker = DialoguePrompt->Speaker;
    Text = DialoguePrompt->Text;
  } else if (const auto *ChoicePrompt =
                 std::get_if<story::ChoicePrompt>(&Status.Presentation)) {
    ID = ChoicePrompt->ID.Value;
    Speaker = ChoicePrompt->Speaker;
    Text = ChoicePrompt->Text;
    for (const auto &ChoiceOption : ChoicePrompt->Options)
      Choices.push_back({ChoiceOption.ID, ChoiceOption.Text, true});
  }
  if (!ID) {
    if (Prompt)
      Dialogue->clearPrompt();
    Prompt = 0;
    return Error::success();
  }
  if (Prompt == ID)
    return Error::success();
  if (!RecoveredPrompt || !PromptEntry) {
    ++TranscriptID;
    if (auto OperationFailure = Dialogue->append({{TranscriptID},
                                                  dialogue::EntryKind::Dialogue,
                                                  std::move(Speaker),
                                                  std::move(Text)}))
      return OperationFailure;
    PromptEntry = TranscriptID;
  }
  RecoveredPrompt = false;
  if (auto OperationFailure =
          Dialogue->setPrompt({{ID}, {PromptEntry}, std::move(Choices)}))
    return OperationFailure;
  Prompt = ID;
  if (!Dialogue->visible())
    Dialogue->show();
  resetInput();
  return Error::success();
}

Error Runtime::updateUI(double Delta) {
  if (Quit)
    return Error::success();
  if (Display == DisplayState::Playing && !busy())
    require(synchronizePrompt());
  if (RawInput.isKeyPressed(input::KeyCode::Escape) && Window->focused()) {
    if (Menu->visible()) {
      if (Menu->screen() == menus::Screen::Pause)
        require(resume());
    } else if (Display == DisplayState::Playing) {
      require(pause());
    }
  }
  const bool Modal = Menu->visible() || Display == DisplayState::Loading;
  updateMenuState();
  bool Mouse = Modal;
  bool Keyboard = Modal;
  widgets::InputOptions Flags{true, true, Window->focused(),
                              Window->mouseCaptured()};
  if (Menu->visible()) {
    auto Result = Menu->update(RawInput, Viewport, Delta, Flags);
    if (!Result)
      return Result.takeError();
    Mouse |= Result->WantsMouse;
    Keyboard |= Result->WantsKeyboard;
    for (const auto &Command : Result->Commands) {
      if (Command.Type == menus::Action::Quit) {
        Quit = true;
        return Error::success();
      }
      RequestAPI.requestMenuCommand(Command);
    }
    if (!Dialogue->suspended())
      Dialogue->suspend();
  } else {
    if (Dialogue->suspended())
      Dialogue->resume();
    Flags.Modal = false;
    auto Result = Dialogue->update(RawInput, Viewport, Delta, Flags);
    if (!Result)
      return Result.takeError();
    Mouse |= Result->WantsMouse;
    Keyboard |= Result->WantsKeyboard;
    if (Result->Prompt && Result->Prompt->Value == Prompt &&
        Active->Interpreter) {
      Error Failure;
      if (Result->SelectedChoiceID) {
        std::string Text = *Result->SelectedChoiceID;
        if (const auto *Choices =
                std::get_if<story::ChoicePrompt>(&storyStatus().Presentation)) {
          for (const auto &Choice : Choices->Options)
            if (Choice.ID == *Result->SelectedChoiceID)
              Text = Choice.Text;
        }
        Failure =
            Active->Interpreter->choose({Prompt}, *Result->SelectedChoiceID);
        if (!Failure)
          ChoiceResponse = std::move(Text);
      } else if (Result->ContinueRequested) {
        Failure = Active->Interpreter->continueDialogue({Prompt});
      }
      if (Failure) {
        if (Display == DisplayState::Loading ||
            storyStatus().State == story::ExecutionState::Failed) {
          require(story::detail::Access::recover(*Active->Interpreter));
          Display = DisplayState::Paused;
          Menu->show(menus::Screen::Pause);
          RecoveredPrompt = true;
        }
        report(Failure);
      }
    }
  }
  UIInput = platform::detail::Access::filter(RawInput, Mouse, Keyboard,
                                             PresentationBlocked);
  PresentationMap.update(UIInput);
  PresentationActions = PresentationMap.view();
  Flags = {true, false, Window->focused(), Window->mouseCaptured()};
  Flags.Interactive = !Modal && Display == DisplayState::Playing;
  require(Widgets->beginFrame(UIInput, Viewport, Delta, Flags));
  require(Client.present(PresentationAPI));
  if (Quit)
    return Error::success();
  auto Custom = widgets::detail::Access::finish(*Widgets);
  if (!Custom)
    return Custom.takeError();
  CustomWidgetsValid = true;
  Mouse |= Custom->WantsMouse;
  Keyboard |= Custom->WantsKeyboard;
  const bool Paused = paused();

  // Only unconsumed input reaches simulation; paused input must not accumulate.
  auto Filtered = platform::detail::Access::filter(RawInput, Mouse || Paused,
                                                   Keyboard || Paused, Blocked);
  if (Paused)
    SimulationBuffer.discardTransient(Filtered);
  else
    SimulationBuffer.append(Filtered);
  return Error::success();
}

void Runtime::updateMenuState() {
  Menu->setSessionState({Scenes->active() != nullptr, Saves != nullptr,
                         checkpoint() != nullptr, busy()});
  if (Display != DisplayState::Loading)
    return;
  const auto &Progress = Scenes->loadingProgress();
  menus::LoadingScreen Loading;
  Loading.SceneName = Progress.SceneName;
  Loading.Status = "Loading scene";
  if (Pending.Entry) {
    Loading.ChapterName = Pending.Entry->ChapterName;
    Loading.NodeName = Pending.Entry->NodeName;
  }
  Loading.Indeterminate = Progress.Resources.Total == 0;
  if (Progress.Resources.Total)
    Loading.Progress = static_cast<float>(Progress.Resources.Completed) /
                       static_cast<float>(Progress.Resources.Total);
  Menu->setLoading(Loading);
}

Error Runtime::refreshPresentation() {
  if (Display == DisplayState::Playing && !busy())
    if (auto Failure = synchronizePrompt())
      return Failure;
  updateMenuState();
  const auto Logical = Window->logicalSize();
  const auto Drawable = Window->drawableSize();
  Viewport = {
      static_cast<float>(Logical.Width), static_cast<float>(Logical.Height),
      static_cast<float>(Drawable.Width), static_cast<float>(Drawable.Height)};
  if (Menu->visible()) {
    if (!Dialogue->suspended())
      Dialogue->suspend();
  } else if (Dialogue->suspended()) {
    Dialogue->resume();
  }
  if (auto Failure = presentation::detail::Access::refresh(*Menu, Viewport))
    return Failure;
  if (auto Failure = presentation::detail::Access::refresh(*Dialogue, Viewport))
    return Failure;
  return Error::success();
}

Error Runtime::render(double Now) {
  auto Prepared = Renderer->prepareFrame();
  if (!Prepared)
    return Prepared.takeError();
  if (!*Prepared)
    return Error::success();
  renderer::Frame Drawing;
  if (displayRules(Display).DrawScene && Scenes->active())
    require(Renderer->drawScene(*Scenes->active(), Drawing,
                                Scheduler->currentPass().Interpolation));
  Drawing.Cel = ActiveCelStyle;
  Drawing.ClearColor = ActiveClearColor;
  Drawing.Sky = ActiveSky;
  Drawing.PostProcess = ActivePostProcess;
  Drawing.ShaderEnvironment.RealTime = static_cast<float>(
      std::min(Now, static_cast<double>(std::numeric_limits<float>::max())));
  Drawing.ShaderEnvironment.FrameIndex = FrameIndex;
  if (Viewport.WindowWidth > 0 && Viewport.WindowHeight > 0 &&
      Viewport.DrawableWidth > 0 && Viewport.DrawableHeight > 0) {
    const auto Pointer = RawInput.mousePosition();
    Drawing.ShaderEnvironment.Pointer = {
        Pointer.first * Viewport.DrawableWidth / Viewport.WindowWidth,
        Pointer.second * Viewport.DrawableHeight / Viewport.WindowHeight};
  }
  RenderDelta = std::max(0.0, Now - LastRender);
  LastRender = Now;
  Frame = &Drawing;

  struct FrameBorrow {
    renderer::Frame *&Frame;

    ~FrameBorrow() { Frame = nullptr; }
  } Borrow{Frame};

  auto Failure = Client.render(RenderAPI);
  Frame = nullptr;
  if (Failure)
    return Failure;
  if (Quit)
    return Error::success();
  Drawing.UIOverlayStart = Drawing.Screen.commands().size();
  if (CustomWidgetsValid)
    require(Widgets->appendTo(Drawing.Screen));
  require(Dialogue->appendTo(Drawing.Screen));
  require(Menu->appendTo(Drawing.Screen));
  if (auto Failure = Renderer->present(Drawing))
    return Failure;
  ++FrameIndex;
  return Error::success();
}

Error Runtime::updateCapture() {
  if (!Window)
    return Error::success();
  const bool PromptActive =
      storyStatus().State == story::ExecutionState::Dialogue ||
      storyStatus().State == story::ExecutionState::Choice;
  const bool Capture = DesiredCapture && Display == DisplayState::Playing &&
                       !busy() && !PromptActive && Window->focused() &&
                       !Window->minimized() && (!Menu || !Menu->visible());
  if (Window->mouseCaptured() == Capture)
    return Error::success();
  if (auto OperationFailure = Window->setMouseCaptured(Capture))
    return OperationFailure;
  Platform->input().clearMouseDelta();
  if (Widgets)
    Widgets->cancelInteraction();
  return Error::success();
}

Error Runtime::pause() {
  if (Display != DisplayState::Playing || busy() || !Scenes->active())
    return makeError("tengine: no playing scene to pause");
  Display = DisplayState::Paused;
  Menu->show(menus::Screen::Pause);
  resetInput();
  return Error::success();
}

Error Runtime::resume() {
  if (!Scenes->active() || busy())
    return makeError("tengine: no resumable session");
  Display = DisplayState::Playing;
  Menu->hide();
  if (Dialogue->suspended())
    Dialogue->resume();
  resetInput();
  return Error::success();
}

Error Runtime::mainMenu() {
  if (auto OperationFailure = SceneAccess::clear(*Scenes))
    return OperationFailure;
  Pending.Entry.reset();
  Pending.Candidate.reset();
  Active = std::make_unique<Session>();
  if (auto OperationFailure = Active->Bank.restore(Defaults))
    return OperationFailure;
  Commands.clear();
  Reserved = false;
  FreshGame = Pending.ResetDialogue = RecoveredPrompt = false;
  Dialogue->clear();
  Prompt = TranscriptID = PromptEntry = 0;
  ChoiceResponse.reset();
  CustomWidgetsValid = false;
  Display = DisplayState::MainMenu;
  Menu->show(menus::Screen::Main);
  resetInput();
  return refreshSaves();
}

Error Runtime::load(const persistence::SaveSlot &Slot) {
  if (!Saves)
    return makeError("tengine: persistence is disabled");
  auto Saved = Saves->read(Slot);
  if (!Saved)
    return Saved.takeError();
  return startStory(Saved->metadata().Position.StoryID, &*Saved);
}

Error Runtime::save(const std::optional<persistence::SaveSlot> &Slot,
                    const std::string &Name) {
  if (!Saves || !checkpoint() || busy())
    return makeError("tengine: no available story checkpoint to save");
  if (Slot) {
    if (auto OperationFailure = Saves->write(*Slot, *checkpoint(), Name))
      return OperationFailure;
  } else {
    auto Created = Saves->create(*checkpoint(), Name);
    if (!Created)
      return Created.takeError();
  }
  return refreshSaves();
}

Error Runtime::continueSession() {
  if (Scenes->active())
    return resume();
  if (!Saves)
    return makeError("tengine: no saved session is available");
  auto Latest = Saves->latestCompatible();
  if (!Latest)
    return Latest.takeError();
  if (!*Latest)
    return makeError("tengine: no compatible save is available");
  return load((**Latest).Slot);
}

Error Runtime::refreshSaves() {
  if (!Menu || !Saves)
    return Error::success();
  auto Listed = Saves->list();
  if (!Listed)
    return Listed.takeError();
  std::vector<menus::SaveRow> Rows;
  for (const auto &SavedGame : *Listed) {
    menus::SaveRow Row;
    Row.SlotID = SavedGame.Slot.ID;
    Row.Status = SavedGame.Failure.toString();
    if (SavedGame.Metadata) {
      Row.Name = SavedGame.Metadata->Name;
      Row.ChapterName = SavedGame.Metadata->ChapterName;
      Row.CheckpointName = SavedGame.Metadata->NodeName;
      Row.SavedAtUnixSeconds = SavedGame.Metadata->SavedAtUnixSeconds;
    }
    Row.Availability =
        SavedGame.Availability == persistence::SaveAvailability::Compatible
            ? menus::SaveAvailability::Loadable
        : SavedGame.Availability == persistence::SaveAvailability::Incompatible
            ? menus::SaveAvailability::Incompatible
            : menus::SaveAvailability::Unreadable;
    Rows.push_back(std::move(Row));
  }
  return Menu->setSaves(Rows);
}

Error Runtime::menuCommand(const menus::Command &Command) {
  switch (Command.Type) {
  case menus::Action::NewGame: {
    if (busy())
      return makeError("tengine: session transition is busy");
    FreshGame = true;
    auto Failure = Client.newGame(RequestAPI);
    if (Failure || !Reserved)
      FreshGame = false;
    require(Failure);
    return Failure;
  }
  case menus::Action::Continue:
    return RequestAPI.requestContinue();
  case menus::Action::Resume:
    return resume();
  case menus::Action::SaveGame:
    return Command.SlotID ? save(persistence::SaveSlot{*Command.SlotID}, {})
                          : save({}, {});
  case menus::Action::LoadGame:
    if (!Command.SlotID)
      return makeError("tengine: select a save slot");
    return RequestAPI.requestLoad({*Command.SlotID});
  case menus::Action::OpenSettings:
    return Menu->setSettings(menuSettings());
  case menus::Action::ApplySettings: {
    auto Draft = settings::settingsFromMenu(*Settings, Command.Settings);
    if (!Draft)
      return Draft.takeError();
    if (auto OperationFailure = applySettings(*Draft, true))
      return OperationFailure;
    require(Menu->setSettings(menuSettings()));
    Menu->back();
    return Error::success();
  }
  case menus::Action::CancelSettings:
    return Error::success();
  case menus::Action::ReturnToMain:
    return mainMenu();
  case menus::Action::Quit:
    Quit = true;
    return Error::success();
  }
  return makeError("tengine: unknown menu command");
}

Expected<input::BindingProfile>
Runtime::configuredProfile(const settings::Values &Values) {
  auto Overrides = Settings->bindings(Values);
  if (!Overrides)
    return Overrides.takeError();
  auto Result = SimulationProfile.empty() ? Settings->registry().Defaults
                                          : SimulationProfile;
  for (const auto &Control : Settings->registry().Controls) {
    auto BindingEntry = std::find_if(
        Result.begin(), Result.end(), [&](const auto &BindingDefinition) {
          return BindingDefinition.Group == Control.Group &&
                 BindingDefinition.Name == Control.Binding;
        });
    if (BindingEntry == Result.end())
      return makeError("tengine: editable game binding is missing");
    auto GetSlot =
        [&](input::BindingDefinition &B) -> std::vector<input::Button> * {
      switch (Control.Slot) {
      case settings::BindingSlot::Action:
        return B.Kind == input::BindingKind::Action ? &B.Buttons : nullptr;
      case settings::BindingSlot::XNegative:
        return B.Kind == input::BindingKind::Axis ||
                       B.Kind == input::BindingKind::Axis2D
                   ? &B.X.Negative
                   : nullptr;
      case settings::BindingSlot::XPositive:
        return B.Kind == input::BindingKind::Axis ||
                       B.Kind == input::BindingKind::Axis2D
                   ? &B.X.Positive
                   : nullptr;
      case settings::BindingSlot::YNegative:
        return B.Kind == input::BindingKind::Axis2D ? &B.Y.Negative : nullptr;
      case settings::BindingSlot::YPositive:
        return B.Kind == input::BindingKind::Axis2D ? &B.Y.Positive : nullptr;
      }
      return nullptr;
    };
    auto *Buttons = GetSlot(*BindingEntry);
    if (!Buttons || Buttons->empty())
      return makeError("tengine: editable game binding slot is missing");
    Buttons->front() = Values.Bindings.at(Control.ID);
  }
  for (const auto &Look : Settings->registry().LookBindings) {
    auto BindingEntry = std::find_if(
        Result.begin(), Result.end(), [&](const auto &BindingDefinition) {
          return BindingDefinition.Group == Look.Group &&
                 BindingDefinition.Name == Look.Binding;
        });
    if (BindingEntry == Result.end() ||
        BindingEntry->Kind != input::BindingKind::MouseMovement)
      return makeError("tengine: game look binding is missing");
    BindingEntry->Mouse.Sensitivity *= Values.Sensitivity;
    BindingEntry->Mouse.InvertY = Values.InvertY;
  }
  for (const auto &Control : Settings->registry().Controls) {
    const auto Button = Values.Bindings.at(Control.ID);
    if (Settings->defaults().Bindings.at(Control.ID) == Button)
      continue;
    for (const auto &BindingDefinition : Result) {
      if (BindingDefinition.Group != Control.Group)
        continue;
      const std::pair<settings::BindingSlot, const std::vector<input::Button> *>
          Slots[] = {
              {settings::BindingSlot::Action, &BindingDefinition.Buttons},
              {settings::BindingSlot::XNegative, &BindingDefinition.X.Negative},
              {settings::BindingSlot::XPositive, &BindingDefinition.X.Positive},
              {settings::BindingSlot::YNegative, &BindingDefinition.Y.Negative},
              {settings::BindingSlot::YPositive,
               &BindingDefinition.Y.Positive}};
      for (const auto &[Slot, Buttons] : Slots) {
        if (BindingDefinition.Name == Control.Binding && Slot == Control.Slot)
          continue;
        if (std::find(Buttons->begin(), Buttons->end(), Button) !=
            Buttons->end())
          return makeError("tengine: button already assigned to " +
                           BindingDefinition.Name);
      }
    }
  }
  return Result;
}

Error Runtime::applySettings(const settings::Values &Values, bool Persist) {
  if (auto OperationFailure = Settings->validate(Values))
    return OperationFailure;
  auto Profile = configuredProfile(Values);
  if (!Profile)
    return Profile.takeError();
  input::ActionMap Next;
  if (auto OperationFailure = Next.importBindings(*Profile))
    return OperationFailure;
  const auto Group = SimulationGroup.empty() && !Profile->empty()
                         ? Profile->front().Group
                         : SimulationGroup;
  if (!Group.empty()) {
    if (auto OperationFailure = Next.setActiveGroup(Group))
      return OperationFailure;
  }

  // Keep previous settings so a failed apply can restore runtime state.
  auto Old = Settings->values();
  auto OldDisplay = Window->displayState();
  CustomWidgetsValid = false;
  auto Restore = [&]() -> Error {
    Error Failure;
    auto Record = [&](Error OperationFailure) {
      if (OperationFailure && !Failure)
        Failure = OperationFailure;
    };
    Record(Window->setDisplayState(OldDisplay));
    Record(Platform->audio().setMasterVolume(Old.MasterVolume));
    Record(Menu->setScale(Old.PresentationScale));
    Record(Dialogue->setScale(Old.PresentationScale));
    Record(Widgets->setScale(Old.PresentationScale));
    CustomWidgetsValid = false;
    return Failure;
  };
  auto Apply = [&]() -> Error {
    if (auto OperationFailure = Window->setDisplayState(
            {Values.Fullscreen, Values.Width, Values.Height}))
      return OperationFailure;
    if (auto OperationFailure =
            Platform->audio().setMasterVolume(Values.MasterVolume))
      return OperationFailure;
    if (auto OperationFailure = Menu->setScale(Values.PresentationScale))
      return OperationFailure;
    if (auto OperationFailure = Dialogue->setScale(Values.PresentationScale))
      return OperationFailure;
    if (auto OperationFailure = Widgets->setScale(Values.PresentationScale))
      return OperationFailure;
    if (Persist)
      return Settings->save(Values);
    return Error::success();
  };
  if (auto Failure = Apply()) {
    if (auto Rollback = Restore())
      throw std::runtime_error(Failure.toString() +
                               "; rollback failed: " + Rollback.toString());
    return Failure;
  }
  SimulationMap = std::move(Next);
  CustomWidgetsValid = false;
  resetInput();
  if (Persist)
    require(Menu->setSettings(menuSettings()));
  return Error::success();
}

std::vector<menus::Setting> Runtime::menuSettings() const {
  auto Result = settings::menuSettings(*Settings);
  if (Window)
    for (auto &Setting : Result)
      if (Setting.ID == "fullscreen")
        Setting.Value = menus::Toggle{Window->displayState().Fullscreen};
  return Result;
}
} // namespace tengine::application::detail

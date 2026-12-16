#include "Runtime.h"

#include <cmath>
#include <utility>

namespace tengine::application {
Requests::Requests(detail::Runtime &Owner) : Owner(Owner) {}

Requests::~Requests() = default;

Bindings::Bindings(detail::Runtime &Owner) : Owner(Owner) {}

Bindings::~Bindings() = default;

StoryBindings::StoryBindings(detail::Runtime &Owner) : Owner(Owner) {}

StoryBindings::~StoryBindings() = default;

AudioPlayback::AudioPlayback(detail::Runtime &Owner) : Owner(Owner) {}

AudioPlayback::~AudioPlayback() = default;

SetupContext::SetupContext(detail::Runtime &Owner) : Owner(Owner) {}

SetupContext::~SetupContext() = default;

SimulationContext::SimulationContext(detail::Runtime &Owner) : Owner(Owner) {}

SimulationContext::~SimulationContext() = default;

RenderContext::RenderContext(detail::Runtime &Owner) : Owner(Owner) {}

RenderContext::~RenderContext() = default;

PresentationContext::PresentationContext(detail::Runtime &Owner)
    : Owner(Owner) {}

PresentationContext::~PresentationContext() = default;

SceneContext::SceneContext(detail::Runtime &Owner) : Owner(Owner) {}

SceneContext::~SceneContext() = default;

StoryActionContext::StoryActionContext(detail::Runtime &Owner) : Owner(Owner) {}

StoryActionContext::~StoryActionContext() = default;

Error Game::initialize(SetupContext &) { return Error::success(); }

Error Game::newGame(Requests &Requests) { return Requests.requestStartStory(); }

Error Game::present(PresentationContext &) { return Error::success(); }

Error Game::render(RenderContext &) { return Error::success(); }

void Game::onSceneActivated(SceneContext &) {}

void Game::onSceneLoadFailed(const Error &) {}

void Game::shutdown() {}

const DisplayRules &displayRules(DisplayState State) {
  for (const auto &Rules : DisplayStates)
    if (Rules.State == State)
      return Rules;
  return DisplayStates[2];
}

Error Requests::requestScene(std::unique_ptr<scene::SceneDefinition> Definition,
                             std::optional<scene::TransitionOptions> Options) {
  auto &Application = Owner;
  if (!Definition)
    return Application.report(
        makeError("tengine: scene definition is required"));
  return Application.enqueue(
      detail::Runtime::SceneDefinitionCommand{std::move(Definition), Options});
}

Error Requests::requestScene(const std::string &ID,
                             std::optional<scene::TransitionOptions> Options) {
  auto &Application = Owner;
  if (!Application.SceneFactories.contains(ID))
    return Application.report(makeError("tengine: unknown scene: " + ID));
  return Application.enqueue(detail::Runtime::SceneIDCommand{ID, Options});
}

Error Requests::requestStartStory(const std::string &ID) {
  auto &Application = Owner;
  return Application.enqueue(detail::Runtime::StartStoryCommand{ID});
}

Error Requests::requestContinue() {
  auto &Application = Owner;
  return Application.enqueue(detail::Runtime::ContinueCommand{});
}

Error Requests::requestNewSave(const std::string &Name) {
  auto &Application = Owner;
  return Application.enqueue(detail::Runtime::SaveCommand{{}, Name});
}

Error Requests::requestSave(const persistence::SaveSlot &Slot,
                            const std::string &Name) {
  auto &Application = Owner;
  return Application.enqueue(detail::Runtime::SaveCommand{Slot, Name});
}

Error Requests::requestLoad(const persistence::SaveSlot &Slot) {
  auto &Application = Owner;
  return Application.enqueue(detail::Runtime::LoadCommand{Slot});
}

Error Requests::requestMenuCommand(
    const presentation::menus::Command &Command) {
  auto &Application = Owner;
  if (Command.Type == presentation::menus::Action::Quit) {
    Application.Quit = true;
    return Error::success();
  }
  return Application.enqueue(detail::Runtime::MenuCommand{Command});
}

Error Requests::requestPause() {
  auto &Application = Owner;
  return Application.enqueue(detail::Runtime::PauseCommand{});
}

Error Requests::requestResume() {
  auto &Application = Owner;
  return Application.enqueue(detail::Runtime::ResumeCommand{});
}

Error Requests::requestMainMenu() {
  auto &Application = Owner;
  return Application.enqueue(detail::Runtime::MainMenuCommand{});
}

Error Requests::requestSettings(const settings::Values &Draft) {
  auto &Application = Owner;
  if (auto Failure = Application.Settings->validate(Draft))
    return Application.report(Failure);
  return Application.enqueue(detail::Runtime::SettingsCommand{Draft});
}

Error Requests::requestMouseCapture(bool Captured) {
  auto &Application = Owner;
  return Application.enqueue(detail::Runtime::CaptureCommand{Captured});
}

void Requests::requestQuit() { Owner.Quit = true; }

const Error &Requests::lastError() const { return Owner.LastError; }

Error Bindings::setSimulationProfile(
    const platform::input::BindingProfile &Profile, const std::string &Group) {
  return Owner.setProfile(false, Profile, Group);
}

Error Bindings::setPresentationProfile(
    const platform::input::BindingProfile &Profile, const std::string &Group) {
  return Owner.setProfile(true, Profile, Group);
}

platform::input::BindingProfile Bindings::simulationProfile() const {
  return Owner.SimulationProfile;
}

platform::input::BindingProfile Bindings::presentationProfile() const {
  return Owner.PresentationProfile;
}

Error StoryBindings::registerScene(const std::string &ID,
                                   StorySceneFactory Factory) {
  return Owner.registerScene(ID, std::move(Factory));
}

Error StoryBindings::registerAction(const std::string &ID,
                                    StoryActionHandler Handler) {
  auto &Application = Owner;
  if (!Application.Starting || ID.empty() || !Handler ||
      Application.Actions.contains(ID))
    return makeError(
        "tengine: invalid, duplicate or late story action registration");
  Application.Actions.emplace(ID, std::move(Handler));
  return Error::success();
}

Error StoryBindings::registerStory(const std::string &ID,
                                   const assets::vfs::Path &Path) {
  auto &Application = Owner;
  if (!Application.Starting || ID.empty() || Path.empty() ||
      (Application.Stories.contains(ID) &&
       !Application.DefaultStories.contains(ID)))
    return makeError("tengine: invalid, duplicate or late story registration");
  Application.Stories.insert_or_assign(ID, Path);
  Application.DefaultStories.erase(ID);
  return Error::success();
}

Error StoryBindings::selectStory(const std::string &ID) {
  auto &Application = Owner;
  if (!Application.Starting || !Application.Stories.contains(ID))
    return makeError("tengine: unknown or late story selection");
  Application.SelectedStory = ID;
  return Error::success();
}

Expected<platform::audio::PlaybackHandle>
AudioPlayback::play(assets::AudioHandle Audio,
                    const platform::audio::PlaybackOptions &Options) {
  return Owner.Platform->audio().play(Audio, *Owner.Assets, Options);
}

Error AudioPlayback::pause(platform::audio::PlaybackHandle Playback) {
  return Owner.Platform->audio().pause(Playback);
}

Error AudioPlayback::resume(platform::audio::PlaybackHandle Playback) {
  return Owner.Platform->audio().resume(Playback);
}

Error AudioPlayback::stop(platform::audio::PlaybackHandle Playback) {
  return Owner.Platform->audio().stop(Playback);
}

Expected<platform::audio::PlaybackState>
AudioPlayback::state(platform::audio::PlaybackHandle Playback) const {
  return Owner.Platform->audio().state(Playback);
}

Error AudioPlayback::setListener(const platform::audio::Listener &State) {
  return Owner.Platform->audio().setListener(State);
}

Error AudioPlayback::setVolume(platform::audio::PlaybackHandle Playback,
                               float Volume) {
  return Owner.Platform->audio().setVolume(Playback, Volume);
}

Error AudioPlayback::setPitch(platform::audio::PlaybackHandle Playback,
                              float Pitch) {
  return Owner.Platform->audio().setPitch(Playback, Pitch);
}

Error AudioPlayback::setPosition(platform::audio::PlaybackHandle Playback,
                                 const math::Vector3 &Position) {
  return Owner.Platform->audio().setPosition(Playback, Position);
}

Bindings &SetupContext::bindings() { return Owner.BindingAPI; }

StoryBindings &SetupContext::storyBindings() { return Owner.StoryAPI; }

Error SetupContext::registerMapScene(const std::string &ID,
                                     const assets::vfs::Path &Path) {
  if (Path.empty())
    return makeError("tengine: map resource is required");
  return Owner.registerScene(ID, [Path](const persistence::BankSnapshot &) {
    return scene::SceneDefinition::fromHexMap(Path);
  });
}

Error SetupContext::setBankDefaults(const persistence::BankSnapshot &Defaults) {
  auto &Application = Owner;
  if (!Application.Starting)
    return makeError("tengine: bank defaults are initialization-only");
  if (auto Failure = Application.Active->Bank.restore(Defaults))
    return Failure;
  Application.Defaults = Defaults;
  return Error::success();
}

const settings::Store &SetupContext::settings() const {
  return *Owner.Settings;
}

Error SetupContext::preloadPersistent(const assets::AssetManifest &Resources) {
  if (!Owner.Starting)
    return makeError("tengine: persistent preloads are initialization-only");
  return Owner.Persistent->enqueue(Resources);
}

Requests &SetupContext::requests() { return Owner.RequestAPI; }

Error detail::Runtime::invoke(const story::ActionInvocation &Action) {
  auto ActionHandler = Actions.find(Action.ID);
  if (ActionHandler == Actions.end())
    return makeError("tengine: unknown story action: " + Action.ID);
  if (!Scenes->active())
    return makeError("tengine: story action needs an active scene");

  // Borrow runtime access for this callback; the context does not own services.
  StoryActionContext Context(*this);
  return ActionHandler->second(Context, Action);
}

const platform::input::InputSnapshot &SimulationContext::input() const {
  return Owner.SimulationInput;
}

const platform::input::ActionView &SimulationContext::actions() const {
  return Owner.SimulationActions;
}

scene::Scene &SimulationContext::scene() { return *Owner.Scenes->active(); }

persistence::Bank &SimulationContext::bank() { return Owner.Active->Bank; }

const persistence::Checkpoint *SimulationContext::checkpoint() const {
  return Owner.checkpoint();
}

const story::Status &SimulationContext::story() const {
  return Owner.storyStatus();
}

Error SimulationContext::publishStoryEvent(story::Event Event) {
  return Owner.publish(std::move(Event));
}

const physics::World &SimulationContext::physics() const {
  return Owner.Scenes->active()->physics();
}

const assets::AssetManager &SimulationContext::assets() const {
  return *Owner.Assets;
}

const assets::AssetScope &SimulationContext::sceneResources() const {
  return *Owner.Scenes->activeResources();
}

const assets::AssetScope &SimulationContext::persistentResources() const {
  return *Owner.Persistent;
}

AudioPlayback &SimulationContext::audio() { return Owner.AudioAPI; }

Requests &SimulationContext::requests() { return Owner.RequestAPI; }

double RenderContext::realDeltaTime() const { return Owner.RenderDelta; }

float RenderContext::interpolation() const {
  return Owner.Scheduler->currentPass().Interpolation;
}

DisplayState RenderContext::displayState() const { return Owner.Display; }

bool RenderContext::simulationPaused() const { return Owner.paused(); }

const platform::input::InputSnapshot &RenderContext::input() const {
  return Owner.UIInput;
}

const platform::input::ActionView &RenderContext::actions() const {
  return Owner.PresentationActions;
}

const scene::LoadingProgress &RenderContext::loading() const {
  return Owner.Scenes->loadingProgress();
}

const scene::Scene *RenderContext::scene() const {
  return Owner.Scenes->active();
}

const persistence::Bank &RenderContext::bank() const {
  return Owner.Active->Bank;
}

const persistence::Checkpoint *RenderContext::checkpoint() const {
  return Owner.checkpoint();
}

const persistence::SaveStore *RenderContext::saves() const {
  return Owner.Saves.get();
}

const story::Status &RenderContext::story() const {
  return Owner.storyStatus();
}

const assets::AssetManager &RenderContext::assets() const {
  return *Owner.Assets;
}

const assets::AssetScope &RenderContext::persistentResources() const {
  return *Owner.Persistent;
}

const settings::Store &RenderContext::settings() const {
  return *Owner.Settings;
}

const presentation::widgets::Viewport &RenderContext::viewport() const {
  return Owner.Viewport;
}

renderer::Draw2D &RenderContext::screen() { return Owner.Frame->Screen; }

renderer::Draw3D *RenderContext::extraWorldDrawing() {
  return displayRules(Owner.Display).DrawScene && Owner.Scenes->active()
             ? &Owner.Frame->World
             : nullptr;
}

Error RenderContext::setShaderCustom(std::array<float, 2> Values) {
  if (!Owner.Frame)
    return makeError("tengine: shader custom values require a render callback");
  if (!std::isfinite(Values[0]) || !std::isfinite(Values[1]))
    return makeError("tengine: shader custom values must be finite");
  Owner.Frame->ShaderEnvironment.Custom = Values;
  return Error::success();
}

const renderer::CelStyle &RenderContext::celStyle() const {
  return Owner.Frame ? Owner.Frame->Cel : Owner.ActiveCelStyle;
}

Error RenderContext::setCelStyle(const renderer::CelStyle &Style) {
  if (auto Failure = renderer::validate(Style))
    return Failure;
  Owner.ActiveCelStyle = Style;
  if (Owner.Frame)
    Owner.Frame->Cel = Style;
  return Error::success();
}

Error RenderContext::addPointLight(const renderer::PointLight &Light) {
  if (!Owner.Frame)
    return makeError("tengine: point lights require a render callback");
  if (auto Failure = renderer::validate(Light))
    return Failure;
  Owner.Frame->PointLights.push_back(Light);
  return Error::success();
}

Error RenderContext::addSpotLight(const renderer::SpotLight &Light) {
  if (!Owner.Frame)
    return makeError("tengine: spot lights require a render callback");
  if (auto Failure = renderer::validate(Light))
    return Failure;
  Owner.Frame->SpotLights.push_back(Light);
  return Error::success();
}

const renderer::Color &RenderContext::clearColor() const {
  return Owner.Frame ? Owner.Frame->ClearColor : Owner.ActiveClearColor;
}

Error RenderContext::setClearColor(const renderer::Color &Color) {
  for (float Value : Color)
    if (!std::isfinite(Value) || Value < 0 || Value > 1)
      return makeError("tengine: clear color components must be within [0,1]");
  Owner.ActiveClearColor = Color;
  if (Owner.Frame)
    Owner.Frame->ClearColor = Color;
  return Error::success();
}

const renderer::SkyStyle &RenderContext::sky() const {
  return Owner.Frame ? Owner.Frame->Sky : Owner.ActiveSky;
}

Error RenderContext::setSky(const renderer::SkyStyle &Sky) {
  if (auto Failure = renderer::validate(Sky))
    return Failure;
  Owner.ActiveSky = Sky;
  if (Owner.Frame)
    Owner.Frame->Sky = Sky;
  return Error::success();
}

const renderer::PostProcessStyle &RenderContext::postProcess() const {
  return Owner.Frame ? Owner.Frame->PostProcess : Owner.ActivePostProcess;
}

Error RenderContext::setPostProcess(const renderer::PostProcessStyle &Style) {
  if (auto Failure = renderer::validate(Style))
    return Failure;
  Owner.ActivePostProcess = Style;
  if (Owner.Frame)
    Owner.Frame->PostProcess = Style;
  return Error::success();
}

AudioPlayback &RenderContext::audio() { return Owner.AudioAPI; }

Requests &RenderContext::requests() { return Owner.RequestAPI; }

double PresentationContext::realDeltaTime() const { return Owner.PassDelta; }

DisplayState PresentationContext::displayState() const { return Owner.Display; }

bool PresentationContext::simulationPaused() const { return Owner.paused(); }

const platform::input::InputSnapshot &PresentationContext::input() const {
  return Owner.UIInput;
}

const platform::input::ActionView &PresentationContext::actions() const {
  return Owner.PresentationActions;
}

const presentation::widgets::Viewport &PresentationContext::viewport() const {
  return Owner.Viewport;
}

const scene::LoadingProgress &PresentationContext::loading() const {
  return Owner.Scenes->loadingProgress();
}

const scene::Scene *PresentationContext::scene() const {
  return Owner.Scenes->active();
}

const persistence::Bank &PresentationContext::bank() const {
  return Owner.Active->Bank;
}

const persistence::Checkpoint *PresentationContext::checkpoint() const {
  return Owner.checkpoint();
}

const persistence::SaveStore *PresentationContext::saves() const {
  return Owner.Saves.get();
}

const story::Status &PresentationContext::story() const {
  return Owner.storyStatus();
}

const settings::Store &PresentationContext::settings() const {
  return *Owner.Settings;
}

presentation::widgets::Context &PresentationContext::widgets() {
  return *Owner.Widgets;
}

AudioPlayback &PresentationContext::audio() { return Owner.AudioAPI; }

Requests &PresentationContext::requests() { return Owner.RequestAPI; }

scene::Scene &SceneContext::scene() { return *Owner.Scenes->active(); }

const persistence::Bank &SceneContext::bank() const {
  return Owner.Active->Bank;
}

const story::Status &SceneContext::story() const { return Owner.storyStatus(); }

const assets::AssetManager &SceneContext::assets() const {
  return *Owner.Assets;
}

const assets::AssetScope &SceneContext::sceneResources() const {
  return *Owner.Scenes->activeResources();
}

const assets::AssetScope &SceneContext::persistentResources() const {
  return *Owner.Persistent;
}

Requests &SceneContext::requests() { return Owner.RequestAPI; }

scene::Scene &StoryActionContext::scene() { return *Owner.Scenes->active(); }

persistence::Bank &StoryActionContext::bank() { return Owner.Active->Bank; }

Error StoryActionContext::publishStoryEvent(story::Event Event) {
  return Owner.publish(std::move(Event));
}

const assets::AssetManager &StoryActionContext::assets() const {
  return *Owner.Assets;
}

const assets::AssetScope &StoryActionContext::sceneResources() const {
  return *Owner.Scenes->activeResources();
}

const assets::AssetScope &StoryActionContext::persistentResources() const {
  return *Owner.Persistent;
}

AudioPlayback &StoryActionContext::audio() { return Owner.AudioAPI; }

Requests &StoryActionContext::requests() { return Owner.RequestAPI; }
} // namespace tengine::application

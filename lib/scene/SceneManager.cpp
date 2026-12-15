#include "SceneAccess.h"

#include <exception>
#include <utility>

namespace tengine::scene {

static bool valid(const TransitionOptions &Options) {
  return Options.Policy == TransitionPolicy::ReleaseBeforeLoad ||
         Options.Policy == TransitionPolicy::RetainUntilReady;
}

namespace {
class MapDefinition final : public SceneDefinition {
public:
  explicit MapDefinition(assets::vfs::Path Path) : Path(std::move(Path)) {}

  std::string name() const override { return Path.string(); }

  assets::vfs::Path mapResource() const override { return Path; }

  Expected<assets::AssetManifest> resources() const override {
    return assets::AssetManifest{};
  }

  Error initialize(Scene &, assets::AssetScope &) override {
    return Error::success();
  }

  void shutdown(Scene &) override {}

private:
  assets::vfs::Path Path;
};
} // namespace

Expected<std::unique_ptr<SceneDefinition>>
SceneDefinition::fromHexMap(const assets::vfs::Path &MapResource) {
  if (MapResource.empty())
    return makeError("tengine: scene definition needs a compiled map resource");
  return std::unique_ptr<SceneDefinition>(new MapDefinition(MapResource));
}

struct SceneManager::Impl {
  struct Bundle {
    std::unique_ptr<SceneDefinition> Definition;
    std::optional<assets::AssetScope> Resources;
    std::unique_ptr<Scene> World;
    std::optional<CompiledHexMap> Map;
    assets::AssetManifest Extra;
    bool InitializationStarted = false;
    bool Shutdown = false;
  };

  assets::AssetManager *Assets = nullptr;
  const assets::vfs::FileSystem *Content = nullptr;
  detail::LoadingHooks Hooks;
  TransitionOptions Options;
  TransitionOptions PendingOptions;
  LoadingProgress Progress;
  std::unique_ptr<Bundle> Active;
  std::unique_ptr<Bundle> Pending;
  bool CandidateReady = false;

  Error retire(std::unique_ptr<Bundle> &Value) {
    if (!Value)
      return Error::success();
    if (Value->World && Value->InitializationStarted && !Value->Shutdown) {
      Value->Shutdown = true;
      Value->Definition->shutdown(*Value->World);
    }

    // Retire audio and GPU resources before destroying the scene scope.
    if (Value->Resources)
      if (auto Failure = Hooks.Retire(Value->Resources->id()))
        return Failure;
    Value.reset();
    return Error::success();
  }

  Error fail(Error Failure) {
    if (auto Cleanup = retire(Pending))
      Failure =
          makeError(Failure.toString() +
                    "; candidate retirement failed: " + Cleanup.toString());
    Progress.Stage = LoadingStage::Failed;
    Progress.Failure = Failure;
    return Failure;
  }

  Error clear() {
    if (auto Failure = retire(Pending)) {
      Progress.Stage = LoadingStage::Failed;
      Progress.Failure = Failure;
      return Failure;
    }
    if (auto Failure = retire(Active)) {
      Progress.Stage = LoadingStage::Failed;
      Progress.Failure = Failure;
      return Failure;
    }
    Progress = {};
    return Error::success();
  }
};

SceneManager::SceneManager(std::unique_ptr<Impl> State)
    : State(std::move(State)) {}

SceneManager::~SceneManager() {
  try {
    State->clear();
  } catch (...) {
  }
}

void SceneManager::setTransitionOptions(const TransitionOptions &Options) {
  if (valid(Options))
    State->Options = Options;
}

const TransitionOptions &SceneManager::transitionOptions() const {
  return State->Options;
}

bool SceneManager::loading() const {
  return State->Progress.Stage != LoadingStage::Idle &&
         State->Progress.Stage != LoadingStage::Ready &&
         State->Progress.Stage != LoadingStage::Failed;
}

const LoadingProgress &SceneManager::loadingProgress() const {
  return State->Progress;
}

Scene *SceneManager::active() {
  return State->Active ? State->Active->World.get() : nullptr;
}

const Scene *SceneManager::active() const {
  return State->Active ? State->Active->World.get() : nullptr;
}

std::optional<SceneID> SceneManager::activeID() const {
  return active() ? std::optional<SceneID>{active()->id()}
                  : std::optional<SceneID>{};
}

assets::AssetScope *SceneManager::activeResources() {
  return State->Active && State->Active->Resources ? &*State->Active->Resources
                                                   : nullptr;
}

namespace detail {
Expected<std::unique_ptr<SceneManager>> SceneAccess::createManager(
    assets::AssetManager &Assets, const assets::vfs::FileSystem &Content,
    LoadingHooks Hooks, const TransitionOptions &Options) {
  if (!Hooks.Upload || !Hooks.Retire || !valid(Options))
    return makeError(
        "tengine: scene manager requires upload/retirement hooks and valid options");
  auto State = std::make_unique<SceneManager::Impl>();
  State->Assets = &Assets;
  State->Content = &Content;
  State->Hooks = std::move(Hooks);
  State->Options = Options;
  return std::unique_ptr<SceneManager>(new SceneManager(std::move(State)));
}

Error SceneAccess::request(SceneManager &Manager,
                           std::unique_ptr<SceneDefinition> Definition,
                           const assets::AssetManifest &ExtraResources,
                           std::optional<TransitionOptions> Options) {
  auto &State = *Manager.State;
  if (!Definition || Definition->mapResource().empty() ||
      !valid(Options.value_or(State.Options)))
    return makeError("tengine: invalid scene transition request");
  if (Manager.loading())
    return makeError("tengine: a scene transition is already in progress");
  if (auto Failure = State.retire(State.Pending))
    return State.fail(Failure);
  if (State.Active && State.Active->Shutdown)
    if (auto Failure = State.retire(State.Active))
      return State.fail(Failure);

  // Keep the candidate separate until loading and GPU preparation succeed.
  State.Pending = std::make_unique<SceneManager::Impl::Bundle>();
  State.CandidateReady = false;
  State.Pending->Definition = std::move(Definition);
  State.Pending->Extra = ExtraResources;
  State.PendingOptions = Options.value_or(State.Options);
  State.Progress = {};
  State.Progress.SceneName = State.Pending->Definition->name();
  State.Progress.Stage =
      State.PendingOptions.Policy == TransitionPolicy::ReleaseBeforeLoad
          ? LoadingStage::Releasing
          : LoadingStage::ReadingMap;
  return Error::success();
}

Error SceneAccess::advance(SceneManager &Manager) {
  auto &State = *Manager.State;
  if (State.CandidateReady)
    return Error::success();
  if (State.Progress.Stage == LoadingStage::Failed)
    return State.Progress.Failure;
  if (!Manager.loading())
    return Error::success();
  if (!State.Pending)
    return State.fail(makeError("tengine: scene loading has no candidate"));

  auto &Pending = *State.Pending;
  switch (State.Progress.Stage) {
  case LoadingStage::Releasing:
    if (auto Failure = State.retire(State.Active))
      return State.fail(Failure);
    State.Progress.Stage = LoadingStage::ReadingMap;
    break;
  case LoadingStage::ReadingMap: {
    auto Map = loadHexMap(*State.Content, Pending.Definition->mapResource());
    if (!Map)
      return State.fail(Map.takeError());
    auto Extra = Pending.Definition->resources();
    if (!Extra)
      return State.fail(Extra.takeError());
    auto Resources = State.Assets->createScope();
    if (!Resources)
      return State.fail(Resources.takeError());
    Pending.Resources.emplace(std::move(*Resources));

    // Preload map, scene, and story resources into the same scene scope.
    auto Manifest = Map->Resources;
    Manifest.Resources.insert(Manifest.Resources.end(),
                              Extra->Resources.begin(), Extra->Resources.end());
    Manifest.Resources.insert(Manifest.Resources.end(),
                              Pending.Extra.Resources.begin(),
                              Pending.Extra.Resources.end());
    if (auto Failure = Pending.Resources->enqueue(Manifest))
      return State.fail(Failure);
    Pending.Map.emplace(std::move(*Map));
    State.Progress.Stage = LoadingStage::Preloading;
    break;
  }
  case LoadingStage::Preloading: {
    auto Progress = Pending.Resources->preloadNext();
    if (!Progress)
      return State.fail(Progress.takeError());
    State.Progress.Resources = *Progress;
    if (Progress->Complete)
      State.Progress.Stage = LoadingStage::Initializing;
    break;
  }
  case LoadingStage::Initializing: {
    auto World = Scene::create(std::move(*Pending.Map), *Pending.Resources,
                               *State.Assets);
    Pending.Map.reset();
    if (!World)
      return State.fail(World.takeError());
    Pending.World = std::move(*World);
    Pending.InitializationStarted = true;
    if (auto Failure =
            Pending.Definition->initialize(*Pending.World, *Pending.Resources))
      return State.fail(Failure);
    if (!Pending.Resources->ready())
      return State.fail(
          makeError("tengine: scene initialization left resources pending"));
    if (!Pending.World->hasActiveCamera())
      return State.fail(
          makeError("tengine: scene activation requires an active camera"));
    auto Camera = Pending.World->cameraMatrices(1, 1);
    if (!Camera)
      return State.fail(Camera.takeError());
    resetInterpolation(*Pending.World);
    State.Progress.Stage = LoadingStage::Uploading;
    break;
  }
  case LoadingStage::Uploading: {
    auto Progress = State.Hooks.Upload(*Pending.World, *Pending.Resources);
    if (!Progress)
      return State.fail(Progress.takeError());
    State.Progress.Resources = *Progress;
    if (Progress->Complete) {
      State.CandidateReady = true;
    }
    break;
  }
  default:
    return State.fail(makeError("tengine: invalid scene loading stage"));
  }
  return Error::success();
}

bool SceneAccess::ready(const SceneManager &Manager) {
  return Manager.State->CandidateReady;
}

Error SceneAccess::commit(SceneManager &Manager) {
  auto &SceneState = *Manager.State;
  if (!SceneState.CandidateReady || !SceneState.Pending)
    return makeError("tengine: scene candidate is not ready");
  if (auto Failure = SceneState.retire(SceneState.Active))
    return Failure;
  SceneState.Active = std::move(SceneState.Pending);
  SceneState.CandidateReady = false;
  SceneState.Progress.Stage = LoadingStage::Ready;
  return Error::success();
}

Error SceneAccess::cancel(SceneManager &Manager) {
  auto &SceneState = *Manager.State;
  if (auto Failure = SceneState.retire(SceneState.Pending))
    return Failure;
  SceneState.CandidateReady = false;
  SceneState.Progress = {};
  return Error::success();
}

void SceneAccess::abandon(SceneManager &Manager) {
  Manager.State->Hooks.Retire = [](assets::ScopeID) {
    return Error::success();
  };
  Manager.State->clear();
}

Error SceneAccess::clear(SceneManager &Manager) {
  Manager.State->CandidateReady = false;
  return Manager.State->clear();
}
} // namespace detail
} // namespace tengine::scene

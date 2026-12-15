#include "tengine/Assets/AssetManager.h"

#include "AssetInternals.h"
#include "tengine/Math/Normals.h"

#include <algorithm>
#include <array>
#include <atomic>
#include <bit>
#include <cmath>
#include <iterator>
#include <limits>
#include <map>
#include <set>
#include <tuple>
#include <type_traits>
#include <utility>

namespace tengine::assets {

static uint64_t allocateIdentity() {
  static std::atomic<uint64_t> Next{0};
  auto Current = Next.load();
  while (Current != std::numeric_limits<uint64_t>::max())
    if (Next.compare_exchange_weak(Current, Current + 1))
      return Current + 1;
  return 0;
}

static Error validateSampling(const TextureOptions &Options) {
  auto Filter = [](TextureFilter Value) {
    return Value == TextureFilter::Nearest || Value == TextureFilter::Linear;
  };
  auto Wrap = [](TextureWrap Value) {
    return Value == TextureWrap::Repeat || Value == TextureWrap::ClampToEdge ||
           Value == TextureWrap::MirroredRepeat;
  };
  if (!Filter(Options.Minification) || !Filter(Options.Magnification) ||
      !Wrap(Options.U) || !Wrap(Options.V))
    return makeError("tengine: invalid texture sampling options");
  return Error::success();
}

namespace {
using RequestKey = std::tuple<size_t, std::string, std::array<uint32_t, 4>>;
} // namespace

static Expected<RequestKey> requestKey(const AssetRequest &Request) {
  RequestKey Key{Request.index(), {}, {}};
  auto &Name = std::get<1>(Key);
  auto &Options = std::get<2>(Key);
  auto Failure = std::visit(
      [&](const auto &Value) -> Error {
        using T = std::decay_t<decltype(Value)>;
        if constexpr (std::is_same_v<T, DefaultFontRequest>) {
          if (Value.Face != BuiltinFontFace::LexendRegular &&
              Value.Face != BuiltinFontFace::LexendSemibold)
            return makeError("tengine: unknown built-in font face");
          Name = std::to_string(static_cast<unsigned>(Value.Face));
        } else {
          if (Value.Path.empty())
            return makeError("tengine: asset requests require a content path");
          Name = Value.Path.string();
        }
        if constexpr (std::is_same_v<T, TextureRequest>) {
          if (auto Invalid = validateSampling(Value.Options))
            return Invalid;
          Options = {static_cast<uint32_t>(Value.Options.Minification),
                     static_cast<uint32_t>(Value.Options.Magnification),
                     static_cast<uint32_t>(Value.Options.U),
                     static_cast<uint32_t>(Value.Options.V)};
        } else if constexpr (std::is_same_v<T, FontRequest> ||
                             std::is_same_v<T, DefaultFontRequest>) {
          if (!std::isfinite(Value.Options.RasterSize) ||
              Value.Options.RasterSize <= 0)
            return makeError(
                "tengine: font raster size must be finite and positive");
          Options[0] = std::bit_cast<uint32_t>(Value.Options.RasterSize);
          Options[1] = Value.Options.Smooth;
        } else if constexpr (std::is_same_v<T, ShaderRequest>) {
          if (Value.Stage != ShaderStage::Vertex &&
              Value.Stage != ShaderStage::Fragment)
            return makeError("tengine: unknown shader stage");
          Options[0] = static_cast<uint32_t>(Value.Stage);
        }
        return Error::success();
      },
      Request);
  if (Failure)
    return Failure;
  return Key;
}

namespace {
template <typename T> struct Slot {
  uint32_t Generation = 1;
  std::shared_ptr<const T> Data;
};

struct QueuedRequest {
  AssetRequest Request;
  RequestKey Key;
  bool Complete = false;
};

struct ScopeStorage {
  ScopeID ID;
  bool Active = true;
  std::tuple<std::vector<Slot<ImageData>>, std::vector<Slot<MeshData>>,
             std::vector<Slot<ModelData>>, std::vector<Slot<TextureData>>,
             std::vector<Slot<FontData>>, std::vector<Slot<AudioData>>,
             std::vector<Slot<ShaderData>>, std::vector<Slot<SpriteData>>>
      Resources;
  std::map<RequestKey, detail::LoadedAsset> Cache;
  std::vector<QueuedRequest> Queue;
  Error Failure;

  template <typename T> auto &slots() {
    return std::get<std::vector<Slot<T>>>(Resources);
  }

  LoadProgress progress() const {
    const auto Completed = static_cast<uint64_t>(std::count_if(
        Queue.begin(), Queue.end(),
        [](const QueuedRequest &Entry) { return Entry.Complete; }));
    const auto Total = static_cast<uint64_t>(Queue.size());
    return {Completed, Total, !Failure && Completed == Total};
  }

  void release() {
    Active = false;
    Cache.clear();
    Queue.clear();
    std::apply([](auto &...Slots) { (Slots.clear(), ...); }, Resources);
  }
};
} // namespace

namespace detail {
struct Registry {
  uint64_t ID = 0;
  const vfs::FileSystem *Content = nullptr;
  const AssetManager *Facade = nullptr;
  std::map<uint64_t, std::shared_ptr<ScopeStorage>> Scopes;
};
} // namespace detail

struct AssetManager::Impl {
  std::shared_ptr<detail::Registry> Registry;
};

struct AssetScope::Impl {
  std::weak_ptr<detail::Registry> Owner;
  std::shared_ptr<ScopeStorage> Storage;

  ~Impl() {
    if (Storage) {
      Storage->release();
      if (auto Registry = Owner.lock())
        Registry->Scopes.erase(Storage->ID.Value);
    }
  }
};

namespace detail {
Expected<std::shared_ptr<Registry>>
AssetAccess::owner(const AssetScope &Scope) {
  if (!Scope.State || !Scope.State->Storage->Active)
    return makeError("tengine: asset scope is no longer active");
  auto Owner = Scope.State->Owner.lock();
  if (!Owner || !Owner->Facade ||
      !Owner->Scopes.contains(Scope.State->Storage->ID.Value))
    return makeError("tengine: asset manager is no longer active");
  return Owner;
}

Expected<std::vector<RenderAsset>>
AssetAccess::renderResources(const AssetManager &Manager,
                             const AssetScope &Scope) {
  auto Registry = owner(Scope);
  if (!Registry)
    return Registry.takeError();
  if (*Registry != Manager.State->Registry || !Scope.ready())
    return makeError(
        "tengine: GPU preparation requires a ready scope owned by this manager");
  std::vector<RenderAsset> Result;
  auto Collect = [&]<typename T>() {
    const auto &Slots = Scope.State->Storage->slots<T>();
    for (size_t I = 0; I < Slots.size(); ++I) {
      if (!Slots[I].Data)
        continue;
      Handle<T> Value;
      Value.Owner = (*Registry)->ID;
      Value.Scope = Scope.id();
      Value.Index = static_cast<uint32_t>(I);
      Value.Generation = Slots[I].Generation;
      Result.emplace_back(Value);
    }
  };
  Collect.template operator()<ImageData>();
  Collect.template operator()<MeshData>();
  Collect.template operator()<TextureData>();
  Collect.template operator()<ShaderData>();
  return Result;
}

template <typename T>
Expected<std::shared_ptr<const T>>
AssetAccess::fetch(const std::shared_ptr<Registry> &Owner, Handle<T> Handle) {
  if (!Handle || Handle.Owner != Owner->ID)
    return makeError("tengine: invalid or foreign asset handle");

  // Validate the scope and slot before returning shared resource data.
  auto Scope = Owner->Scopes.find(Handle.Scope.Value);
  if (Scope == Owner->Scopes.end() || !Scope->second->Active)
    return makeError("tengine: asset handle belongs to an inactive scope");
  const auto &Slots = Scope->second->template slots<T>();
  if (Handle.Index >= Slots.size() ||
      Slots[Handle.Index].Generation != Handle.Generation ||
      !Slots[Handle.Index].Data)
    return makeError("tengine: stale asset handle");
  return Slots[Handle.Index].Data;
}

template <typename T>
Expected<std::shared_ptr<const T>>
AssetAccess::fetch(const AssetManager &Manager, Handle<T> Handle) {
  return fetch(Manager.State->Registry, Handle);
}

template <typename T>
Expected<Handle<T>> AssetAccess::insert(AssetScope &Scope, T Data) {
  auto Owner = owner(Scope);
  if (!Owner)
    return Owner.takeError();
  auto &Slots = Scope.State->Storage->slots<T>();
  if (Slots.size() >= std::numeric_limits<uint32_t>::max())
    return makeError("tengine: asset slot capacity exhausted");
  Handle<T> Result;
  Result.Owner = (*Owner)->ID;
  Result.Scope = Scope.State->Storage->ID;
  Result.Index = static_cast<uint32_t>(Slots.size());
  Result.Generation = 1;
  Slots.push_back({1, std::make_shared<const T>(std::move(Data))});
  return Result;
}

Expected<const vfs::FileSystem *>
AssetAccess::content(const AssetScope &Scope) {
  auto Owner = owner(Scope);
  if (!Owner)
    return Owner.takeError();
  return static_cast<const vfs::FileSystem *>((*Owner)->Content);
}

Expected<LoadedAsset> AssetAccess::find(const AssetScope &Scope,
                                        const AssetRequest &Request) {
  auto Owner = owner(Scope);
  if (!Owner)
    return Owner.takeError();
  auto Key = requestKey(Request);
  if (!Key)
    return Key.takeError();
  const auto &Cache = Scope.State->Storage->Cache;
  auto Found = Cache.find(*Key);
  if (Found == Cache.end())
    return makeError(
        "tengine: requested asset has not been preloaded in this scope");
  return Found->second;
}

Error AssetAccess::remember(AssetScope &Scope, const AssetRequest &Request,
                            const LoadedAsset &Asset) {
  auto Owner = owner(Scope);
  if (!Owner)
    return Owner.takeError();
  auto Key = requestKey(Request);
  if (!Key)
    return Key.takeError();
  constexpr std::array<size_t, 8> Types{0, 1, 2, 3, 3, 4, 5, 6};
  static_assert(Types.size() == std::variant_size_v<AssetRequest>);
  if (Asset.index() != Types[Request.index()])
    return makeError("tengine: loader returned an asset of the wrong type");
  auto Failure = std::visit(
      [&](const auto Handle) -> Error {
        if (Handle.scope() != Scope.id())
          return makeError(
              "tengine: cached asset must belong to its owning scope");
        auto Resource = fetch(*Owner, Handle);
        return Resource ? Error::success() : Resource.takeError();
      },
      Asset);
  if (Failure)
    return Failure;
  auto &Cache = Scope.State->Storage->Cache;
  auto Found = Cache.find(*Key);
  if (Found != Cache.end()) {
    if (Found->second != Asset)
      return makeError("tengine: an existing cached asset cannot be replaced");
  } else {
    Cache.emplace(std::move(*Key), Asset);
  }
  return Error::success();
}

Expected<FontHandle> AssetAccess::createFont(AssetScope &Scope, FontData Font) {
  auto Owner = owner(Scope);
  if (!Owner)
    return Owner.takeError();
  if (auto Failure = validateFontData(Font))
    return Failure;
  if (!std::isfinite(Font.Ascent) || !std::isfinite(Font.LineHeight) ||
      Font.LineHeight <= 0 || Font.Atlas.scope() != Scope.id())
    return makeError("tengine: invalid font metrics or atlas ownership");
  auto Atlas = fetch(*Owner, Font.Atlas);
  if (!Atlas)
    return Atlas.takeError();
  return insert(Scope, std::move(Font));
}

Expected<AudioHandle> AssetAccess::createAudio(AssetScope &Scope,
                                               AudioData Audio) {
  if (auto Failure = validate(Audio))
    return Failure;
  return insert(Scope, std::move(Audio));
}

Expected<ShaderHandle> AssetAccess::createShader(AssetScope &Scope,
                                                 ShaderData Shader) {
  if (auto Failure = validate(Shader))
    return Failure;
  return insert(Scope, std::move(Shader));
}
} // namespace detail

Expected<std::unique_ptr<AssetManager>>
AssetManager::create(vfs::FileSystem &Content) {
  return detail::AssetAccess::createReadOnly(Content);
}

Expected<std::unique_ptr<AssetManager>>
detail::AssetAccess::createReadOnly(const vfs::FileSystem &Content) {
  const auto ID = allocateIdentity();
  if (!ID)
    return makeError("tengine: asset identity capacity exhausted");
  auto State = std::make_unique<AssetManager::Impl>();
  State->Registry = std::make_shared<detail::Registry>();
  State->Registry->ID = ID;
  State->Registry->Content = &Content;
  return std::unique_ptr<AssetManager>(new AssetManager(std::move(State)));
}

AssetManager::AssetManager(std::unique_ptr<Impl> State)
    : State(std::move(State)) {
  this->State->Registry->Facade = this;
}

AssetManager::~AssetManager() {
  State->Registry->Facade = nullptr;
  for (auto &[ID, Scope] : State->Registry->Scopes)
    Scope->release();
  State->Registry->Scopes.clear();
}

Expected<AssetScope> AssetManager::createScope() {
  const auto ID = allocateIdentity();
  if (!ID)
    return makeError("tengine: asset scope identity capacity exhausted");
  auto Scope = std::make_shared<ScopeStorage>();
  Scope->ID.Value = ID;
  auto ScopeState = std::make_unique<AssetScope::Impl>();
  ScopeState->Owner = State->Registry;
  ScopeState->Storage = Scope;
  State->Registry->Scopes.emplace(ID, std::move(Scope));
  return AssetScope(std::move(ScopeState));
}

Expected<std::shared_ptr<const ImageData>>
AssetManager::image(ImageHandle Handle) const {
  return detail::AssetAccess::fetch(*this, Handle);
}

Expected<std::shared_ptr<const MeshData>>
AssetManager::mesh(MeshHandle Handle) const {
  return detail::AssetAccess::fetch(*this, Handle);
}

Expected<std::shared_ptr<const ModelData>>
AssetManager::model(ModelHandle Handle) const {
  return detail::AssetAccess::fetch(*this, Handle);
}

Expected<std::shared_ptr<const TextureData>>
AssetManager::texture(TextureHandle Handle) const {
  return detail::AssetAccess::fetch(*this, Handle);
}

Expected<std::shared_ptr<const FontData>>
AssetManager::font(FontHandle Handle) const {
  return detail::AssetAccess::fetch(*this, Handle);
}

Expected<std::shared_ptr<const AudioData>>
AssetManager::audio(AudioHandle Handle) const {
  return detail::AssetAccess::fetch(*this, Handle);
}

Expected<std::shared_ptr<const ShaderData>>
AssetManager::shader(ShaderHandle Handle) const {
  return detail::AssetAccess::fetch(*this, Handle);
}

Expected<std::shared_ptr<const SpriteData>>
AssetManager::sprite(SpriteHandle Handle) const {
  return detail::AssetAccess::fetch(*this, Handle);
}

bool AssetManager::contains(ScopeID Scope) const {
  return State->Registry->Scopes.contains(Scope.Value);
}

AssetScope::AssetScope(std::unique_ptr<Impl> State) : State(std::move(State)) {}

AssetScope::~AssetScope() = default;
AssetScope::AssetScope(AssetScope &&) noexcept = default;
AssetScope &AssetScope::operator=(AssetScope &&) noexcept = default;

ScopeID AssetScope::id() const {
  return State ? State->Storage->ID : ScopeID{};
}

bool AssetScope::ready() const {
  return State && !State->Owner.expired() && State->Storage->Active &&
         State->Storage->progress().Complete;
}

Error AssetScope::enqueue(const AssetManifest &Manifest) {
  auto Content = detail::AssetAccess::content(*this);
  if (!Content)
    return Content.takeError();
  auto &Storage = *State->Storage;
  if (Storage.Failure)
    return Storage.Failure;

  // Validate new requests before adding them to the queue.
  std::set<RequestKey> Seen;
  for (const auto &Entry : Storage.Queue)
    Seen.insert(Entry.Key);
  std::vector<QueuedRequest> Added;
  for (const auto &Request : Manifest.Resources) {
    auto Key = requestKey(Request);
    if (!Key)
      return Key.takeError();
    if (Seen.insert(*Key).second)
      Added.push_back({Request, *Key, Storage.Cache.contains(*Key)});
  }
  Storage.Queue.insert(Storage.Queue.end(),
                       std::make_move_iterator(Added.begin()),
                       std::make_move_iterator(Added.end()));
  return Error::success();
}

Expected<LoadProgress> AssetScope::preloadNext() {
  auto Content = detail::AssetAccess::content(*this);
  if (!Content)
    return Content.takeError();
  auto &Storage = *State->Storage;
  if (Storage.Failure)
    return Storage.Failure;

  // Complete one request per call; dependencies may load synchronously.
  for (size_t I = 0; I < Storage.Queue.size(); ++I) {
    if (Storage.Queue[I].Complete)
      continue;
    const auto Request = Storage.Queue[I].Request;
    const auto Key = Storage.Queue[I].Key;
    if (!Storage.Cache.contains(Key)) {
      auto Loaded = detail::loadAsset(*this, Request);
      if (!Loaded) {
        Storage.Failure = Loaded.takeError();
        return Storage.Failure;
      }
      if (auto Failure =
              detail::AssetAccess::remember(*this, Request, *Loaded)) {
        Storage.Failure = Failure;
        return Failure;
      }
    }
    Storage.Queue[I].Complete = true;
    break;
  }
  return Storage.progress();
}

Expected<ImageHandle> AssetScope::image(const vfs::Path &Path) const {
  auto Found = detail::AssetAccess::find(*this, ImageRequest{Path});
  if (!Found)
    return Found.takeError();
  return std::get<ImageHandle>(*Found);
}

Expected<ModelHandle> AssetScope::model(const vfs::Path &Path) const {
  auto Found = detail::AssetAccess::find(*this, ModelRequest{Path});
  if (!Found)
    return Found.takeError();
  return std::get<ModelHandle>(*Found);
}

Expected<TextureHandle>
AssetScope::texture(const vfs::Path &Path,
                    const TextureOptions &Options) const {
  auto Found = detail::AssetAccess::find(*this, TextureRequest{Path, Options});
  if (!Found)
    return Found.takeError();
  return std::get<TextureHandle>(*Found);
}

Expected<FontHandle> AssetScope::font(const vfs::Path &Path,
                                      const FontOptions &Options) const {
  auto Found = detail::AssetAccess::find(*this, FontRequest{Path, Options});
  if (!Found)
    return Found.takeError();
  return std::get<FontHandle>(*Found);
}

Expected<FontHandle> AssetScope::defaultFont(BuiltinFontFace Face,
                                             const FontOptions &Options) const {
  auto Found =
      detail::AssetAccess::find(*this, DefaultFontRequest{Face, Options});
  if (!Found)
    return Found.takeError();
  return std::get<FontHandle>(*Found);
}

Expected<AudioHandle> AssetScope::audio(const vfs::Path &Path) const {
  auto Found = detail::AssetAccess::find(*this, AudioRequest{Path});
  if (!Found)
    return Found.takeError();
  return std::get<AudioHandle>(*Found);
}

Expected<ShaderHandle> AssetScope::shader(const vfs::Path &Path,
                                          ShaderStage Stage) const {
  auto Found = detail::AssetAccess::find(*this, ShaderRequest{Path, Stage});
  if (!Found)
    return Found.takeError();
  return std::get<ShaderHandle>(*Found);
}

Expected<SpriteHandle> AssetScope::sprite(const vfs::Path &Path) const {
  auto Found = detail::AssetAccess::find(*this, SpriteRequest{Path});
  if (!Found)
    return Found.takeError();
  return std::get<SpriteHandle>(*Found);
}

Expected<ImageHandle> AssetScope::createImage(ImageData Image) {
  if (auto Failure = validate(Image))
    return Failure;
  return detail::AssetAccess::insert(*this, std::move(Image));
}

Expected<MeshHandle> AssetScope::createMesh(MeshData Mesh) {
  if (auto Failure = math::prepareNormals(Mesh.Vertices, Mesh.Indices))
    return Failure;
  if (auto Failure = validate(Mesh))
    return Failure;
  return detail::AssetAccess::insert(*this, std::move(Mesh));
}

Expected<TextureHandle> AssetScope::createTexture(TextureData Texture) {
  if (auto Failure = validateSampling(Texture.Sampling))
    return Failure;
  if (Texture.Image.scope() != id())
    return makeError("tengine: texture image must belong to its owning scope");
  auto Owner = detail::AssetAccess::content(*this);
  if (!Owner)
    return Owner.takeError();
  auto Registry = State->Owner.lock();
  auto Image = Registry->Facade->image(Texture.Image);
  if (!Image)
    return Image.takeError();
  return detail::AssetAccess::insert(*this, std::move(Texture));
}

Expected<ModelHandle> AssetScope::createModel(ModelData Model) {
  auto Content = detail::AssetAccess::content(*this);
  if (!Content)
    return Content.takeError();
  const auto Registry = State->Owner.lock();
  if (Model.Parts.empty())
    return makeError("tengine: model requires at least one part");
  for (const auto &Part : Model.Parts) {
    if (Part.Mesh.scope() != id() || !math::isFinite(Part.Placement) ||
        !std::all_of(Part.Surface.Tint.begin(), Part.Surface.Tint.end(),
                     [](float Value) { return std::isfinite(Value); }))
      return makeError("tengine: invalid model part or mesh ownership");
    auto Mesh = Registry->Facade->mesh(Part.Mesh);
    if (!Mesh)
      return Mesh.takeError();
    if (Part.Surface.Texture) {
      if (Part.Surface.Texture.scope() != id())
        return makeError(
            "tengine: model texture must belong to its owning scope");
      auto Texture = Registry->Facade->texture(Part.Surface.Texture);
      if (!Texture)
        return Texture.takeError();
    }
  }
  return detail::AssetAccess::insert(*this, std::move(Model));
}

Expected<SpriteHandle> AssetScope::createSprite(SpriteData Sprite) {
  auto Content = detail::AssetAccess::content(*this);
  if (!Content)
    return Content.takeError();
  const auto Registry = State->Owner.lock();
  for (const auto &Frame : Sprite.Frames)
    for (const auto &View : Frame.Views) {
      if (View.Texture.scope() != id())
        return makeError(
            "tengine: sprite texture must belong to its owning scope");
      auto Texture = Registry->Facade->texture(View.Texture);
      if (!Texture)
        return Texture.takeError();
    }
  if (auto Failure = validate(Sprite, *Registry->Facade, id()))
    return Failure;
  return detail::AssetAccess::insert(*this, std::move(Sprite));
}
} // namespace tengine::assets

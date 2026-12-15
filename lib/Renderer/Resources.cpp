#include "RendererInternal.h"

#include <algorithm>
#include <type_traits>

namespace tengine::renderer::detail {
void Resources::initialize() {
  WhiteImage = GPU.upload({1, 1, {255, 255, 255, 255}});
  White = GPU.texture(*WhiteImage, {});
  assets::MeshData Quad;
  Quad.Vertices = {{{0, 0, 0}, {0, 1}, {0, 0, -1}},
                   {{1, 0, 0}, {1, 1}, {0, 0, -1}},
                   {{1, 1, 0}, {1, 0}, {0, 0, -1}},
                   {{0, 1, 0}, {0, 0}, {0, 0, -1}}};
  Quad.Indices = {0, 1, 2, 0, 2, 3};
  SpriteQuad = GPU.mesh(Quad);
}

std::vector<RenderAsset>
Resources::scopeResources(const assets::AssetScope &Scope) {
  return take(AssetAccess::renderResources(Assets, Scope));
}

void Resources::sceneDependencies(const scene::Scene &Scene,
                                  std::vector<RenderAsset> &SceneResources) {
  const auto SceneObjects = take(Scene.snapshot());
  for (const auto &Object : SceneObjects)
    std::visit(
        [&](auto Handle) {
          using T = decltype(Handle);
          if constexpr (std::is_same_v<T, assets::MeshHandle>) {
            SceneResources.emplace_back(Handle);
            if (Object.Material.Texture)
              SceneResources.emplace_back(Object.Material.Texture);
          } else if constexpr (std::is_same_v<T, assets::ModelHandle>) {
            const auto ModelData = take(Assets.model(Handle));
            for (const auto &Part : ModelData->Parts) {
              SceneResources.emplace_back(Part.Mesh);
              if (Part.Surface.Texture)
                SceneResources.emplace_back(Part.Surface.Texture);
            }
            if (Object.Model.TextureOverride)
              SceneResources.emplace_back(*Object.Model.TextureOverride);
          } else if constexpr (std::is_same_v<T, assets::SpriteHandle>) {
            const auto SpriteData = take(Assets.sprite(Handle));
            for (const auto &Frame : SpriteData->Frames)
              for (const auto &View : Frame.Views)
                SceneResources.emplace_back(View.Texture);
          }
        },
        Object.Resource);
}

void Resources::dependencies(const RenderAsset &Resource,
                             std::map<ResourceKey, RenderAsset> &Dependencies) {
  const auto AssetID = std::visit(
      [](auto Handle) { return AssetAccess::identity(Handle); }, Resource);
  if (!Dependencies.emplace(ResourceKey{Resource.index(), AssetID}, Resource)
           .second)
    return;
  std::visit(
      [&](auto Handle) {
        using T = decltype(Handle);
        if constexpr (std::is_same_v<T, assets::ImageHandle>)
          take(Assets.image(Handle));
        else if constexpr (std::is_same_v<T, assets::MeshHandle>)
          take(Assets.mesh(Handle));
        else if constexpr (std::is_same_v<T, assets::ShaderHandle>)
          take(Assets.shader(Handle));
        else {
          const auto TextureData = take(Assets.texture(Handle));
          dependencies(RenderAsset{TextureData->Image}, Dependencies);
        }
      },
      Resource);
}

assets::LoadProgress
Resources::prepare(std::vector<RenderAsset> RequestedResources) {
  std::map<ResourceKey, RenderAsset> PendingResources;
  for (const auto &Resource : RequestedResources)
    dependencies(Resource, PendingResources);
  assets::LoadProgress Progress{
      0, static_cast<uint64_t>(PendingResources.size()), false};

  // Prepare at most one missing GPU resource per call.
  bool UploadedThisPass = false;
  for (const auto &[Key, Resource] : PendingResources) {
    bool ResourceReady = std::visit(
        [&](auto Handle) {
          using T = decltype(Handle);
          if constexpr (std::is_same_v<T, assets::ImageHandle>) {
            if (Images.contains(Key.ID))
              return true;
            if (UploadedThisPass)
              return false;
            const auto ImageData = take(Assets.image(Handle));
            auto UploadedImage = GPU.upload(*ImageData);
            Images.emplace(Key.ID, std::move(UploadedImage));
          } else if constexpr (std::is_same_v<T, assets::MeshHandle>) {
            if (Meshes.contains(Key.ID))
              return true;
            if (UploadedThisPass)
              return false;
            const auto MeshData = take(Assets.mesh(Handle));
            auto UploadedMesh = GPU.mesh(*MeshData);
            Meshes.emplace(Key.ID, std::move(UploadedMesh));
          } else if constexpr (std::is_same_v<T, assets::TextureHandle>) {
            if (Textures.contains(Key.ID))
              return true;
            if (UploadedThisPass)
              return false;
            const auto TextureData = take(Assets.texture(Handle));
            const auto ImageID = AssetAccess::identity(TextureData->Image);
            const auto SourceImage = Images.find(ImageID);
            if (SourceImage == Images.end())
              return false;
            auto Texture =
                GPU.texture(*SourceImage->second, TextureData->Sampling);
            Texture->Source = TextureData->Image;
            Textures.emplace(Key.ID, std::move(Texture));
          } else {
            if (Shaders.contains(Key.ID))
              return true;
            if (UploadedThisPass)
              return false;
            const auto ShaderData = take(Assets.shader(Handle));
            require(assets::validate(*ShaderData));
            auto UploadedShader = GPU.shader(ShaderData->Spirv);
            Shaders.emplace(Key.ID, std::move(UploadedShader));
          }
          UploadedThisPass = true;
          return true;
        },
        Resource);
    Progress.Completed += ResourceReady ? 1 : 0;
  }
  Progress.Complete = Progress.Completed == Progress.Total;
  return Progress;
}

Mesh &Resources::mesh(assets::MeshHandle Handle) {
  take(Assets.mesh(Handle));
  const auto CachedMesh = Meshes.find(AssetAccess::identity(Handle));
  if (CachedMesh == Meshes.end())
    throw Failure{makeError(
        "tengine: mesh requires explicit GPU preparation before drawing")};
  return *CachedMesh->second;
}

Texture &Resources::texture(assets::TextureHandle Handle) {
  if (!Handle)
    return *White;
  const auto TextureData = take(Assets.texture(Handle));
  take(Assets.image(TextureData->Image));
  const auto CachedTexture = Textures.find(AssetAccess::identity(Handle));
  if (CachedTexture == Textures.end() ||
      !Images.contains(AssetAccess::identity(TextureData->Image)))
    throw Failure{makeError(
        "tengine: texture requires explicit GPU preparation before drawing")};
  return *CachedTexture->second;
}

Shader &Resources::shader(assets::ShaderHandle Handle) {
  take(Assets.shader(Handle));
  const auto CachedShader = Shaders.find(AssetAccess::identity(Handle));
  if (CachedShader == Shaders.end())
    throw Failure{makeError(
        "tengine: shader requires explicit GPU preparation before drawing")};
  return *CachedShader->second;
}

void Resources::release(assets::ScopeID Scope) {
  // Release texture bindings before the images they reference.
  std::erase_if(Textures, [&](const auto &Entry) {
    return Entry.first[1] == Scope.Value ||
           Entry.second->Source.scope() == Scope;
  });
  auto Owned = [&](const auto &Entry) { return Entry.first[1] == Scope.Value; };
  std::erase_if(Images, Owned);
  std::erase_if(Meshes, Owned);
  std::erase_if(Shaders, Owned);
}

bool Resources::owns(assets::ScopeID Scope) const {
  const auto Owned = [&](const auto &Entry) {
    return Entry.first[1] == Scope.Value;
  };
  return std::any_of(Images.begin(), Images.end(), Owned) ||
         std::any_of(Meshes.begin(), Meshes.end(), Owned) ||
         std::any_of(Shaders.begin(), Shaders.end(), Owned) ||
         std::any_of(Textures.begin(), Textures.end(), [&](const auto &Entry) {
           return Owned(Entry) || Entry.second->Source.scope() == Scope;
         });
}
} // namespace tengine::renderer::detail

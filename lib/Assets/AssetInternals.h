#ifndef TENGINE_LIB_ASSETS_ASSETINTERNALS_H
#define TENGINE_LIB_ASSETS_ASSETINTERNALS_H

#include "tengine/Assets/AssetManager.h"

#include <variant>

namespace tengine::assets::detail {
struct Registry;
using LoadedAsset =
    std::variant<ImageHandle, ModelHandle, TextureHandle, FontHandle,
                 AudioHandle, ShaderHandle, SpriteHandle>;
using RenderAsset =
    std::variant<ImageHandle, MeshHandle, TextureHandle, ShaderHandle>;
using AssetIdentity = std::array<uint64_t, 4>;

Expected<LoadedAsset> loadAsset(AssetScope &Scope, const AssetRequest &Request);
Expected<TextureHandle> loadTextureAsset(AssetScope &Scope,
                                         const TextureRequest &Request);
Expected<ModelHandle> importModel(AssetScope &Scope, const vfs::Path &Path);
Expected<SpriteHandle> loadSpriteAsset(AssetScope &Scope,
                                       const SpriteRequest &Request);
Expected<FontHandle> rasterizeFont(AssetScope &Scope,
                                   std::span<const uint8_t> Bytes,
                                   const FontOptions &Options);
std::span<const uint8_t> builtinFontBytes(BuiltinFontFace Face);
Error validateFontData(const FontData &Font);

class AssetAccess {
public:
  static Expected<std::unique_ptr<AssetManager>>
  createReadOnly(const vfs::FileSystem &Content);
  static Expected<std::vector<RenderAsset>>
  renderResources(const AssetManager &Manager, const AssetScope &Scope);

  template <typename T> static AssetIdentity identity(Handle<T> Value) {
    return {Value.Owner, Value.Scope.Value, Value.Index, Value.Generation};
  }

  static Expected<const vfs::FileSystem *> content(const AssetScope &Scope);
  static Expected<LoadedAsset> find(const AssetScope &Scope,
                                    const AssetRequest &Request);
  static Error remember(AssetScope &Scope, const AssetRequest &Request,
                        const LoadedAsset &Asset);
  static Expected<FontHandle> createFont(AssetScope &Scope, FontData Font);
  static Expected<AudioHandle> createAudio(AssetScope &Scope, AudioData Audio);
  static Expected<ShaderHandle> createShader(AssetScope &Scope,
                                             ShaderData Shader);

  template <typename T>
  static Expected<Handle<T>> insert(AssetScope &Scope, T Data);
  template <typename T>
  static Expected<std::shared_ptr<const T>> fetch(const AssetManager &Manager,
                                                  Handle<T> Handle);

private:
  static Expected<std::shared_ptr<Registry>> owner(const AssetScope &Scope);
  template <typename T>
  static Expected<std::shared_ptr<const T>>
  fetch(const std::shared_ptr<Registry> &Owner, Handle<T> Handle);
};
} // namespace tengine::assets::detail

#endif // TENGINE_LIB_ASSETS_ASSETINTERNALS_H

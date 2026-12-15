//==------------------- AssetManager.h - Asset ownership -------------------==//
//
// Scopes govern resource lifetimes; the manager resolves their handles.
//
//==------------------------------------------------------------------------==//

#ifndef TENGINE_ASSETS_ASSETMANAGER_H
#define TENGINE_ASSETS_ASSETMANAGER_H

#include "tengine/Assets/Asset.h"
#include "tengine/Assets/Audio/Audio.h"
#include "tengine/Assets/Font/Font.h"
#include "tengine/Assets/Image/Image.h"
#include "tengine/Assets/Manifest.h"
#include "tengine/Assets/Model/Model.h"
#include "tengine/Assets/Shader/Shader.h"
#include "tengine/Assets/Sprite/Sprite.h"
#include "tengine/Assets/Texture/Texture.h"
#include "tengine/Assets/VFS/VirtualFileSystem.h"

#include <memory>
#include <string>

namespace tengine::assets {

// Owns a group of CPU resources, preload quee, and its cache.
// Destroying this invalidates the resource handles.
class AssetScope {
public:
  ~AssetScope();
  AssetScope(AssetScope &&) noexcept;
  AssetScope &operator=(AssetScope &&) noexcept;
  AssetScope(const AssetScope &) = delete;
  AssetScope &operator=(const AssetScope &) = delete;

  ScopeID id() const;
  Error enqueue(const AssetManifest &Manifest);
  Expected<LoadProgress> preloadNext();
  bool ready() const;

  Expected<ImageHandle> image(const vfs::Path &Path) const;
  Expected<ModelHandle> model(const vfs::Path &Path) const;
  Expected<TextureHandle> texture(const vfs::Path &Path,
                                  const TextureOptions &Options = {}) const;
  Expected<FontHandle> font(const vfs::Path &Path,
                            const FontOptions &Options = {}) const;
  Expected<FontHandle>
  defaultFont(BuiltinFontFace Face = BuiltinFontFace::LexendRegular,
              const FontOptions &Options = {}) const;
  Expected<AudioHandle> audio(const vfs::Path &Path) const;
  Expected<ShaderHandle> shader(const vfs::Path &Path, ShaderStage Stage) const;
  Expected<SpriteHandle> sprite(const vfs::Path &Path) const;

  Expected<ImageHandle> createImage(ImageData Image);
  Expected<MeshHandle> createMesh(MeshData Mesh);
  Expected<TextureHandle> createTexture(TextureData Texture);
  Expected<ModelHandle> createModel(ModelData Model);
  Expected<SpriteHandle> createSprite(SpriteData Sprite);

private:
  friend class detail::AssetAccess;
  friend class AssetManager;
  struct Impl;
  explicit AssetScope(std::unique_ptr<Impl> State);
  std::unique_ptr<Impl> State;
};

// Creates scopes and resolves typed handles info immutable resource data.
class AssetManager {
public:
  static Expected<std::unique_ptr<AssetManager>>
  create(vfs::FileSystem &Content);
  ~AssetManager();
  AssetManager(const AssetManager &) = delete;
  AssetManager &operator=(const AssetManager &) = delete;

  Expected<AssetScope> createScope();

  Expected<std::shared_ptr<const ImageData>> image(ImageHandle Handle) const;
  Expected<std::shared_ptr<const MeshData>> mesh(MeshHandle Handle) const;
  Expected<std::shared_ptr<const ModelData>> model(ModelHandle Handle) const;
  Expected<std::shared_ptr<const TextureData>>
  texture(TextureHandle Handle) const;
  Expected<std::shared_ptr<const FontData>> font(FontHandle Handle) const;
  Expected<std::shared_ptr<const AudioData>> audio(AudioHandle Handle) const;
  Expected<std::shared_ptr<const ShaderData>> shader(ShaderHandle Handle) const;
  Expected<std::shared_ptr<const SpriteData>> sprite(SpriteHandle Handle) const;

  bool contains(ScopeID Scope) const;

private:
  friend class detail::AssetAccess;
  struct Impl;
  explicit AssetManager(std::unique_ptr<Impl> State);
  std::unique_ptr<Impl> State;
};
} // namespace tengine::assets

#endif // TENGINE_ASSETS_ASSETMANAGER_H

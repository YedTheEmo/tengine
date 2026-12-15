//==-- Asset.h - Asset orchestration ---------------------------------------==//
//
// The asset workflow is described as follows:
//
// 1. Put the files somewhere, during development, something like
// assets/models/crate.gltf; for release, cli can put such files in a .tpkg
// archive
// 2. VFS makes their location transparent. The code identifies the model, the
// VFS finds its bytes in the moutned directory or package. Game code does not
// need different loading logic.
// 3. Declare what you need in the AssetManifest
// 4. A scope loads and owns the resources. The application managesa  persistent
// scope; scene loading creatsa  scene scope.
// 5, Retrueve a handle adn use it
// 6. Everything else is beyond the scope of assets already.
//
//==------------------------------------------------------------------------==//

#ifndef TENGINE_ASSETS_ASSET_H
#define TENGINE_ASSETS_ASSET_H

#include <cstdint>
#include <string>
#include <vector>

// Just to make sense of all that is to be described within this module...
// The following is the list of constructs and how they relate with one another:
// 1. AssetManifest lists all the requested resources... we do this by
// containing AssetRequest(s)
// 2. Asseetmanager creats and registers AssetScopes (which handles the lifetime
// of a group of assets) inidividual assets within a scope can be accessed via
// their handles... and each scope has its own id called ScopeID.

namespace tengine::assets {
namespace detail {
class AssetAccess;
} // namespace detail
class AssetScope;
class AssetManager;

// Identifier for a group of resources sharing a lifetime, e.g., one scene
struct ScopeID {
  uint64_t Value = 0;
  bool operator==(const ScopeID &) const = default;
};

// Identifies one resource without owning its data.
template <typename T> class Handle {
public:
  Handle() = default;
  bool operator==(const Handle &) const = default;

  explicit operator bool() const {
    // Check populated fields; resource lifetime is validated during lookup.
    return Owner != 0 && Scope.Value != 0 && Generation != 0;
  }

  ScopeID scope() const { return Scope; }

private:
  friend class detail::AssetAccess;
  friend class AssetScope;
  friend class AssetManager;
  uint64_t Owner = 0;
  ScopeID Scope;
  uint32_t Index = 0;
  uint32_t Generation = 0;
};

struct ImageData;
struct MeshData;
struct ModelData;
struct TextureData;
struct FontData;
struct AudioData;
struct ShaderData;
struct SpriteData;
using ImageHandle = Handle<ImageData>;
using MeshHandle = Handle<MeshData>;
using ModelHandle = Handle<ModelData>;
using TextureHandle = Handle<TextureData>;
using FontHandle = Handle<FontData>;
using AudioHandle = Handle<AudioData>;
using ShaderHandle = Handle<ShaderData>;
using SpriteHandle = Handle<SpriteData>;

// Reports complete and total work. As well as completeness
struct LoadProgress {
  uint64_t Completed = 0;
  uint64_t Total = 0;
  bool Complete = false;
};
} // namespace tengine::assets

#endif // TENGINE_ASSETS_ASSET_H

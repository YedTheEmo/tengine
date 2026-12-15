//==-- Manifest.h - Resource Description -----------------------------------==//
//
// This header file describes what resources to preload, rather than storing
// loaded resources.
//
//==------------------------------------------------------------------------==//
#ifndef TENGINE_ASSETS_MANIFEST_H
#define TENGINE_ASSETS_MANIFEST_H

#include "tengine/Assets/Font/Font.h"
#include "tengine/Assets/Shader/Shader.h"
#include "tengine/Assets/Texture/Texture.h"
#include "tengine/Assets/VFS/VirtualFileSystem.h"

#include <string>
#include <variant>
#include <vector>

namespace tengine::assets {
struct ImageRequest {
  vfs::Path Path;
};

struct ModelRequest {
  vfs::Path Path;
};

struct TextureRequest {
  vfs::Path Path;
  TextureOptions Options;
};

struct FontRequest {
  vfs::Path Path;
  FontOptions Options;
};

struct DefaultFontRequest {
  BuiltinFontFace Face = BuiltinFontFace::LexendRegular;
  FontOptions Options;
};

struct AudioRequest {
  vfs::Path Path;
};

struct ShaderRequest {
  vfs::Path Path;
  ShaderStage Stage = ShaderStage::Fragment;
};

struct SpriteRequest {
  vfs::Path Path;
};

using AssetRequest = std::variant<ImageRequest, ModelRequest, TextureRequest,
                                  FontRequest, DefaultFontRequest, AudioRequest,
                                  ShaderRequest, SpriteRequest>;

// Declare what we need
struct AssetManifest {
  std::vector<AssetRequest> Resources;
};
} // namespace tengine::assets

#endif // TENGINE_ASSETS_MANIFEST_H

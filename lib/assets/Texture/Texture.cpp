#include "AssetInternals.h"

namespace tengine::assets::detail {
Expected<TextureHandle> loadTextureAsset(AssetScope &Scope,
                                         const TextureRequest &Request) {
  auto Image = loadAsset(Scope, ImageRequest{Request.Path});
  if (!Image)
    return Image.takeError();
  return Scope.createTexture({std::get<ImageHandle>(*Image), Request.Options});
}
} // namespace tengine::assets::detail

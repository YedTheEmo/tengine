#include "AssetInternals.h"

#include <type_traits>
#include <utility>

namespace tengine::assets::detail {

template <typename T> static Expected<LoadedAsset> loaded(Expected<T> Result) {
  if (!Result)
    return Result.takeError();
  return LoadedAsset{std::move(*Result)};
}

Expected<LoadedAsset> loadAsset(AssetScope &Scope,
                                const AssetRequest &Request) {
  auto Cached = AssetAccess::find(Scope, Request);
  if (Cached)
    return *Cached;
  auto Content = AssetAccess::content(Scope);
  if (!Content)
    return Content.takeError();

  // Decode the requested type and register its CPU data in this scope.
  auto Result = std::visit(
      [&](const auto &Value) -> Expected<LoadedAsset> {
        using T = std::decay_t<decltype(Value)>;
        if constexpr (std::is_same_v<T, ImageRequest>) {
          auto Image = loadImage(**Content, Value.Path);
          if (!Image)
            return Image.takeError();
          return loaded(Scope.createImage(std::move(*Image)));
        } else if constexpr (std::is_same_v<T, TextureRequest>) {
          return loaded(loadTextureAsset(Scope, Value));
        } else if constexpr (std::is_same_v<T, ModelRequest>) {
          return loaded(importModel(Scope, Value.Path));
        } else if constexpr (std::is_same_v<T, SpriteRequest>) {
          return loaded(loadSpriteAsset(Scope, Value));
        } else if constexpr (std::is_same_v<T, DefaultFontRequest>) {
          return loaded(rasterizeFont(Scope, builtinFontBytes(Value.Face),
                                      Value.Options));
        } else if constexpr (std::is_same_v<T, FontRequest>) {
          auto Bytes = (*Content)->read(Value.Path);
          if (!Bytes)
            return Bytes.takeError();
          return loaded(rasterizeFont(
              Scope,
              {reinterpret_cast<const uint8_t *>(Bytes->data()), Bytes->size()},
              Value.Options));
        } else if constexpr (std::is_same_v<T, AudioRequest>) {
          auto Bytes = (*Content)->read(Value.Path);
          if (!Bytes)
            return Bytes.takeError();
          auto Audio =
              decodeWav({reinterpret_cast<const uint8_t *>(Bytes->data()),
                         Bytes->size()});
          if (!Audio)
            return Audio.takeError();
          return loaded(AssetAccess::createAudio(Scope, std::move(*Audio)));
        } else {
          auto Shader = loadShader(**Content, Value.Path, Value.Stage);
          if (!Shader)
            return Shader.takeError();
          return loaded(AssetAccess::createShader(Scope, std::move(*Shader)));
        }
      },
      Request);
  if (!Result)
    return Result.takeError();

  if (auto Failure = AssetAccess::remember(Scope, Request, *Result))
    return Failure;
  return std::move(*Result);
}
} // namespace tengine::assets::detail

#include "tengine/Assets/AssetManager.h"

#include <cmath>
#include <limits>
#include <set>

namespace tengine::assets {
Error validate(const SpriteData &Sprite, const AssetManager &Assets,
               ScopeID OwnerScope) {
  if (!Assets.contains(OwnerScope) || Sprite.Frames.empty() ||
      Sprite.Frames.size() > std::numeric_limits<uint32_t>::max() ||
      Sprite.Frames.front().Views.empty())
    return makeError(
        "tengine: sprite requires an active scope and nonempty frames/views");

  // Every frame must provide the same set of directional views.
  const size_t ViewCount = Sprite.Frames.front().Views.size();
  for (const auto &Frame : Sprite.Frames) {
    if (!std::isfinite(Frame.DurationSeconds) || Frame.DurationSeconds <= 0 ||
        Frame.Views.size() != ViewCount)
      return makeError(
          "tengine: sprite frame duration or directional view count is invalid");
    for (const auto &View : Frame.Views) {
      if (View.Texture.scope() != OwnerScope)
        return makeError("tengine: sprite texture belongs to another scope");
      auto Texture = Assets.texture(View.Texture);
      if (!Texture)
        return Texture.takeError();
      if ((*Texture)->Image.scope() != OwnerScope)
        return makeError("tengine: sprite image belongs to another scope");
      auto Image = Assets.image((*Texture)->Image);
      if (!Image)
        return Image.takeError();
      const auto &Region = View.Region;
      if (!Region.Width || !Region.Height || Region.X > (*Image)->Width ||
          Region.Y > (*Image)->Height ||
          Region.Width > (*Image)->Width - Region.X ||
          Region.Height > (*Image)->Height - Region.Y)
        return makeError("tengine: sprite region exceeds its atlas image");
    }
  }

  std::set<std::string> Names;
  for (const auto &Clip : Sprite.Clips) {
    if (Clip.Name.empty() || !Names.insert(Clip.Name).second ||
        Clip.Frames.empty())
      return makeError(
          "tengine: sprite clips require unique names and frame sequences");
    for (const auto Index : Clip.Frames)
      if (Index >= Sprite.Frames.size())
        return makeError("tengine: sprite clip references an invalid frame");
  }
  return Error::success();
}
} // namespace tengine::assets

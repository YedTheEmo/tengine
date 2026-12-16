#include "tengine/Presentation/Sprites/Sprites.h"

#include <cmath>

namespace tengine::presentation::sprites {
Error drawSprite(renderer::Draw2D &Screen, const assets::AssetManager &Assets,
                 const assets::SpriteData &Data,
                 const scene::SpritePlayback &Playback,
                 const Sprite2DOptions &Options) {
  if (Playback.Frame >= Data.Frames.size())
    return makeError("tengine: 2D sprite frame out of range");
  const auto &Frame = Data.Frames[Playback.Frame];
  if (Options.ViewIndex >= Frame.Views.size())
    return makeError("tengine: 2D sprite view index out of range");
  const auto &View = Frame.Views[Options.ViewIndex];
  auto Texture = Assets.texture(View.Texture);
  if (!Texture)
    return Texture.takeError();
  auto Image = Assets.image((*Texture)->Image);
  if (!Image)
    return Image.takeError();
  const auto &Region = View.Region;
  if (!Region.Width || !Region.Height || Region.X > (*Image)->Width ||
      Region.Y > (*Image)->Height ||
      Region.Width > (*Image)->Width - Region.X ||
      Region.Height > (*Image)->Height - Region.Y)
    return makeError("tengine: 2D sprite region exceeds image bounds");

  auto Bounds = Options.Bounds;
  if (!std::isfinite(Bounds.X) || !std::isfinite(Bounds.Y) ||
      !std::isfinite(Bounds.Width) || !std::isfinite(Bounds.Height) ||
      Bounds.Width < 0 || Bounds.Height < 0)
    return makeError("tengine: invalid 2D sprite bounds");
  const float Aspect =
      static_cast<float>(Region.Width) / static_cast<float>(Region.Height);
  if (Bounds.Width == 0 && Bounds.Height > 0)
    Bounds.Width = Bounds.Height * Aspect;
  else if (Bounds.Height == 0 && Bounds.Width > 0)
    Bounds.Height = Bounds.Width / Aspect;
  if (Bounds.Width <= 0 || Bounds.Height <= 0)
    return makeError("tengine: 2D sprite bounds must have positive extent");

  const float ImageWidth = static_cast<float>((*Image)->Width);
  const float ImageHeight = static_cast<float>((*Image)->Height);
  renderer::Rect UV{Region.X / ImageWidth, Region.Y / ImageHeight,
                    Region.Width / ImageWidth, Region.Height / ImageHeight};
  if (View.FlipHorizontal) {
    UV.X += UV.Width;
    UV.Width = -UV.Width;
  }

  Screen.quad({Bounds, UV, Options.Tint, View.Texture, Options.Clip,
               Options.ProgramOverride});
  return Error::success();
}
} // namespace tengine::presentation::sprites

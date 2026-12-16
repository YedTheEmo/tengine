//==----------------------- Sprite.h - Scene sprites -----------------------==//
//
// Sprite placement, facing, shading, and playback settings.
//
//==------------------------------------------------------------------------==//

#ifndef TENGINE_SCENE_SPRITE_H
#define TENGINE_SCENE_SPRITE_H

#include "tengine/Assets/Sprite/Sprite.h"
#include "tengine/Math/Math.h"

#include <array>
#include <cstdint>
#include <optional>
#include <string>

namespace tengine::scene {
enum class SpriteOrientation { Upright, Full, Fixed };
enum class SpriteShading { CelLit, AuthoredColor };

struct SpriteOptions {
  std::array<float, 2> Size = {1, 1};
  std::array<float, 2> Pivot = {.5f, 0};
  SpriteOrientation Orientation = SpriteOrientation::Upright;
  SpriteShading Shading = SpriteShading::CelLit;
  std::array<float, 4> Tint = {1, 1, 1, 1};
  math::Vector3 LightingNormal = {0, 0, -1};
  float AlphaCutoff = .5f;
  bool AlphaBlend = false;
  bool Outlined = true;
};

enum class SpritePlaybackState { StaticFrame, Playing, Paused, Completed };

struct SpritePlaybackOptions {
  bool Loop = true;
  float Speed = 1;
  bool Restart = false;
  bool PingPong = false;
};

struct SpritePlayback {
  std::optional<std::string> Clip;
  uint32_t Frame = 0;
  double ClipTimeSeconds = 0;
  SpritePlaybackState State = SpritePlaybackState::StaticFrame;
  SpritePlaybackOptions Options;
};

struct SpriteState {
  assets::SpriteHandle Sprite;
  SpriteOptions Options;
  SpritePlayback Playback;
};

Error validate(const SpriteOptions &Options);
Error validate(const SpritePlaybackOptions &Options);
void advanceSprite(const assets::SpriteData &Data, SpritePlayback &Playback,
                   float DeltaTime);
} // namespace tengine::scene

#endif // TENGINE_SCENE_SPRITE_H

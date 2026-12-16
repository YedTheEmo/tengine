//==----------------------- Decals.h - Scene decals ------------------------==//
//
// Surface-aligned decal options and render snapshots.
//
//==------------------------------------------------------------------------==//

#ifndef TENGINE_SCENE_DECALS_H
#define TENGINE_SCENE_DECALS_H

#include "tengine/Assets/Sprite/Sprite.h"
#include "tengine/Math/Math.h"
#include "tengine/Scene/Sprite.h"

#include <array>
#include <cstdint>

namespace tengine::scene {
struct DecalOptions {
  assets::SpriteHandle Sprite;
  uint32_t Frame = 0;
  math::Vector3 Position{0, 0, 0};
  math::Vector3 Normal{0, 1, 0};
  std::array<float, 2> Size = {0.8f, 0.8f};
  float RotationDegrees = 0;
  float NormalOffset = 0.01f;
  float Lifetime = 0;
  std::array<float, 4> Color = {1, 1, 1, 1};
  bool AlphaBlend = false;
  float AlphaCutoff = 0.5f;
  bool Outlined = false;
  bool Unlit = false;
};

struct DecalSnapshot {
  assets::SpriteHandle Sprite;
  uint32_t Frame = 0;
  math::Matrix4 Placement;
  math::Quaternion FacingRotation;
  SpriteOptions Options;
};
} // namespace tengine::scene

#endif // TENGINE_SCENE_DECALS_H

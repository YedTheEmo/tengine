//==--------------------- Particles.h - Scene particles --------------------==//
//
// Generic particle emitter options and interpolated render snapshots.
//
//==------------------------------------------------------------------------==//

#ifndef TENGINE_SCENE_PARTICLES_H
#define TENGINE_SCENE_PARTICLES_H

#include "tengine/Assets/Sprite/Sprite.h"
#include "tengine/Math/Math.h"
#include "tengine/Scene/Sprite.h"

#include <array>
#include <cstdint>

namespace tengine::scene {
enum class ParticleBlendMode { AlphaTest, AlphaBlend };

struct ParticleEmitterOptions {
  assets::SpriteHandle Sprite;
  uint32_t Frame = 0;
  math::Vector3 Position{0, 0, 0};
  math::Vector3 Velocity{0, 0, 0};
  math::Vector3 VelocitySpread{0, 0, 0};
  math::Vector3 Gravity{0, -9.8f, 0};
  float Lifetime = 0.6f;
  float LifetimeVariance = 0.1f;
  float StartScale = 0.25f;
  float EndScale = 0.05f;
  std::array<float, 4> StartColor = {1, 1, 1, 1};
  std::array<float, 4> EndColor = {1, 1, 1, 1};
  SpriteOrientation Orientation = SpriteOrientation::Full;
  ParticleBlendMode BlendMode = ParticleBlendMode::AlphaTest;
  float AlphaCutoff = 0.5f;
  bool Outlined = false;
  bool Unlit = false;
  bool StopOnCollision = false;
};

struct ParticleSnapshot {
  assets::SpriteHandle Sprite;
  uint32_t Frame = 0;
  math::Matrix4 Placement;
  math::Quaternion FacingRotation;
  SpriteOptions Options;
};
} // namespace tengine::scene

#endif // TENGINE_SCENE_PARTICLES_H

//==--------------------- World.h - Collision queries ----------------------==//
//
// Register colliders and query rays, overlaps, and sweeps.
//
//==------------------------------------------------------------------------==//

#ifndef TENGINE_PHYSICS_COLLISIONDETECTION_WORLD_H
#define TENGINE_PHYSICS_COLLISIONDETECTION_WORLD_H

#include "tengine/Assets/Asset.h"
#include "tengine/Physics/CollisionDetection/Shapes.h"

#include <memory>
#include <optional>
#include <vector>

namespace tengine::assets {
class AssetManager;
} // namespace tengine::assets

namespace tengine::physics {
struct QueryOptions {
  std::optional<ColliderHandle> Ignore;
};

struct SweepHit {
  Contact Collision;
  float Fraction = 0;
};

class World {
public:
  static Expected<std::unique_ptr<World>> create();
  ~World();
  World(const World &) = delete;
  World &operator=(const World &) = delete;
  Expected<ColliderHandle> add(const Shape &Shape,
                               const math::Transform &Pose = {});
  Expected<ColliderHandle> addModel(assets::ModelHandle Model,
                                    const assets::AssetManager &Assets,
                                    const math::Transform &Pose = {});
  bool contains(ColliderHandle Collider) const;
  Error remove(ColliderHandle Collider);
  Error setTransform(ColliderHandle Collider, const math::Transform &Pose);
  Expected<math::Transform> transform(ColliderHandle Collider) const;
  Expected<std::optional<RayHit>>
  raycast(const Ray &Ray, const QueryOptions &Options = {}) const;
  Expected<std::vector<Contact>>
  overlap(const Shape &Shape, const math::Transform &Pose,
          const QueryOptions &Options = {}) const;
  Expected<std::optional<SweepHit>>
  sweep(const Shape &Shape, const math::Transform &Pose,
        math::Vector3 Displacement, const QueryOptions &Options = {}) const;

private:
  struct Impl;
  explicit World(std::unique_ptr<Impl> State);
  std::unique_ptr<Impl> State;
};
} // namespace tengine::physics

#endif // TENGINE_PHYSICS_COLLISIONDETECTION_WORLD_H

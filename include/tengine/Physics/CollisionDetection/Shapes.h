//==---------------------- Shapes.h - Collision data -----------------------==//
//
// Collision shapes, query options, and contact results.
//
//==------------------------------------------------------------------------==//

#ifndef TENGINE_PHYSICS_COLLISIONDETECTION_SHAPES_H
#define TENGINE_PHYSICS_COLLISIONDETECTION_SHAPES_H

#include "tengine/Math/Math.h"

#include <cstdint>
#include <variant>
#include <vector>

namespace tengine::physics {
struct Box {
  math::Vector3 HalfExtents = {.5f, .5f, .5f};
};

struct Sphere {
  float Radius = .5f;
};

struct Capsule {
  float Radius = .3f;
  float HalfHeight = .6f;
};

struct TriangleMesh {
  std::vector<math::Vector3> Positions;
  std::vector<uint32_t> Indices;
};

using Shape = std::variant<Box, Sphere, Capsule, TriangleMesh>;
class World;

class ColliderHandle {
public:
  ColliderHandle() = default;
  bool operator==(const ColliderHandle &) const = default;

private:
  friend class World;
  uint64_t Owner = 0;
  uint32_t Index = 0;
  uint32_t Generation = 0;
};

struct Ray {
  math::Vector3 Origin;
  math::Vector3 Direction = {0, 0, -1};
  float MaxDistance = 1000;
};

struct RayHit {
  ColliderHandle Collider;
  math::Vector3 Position;
  math::Vector3 Normal;
  float Distance = 0;
};

struct Contact {
  ColliderHandle Collider;
  math::Vector3 Position;
  math::Vector3 Normal;
  float PenetrationDepth = 0;
};
} // namespace tengine::physics

#endif // TENGINE_PHYSICS_COLLISIONDETECTION_SHAPES_H

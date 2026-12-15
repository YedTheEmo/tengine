//==------------------- Response.h - Collision response --------------------==//
//
// Resolve displacement by stopping or sliding against collisions.
//
//==------------------------------------------------------------------------==//

#ifndef TENGINE_PHYSICS_COLLISIONRESPONSE_RESPONSE_H
#define TENGINE_PHYSICS_COLLISIONRESPONSE_RESPONSE_H

#include "tengine/Physics/CollisionDetection/World.h"

#include <cstdint>
#include <vector>

namespace tengine::physics {
enum class ResponseMode { Stop, Slide };

struct ResponseOptions {
  ResponseMode Mode = ResponseMode::Slide;
  uint32_t MaxIterations = 4;
  float ContactMargin = .001f;
};

struct Response {
  math::Transform ResolvedPose;
  math::Vector3 AppliedDisplacement;
  math::Vector3 RemainingDisplacement;
  std::vector<Contact> Contacts;
};

Expected<Response> resolve(const World &World, const Shape &Shape,
                           const math::Transform &Pose,
                           math::Vector3 Displacement,
                           const ResponseOptions &Options = {},
                           const QueryOptions &Query = {});
} // namespace tengine::physics

#endif // TENGINE_PHYSICS_COLLISIONRESPONSE_RESPONSE_H

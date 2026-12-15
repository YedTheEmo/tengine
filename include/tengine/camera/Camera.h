//==------------------- Camera.h - Camera configuration --------------------==//
//
// Configure the camera pose, viewing mode, and projection.
//
//==------------------------------------------------------------------------==//

#ifndef TENGINE_CAMERA_CAMERA_H
#define TENGINE_CAMERA_CAMERA_H

#include "tengine/Math/Math.h"

#include <cstdint>
#include <optional>
#include <variant>

namespace tengine::camera {
enum class Mode { FirstPerson, TopDown, Custom };

struct FirstPersonView {
  math::Vector3 Position;
  math::Quaternion Rotation;
};

struct TopDownView {
  math::Vector3 Target;
  float Height = 10;
  float YawDegrees = 0;
};

struct CustomView {
  math::Vector3 Position;
  math::Quaternion Rotation;
  std::optional<math::Matrix4> ViewMatrix;
};

using View = std::variant<FirstPersonView, TopDownView, CustomView>;

struct Perspective {
  float FieldOfViewDegrees = 60;
  float NearClip = .1f;
  float FarClip = 1000;
};

struct Orthographic {
  float VerticalExtent = 10;
  float NearClip = .1f;
  float FarClip = 1000;
};

struct CustomProjection {
  math::Matrix4 Matrix;
};

using Projection = std::variant<Perspective, Orthographic, CustomProjection>;

struct Matrices {
  math::Matrix4 View;
  math::Matrix4 Projection;
  math::Matrix4 ViewProjection;
  math::Vector3 Position;
};

class Camera {
public:
  Camera();
  Error setView(const View &View);
  const View &view() const;

  Mode mode() const;
  Error setPosition(math::Vector3 Position);
  math::Vector3 position() const;
  Error setRotation(math::Quaternion Rotation);
  math::Quaternion rotation() const;
  Error lookAt(math::Vector3 Target, math::Vector3 Up = {0, 1, 0});

  Error setProjection(const Projection &Projection);
  const Projection &projection() const;

  Expected<Matrices> matrices(uint32_t Width, uint32_t Height) const;
  Error validate() const;

private:
  View CurrentView = CustomView{};
  Projection CurrentProjection = Perspective{};
};
} // namespace tengine::camera

#endif // TENGINE_CAMERA_CAMERA_H

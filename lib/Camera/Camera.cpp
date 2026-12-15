#include "tengine/Camera/Camera.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <limits>
#include <numbers>
#include <type_traits>
#include <utility>

namespace tengine::camera {

namespace {
struct Pose {
  math::Vector3 Position;
  math::Quaternion Rotation;
};
} // namespace

static Expected<math::Quaternion>
rotationFromAxes(math::Vector3 X, math::Vector3 Y, math::Vector3 Z) {
  const double M00 = X.X;
  const double M01 = Y.X;
  const double M02 = Z.X;
  const double M10 = X.Y;
  const double M11 = Y.Y;
  const double M12 = Z.Y;
  const double M20 = X.Z;
  const double M21 = Y.Z;
  const double M22 = Z.Z;
  math::Quaternion Result;

  // Choose a stable component when converting the basis to a quaternion.
  const double Trace = M00 + M11 + M22;
  if (Trace > 0) {
    const double Scale = 2 * std::sqrt(Trace + 1);
    Result = {static_cast<float>((M21 - M12) / Scale),
              static_cast<float>((M02 - M20) / Scale),
              static_cast<float>((M10 - M01) / Scale),
              static_cast<float>(Scale / 4)};
  } else if (M00 > M11 && M00 > M22) {
    const double Scale = 2 * std::sqrt(1 + M00 - M11 - M22);
    Result = {static_cast<float>(Scale / 4),
              static_cast<float>((M01 + M10) / Scale),
              static_cast<float>((M02 + M20) / Scale),
              static_cast<float>((M21 - M12) / Scale)};
  } else if (M11 > M22) {
    const double Scale = 2 * std::sqrt(1 + M11 - M00 - M22);
    Result = {static_cast<float>((M01 + M10) / Scale),
              static_cast<float>(Scale / 4),
              static_cast<float>((M12 + M21) / Scale),
              static_cast<float>((M02 - M20) / Scale)};
  } else {
    const double Scale = 2 * std::sqrt(1 + M22 - M00 - M11);
    Result = {static_cast<float>((M02 + M20) / Scale),
              static_cast<float>((M12 + M21) / Scale),
              static_cast<float>(Scale / 4),
              static_cast<float>((M10 - M01) / Scale)};
  }
  return math::normalized(Result);
}

static Expected<Pose> matrixPose(const math::Matrix4 &View) {
  constexpr float Tolerance = 1e-4f;
  const auto &V = View.Elements;
  if (!math::isFinite(View) || std::abs(V[3]) > Tolerance ||
      std::abs(V[7]) > Tolerance || std::abs(V[11]) > Tolerance ||
      std::abs(V[15] - 1) > Tolerance)
    return makeError("tengine: custom view must be a rigid affine matrix");
  const math::Vector3 X{V[0], V[1], V[2]};
  const math::Vector3 Y{V[4], V[5], V[6]};
  const math::Vector3 Z{V[8], V[9], V[10]};
  if (std::abs(math::dot(X, X) - 1) > Tolerance ||
      std::abs(math::dot(Y, Y) - 1) > Tolerance ||
      std::abs(math::dot(Z, Z) - 1) > Tolerance ||
      std::abs(math::dot(X, Y)) > Tolerance ||
      std::abs(math::dot(X, Z)) > Tolerance ||
      std::abs(math::dot(Y, Z)) > Tolerance ||
      std::abs(math::dot(math::cross(X, Y), Z) - 1) > Tolerance)
    return makeError(
        "tengine: custom view cannot contain scale, shear or reflection");

  // Invert the rigid view to recover the camera position and rotation.
  auto World = math::inverse(View);
  if (!World)
    return World.takeError();
  const auto &M = World->Elements;
  auto Rotation = rotationFromAxes({M[0], M[1], M[2]}, {M[4], M[5], M[6]},
                                   {M[8], M[9], M[10]});
  if (!Rotation)
    return Rotation.takeError();
  return Pose{{M[12], M[13], M[14]}, *Rotation};
}

static Expected<Pose> pose(const View &View) {
  return std::visit(
      [](const auto &Value) -> Expected<Pose> {
        using T = std::decay_t<decltype(Value)>;
        if constexpr (std::is_same_v<T, TopDownView>) {
          if (!math::isFinite(Value.Target) || !std::isfinite(Value.Height) ||
              Value.Height <= 0 || !std::isfinite(Value.YawDegrees))
            return makeError("tengine: invalid top-down camera configuration");
          const auto Position =
              Value.Target + math::Vector3{0, Value.Height, 0};
          if (!math::isFinite(Position))
            return makeError("tengine: top-down camera position overflow");
          auto Rotation =
              math::Quaternion::fromEulerDegrees(-90, Value.YawDegrees);
          if (!Rotation)
            return Rotation.takeError();
          return Pose{Position, *Rotation};
        } else {
          if constexpr (std::is_same_v<T, CustomView>)
            if (Value.ViewMatrix)
              return matrixPose(*Value.ViewMatrix);
          if (!math::isFinite(Value.Position))
            return makeError("tengine: camera position must be finite");
          auto Rotation = math::normalized(Value.Rotation);
          if (!Rotation)
            return Rotation.takeError();
          return Pose{Value.Position, *Rotation};
        }
      },
      View);
}

static Error validateProjection(const Projection &Projection) {
  return std::visit(
      [](const auto &Value) -> Error {
        using T = std::decay_t<decltype(Value)>;
        if constexpr (std::is_same_v<T, CustomProjection>) {
          auto Inverse = math::inverse(Value.Matrix);
          return Inverse ? Error::success() : Inverse.takeError();
        } else {
          if (!std::isfinite(Value.NearClip) || !std::isfinite(Value.FarClip) ||
              Value.NearClip <= 0 || Value.FarClip <= Value.NearClip)
            return makeError("tengine: camera needs 0 < near clip < far clip");
          if constexpr (std::is_same_v<T, Perspective>) {
            if (!std::isfinite(Value.FieldOfViewDegrees) ||
                Value.FieldOfViewDegrees <= 0 ||
                Value.FieldOfViewDegrees >= 180)
              return makeError(
                  "tengine: vertical field of view must be in (0,180)");
          } else {
            if (!std::isfinite(Value.VerticalExtent) ||
                Value.VerticalExtent <= 0)
              return makeError(
                  "tengine: orthographic height must be finite and positive");
          }
          return Error::success();
        }
      },
      Projection);
}

static Expected<math::Matrix4> projectionMatrix(const Projection &Projection,
                                                uint32_t Width,
                                                uint32_t Height) {
  return std::visit(
      [&](const auto &Value) -> Expected<math::Matrix4> {
        using T = std::decay_t<decltype(Value)>;
        if constexpr (std::is_same_v<T, CustomProjection>) {
          return Value.Matrix;
        } else {
          const double Aspect = double(Width) / Height;
          const double Near = Value.NearClip;
          const double Far = Value.FarClip;
          std::array<double, 16> Elements{};
          if constexpr (std::is_same_v<T, Perspective>) {
            const double F = 1 / std::tan(double(Value.FieldOfViewDegrees) *
                                          std::numbers::pi / 360);

            // Flip Y and map camera depth to the Vulkan range [0, 1].
            Elements[0] = F / Aspect;
            Elements[5] = -F;
            Elements[10] = Far / (Near - Far);
            Elements[11] = -1;
            Elements[14] = Near * Far / (Near - Far);
          } else {
            Elements[0] = 2 / (double(Value.VerticalExtent) * Aspect);
            Elements[5] = -2 / double(Value.VerticalExtent);
            Elements[10] = 1 / (Near - Far);
            Elements[14] = Near / (Near - Far);
            Elements[15] = 1;
          }
          math::Matrix4 Result;
          for (size_t I = 0; I < Elements.size(); ++I) {
            if (!std::isfinite(Elements[I]) ||
                std::abs(Elements[I]) > std::numeric_limits<float>::max())
              return makeError("tengine: camera projection overflow");
            Result.Elements[I] = static_cast<float>(Elements[I]);
          }
          return Result;
        }
      },
      Projection);
}

Camera::Camera() = default;

Error Camera::setView(const View &View) {
  auto Pose = pose(View);
  if (!Pose)
    return Pose.takeError();
  auto Canonical = View;
  std::visit(
      [&](auto &Value) {
        using T = std::decay_t<decltype(Value)>;
        if constexpr (!std::is_same_v<T, TopDownView>) {
          Value.Position = Pose->Position;
          Value.Rotation = Pose->Rotation;
        }
      },
      Canonical);
  CurrentView = std::move(Canonical);
  return Error::success();
}

const View &Camera::view() const { return CurrentView; }

Mode Camera::mode() const {
  if (std::holds_alternative<FirstPersonView>(CurrentView))
    return Mode::FirstPerson;
  if (std::holds_alternative<TopDownView>(CurrentView))
    return Mode::TopDown;
  return Mode::Custom;
}

math::Vector3 Camera::position() const {
  const auto Pose = pose(CurrentView);
  return Pose ? Pose->Position : math::Vector3{};
}

math::Quaternion Camera::rotation() const {
  const auto Pose = pose(CurrentView);
  return Pose ? Pose->Rotation : math::Quaternion{};
}

Error Camera::setPosition(math::Vector3 Position) {
  if (!math::isFinite(Position))
    return makeError("tengine: camera position must be finite");
  auto Updated = CurrentView;
  const auto Previous = position();
  std::visit(
      [&](auto &Value) {
        using T = std::decay_t<decltype(Value)>;
        if constexpr (std::is_same_v<T, TopDownView>) {
          Value.Target = Value.Target + (Position - Previous);
        } else {
          Value.Position = Position;
          if constexpr (std::is_same_v<T, CustomView>)
            Value.ViewMatrix.reset();
        }
      },
      Updated);
  return setView(Updated);
}

Error Camera::setRotation(math::Quaternion Rotation) {
  auto Unit = math::normalized(Rotation);
  if (!Unit)
    return Unit.takeError();
  if (std::holds_alternative<FirstPersonView>(CurrentView))
    return setView(FirstPersonView{position(), *Unit});
  return setView(CustomView{position(), *Unit, {}});
}

Error Camera::lookAt(math::Vector3 Target, math::Vector3 Up) {
  if (!math::isFinite(Target))
    return makeError("tengine: look-at target must be finite");
  auto Forward = math::normalized(Target - position());
  auto UnitUp = math::normalized(Up);
  if (!Forward)
    return Forward.takeError();
  if (!UnitUp)
    return UnitUp.takeError();

  // Build a right-handed basis; camera forward is local -Z.
  auto Right = math::normalized(math::cross(*Forward, *UnitUp));
  if (!Right)
    return makeError(
        "tengine: camera up must not be parallel to its direction");
  auto Rotation =
      rotationFromAxes(*Right, math::cross(*Right, *Forward), *Forward * -1);
  if (!Rotation)
    return Rotation.takeError();
  return setRotation(*Rotation);
}

Error Camera::setProjection(const Projection &Projection) {
  if (auto Failure = validateProjection(Projection))
    return Failure;
  CurrentProjection = Projection;
  return Error::success();
}

const Projection &Camera::projection() const { return CurrentProjection; }

Error Camera::validate() const {
  auto Pose = pose(CurrentView);
  if (!Pose)
    return Pose.takeError();
  return validateProjection(CurrentProjection);
}

Expected<Matrices> Camera::matrices(uint32_t Width, uint32_t Height) const {
  if (!Width || !Height)
    return makeError("tengine: camera needs nonzero drawable dimensions");
  if (auto Failure = validate())
    return Failure;
  auto Pose = pose(CurrentView);
  if (!Pose)
    return Pose.takeError();
  math::Matrix4 View;
  const auto *Custom = std::get_if<CustomView>(&CurrentView);
  if (Custom && Custom->ViewMatrix) {
    View = *Custom->ViewMatrix;
  } else {
    auto World =
        math::Transform{Pose->Position, Pose->Rotation, {1, 1, 1}}.matrix();
    if (!World)
      return World.takeError();
    auto Inverse = math::inverse(*World);
    if (!Inverse)
      return Inverse.takeError();
    View = *Inverse;
  }

  auto Projection = projectionMatrix(CurrentProjection, Width, Height);
  if (!Projection)
    return Projection.takeError();
  const auto ViewProjection = *Projection * View;
  if (!math::isFinite(ViewProjection))
    return makeError("tengine: camera view-projection overflow");
  return Matrices{View, *Projection, ViewProjection, Pose->Position};
}
} // namespace tengine::camera

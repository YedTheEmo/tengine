#include "tengine/Math/Math.h"

#include <algorithm>
#include <cmath>
#include <limits>
#include <numbers>

namespace tengine::math {
Vector3 operator+(Vector3 A, Vector3 B) {
  return {A.X + B.X, A.Y + B.Y, A.Z + B.Z};
}

Vector3 operator-(Vector3 A, Vector3 B) {
  return {A.X - B.X, A.Y - B.Y, A.Z - B.Z};
}

Vector3 operator*(Vector3 Value, float Scale) {
  return {Value.X * Scale, Value.Y * Scale, Value.Z * Scale};
}

float dot(Vector3 A, Vector3 B) { return A.X * B.X + A.Y * B.Y + A.Z * B.Z; }

Vector3 cross(Vector3 A, Vector3 B) {
  return {A.Y * B.Z - A.Z * B.Y, A.Z * B.X - A.X * B.Z, A.X * B.Y - A.Y * B.X};
}

bool isFinite(Vector3 Value) {
  return std::isfinite(Value.X) && std::isfinite(Value.Y) &&
         std::isfinite(Value.Z);
}

Expected<Vector3> normalized(Vector3 Value) {
  const double Length =
      std::hypot(static_cast<double>(Value.X), Value.Y, Value.Z);
  if (!isFinite(Value) || Length == 0)
    return makeError("tengine: direction must be finite and nonzero");
  return Vector3{static_cast<float>(Value.X / Length),
                 static_cast<float>(Value.Y / Length),
                 static_cast<float>(Value.Z / Length)};
}

Quaternion operator*(Quaternion L, Quaternion R) {
  return {L.W * R.X + L.X * R.W + L.Y * R.Z - L.Z * R.Y,
          L.W * R.Y - L.X * R.Z + L.Y * R.W + L.Z * R.X,
          L.W * R.Z + L.X * R.Y - L.Y * R.X + L.Z * R.W,
          L.W * R.W - L.X * R.X - L.Y * R.Y - L.Z * R.Z};
}

Expected<Quaternion> normalized(Quaternion Value) {
  const double Length =
      std::hypot(std::hypot(static_cast<double>(Value.X), Value.Y),
                 std::hypot(static_cast<double>(Value.Z), Value.W));
  if (!std::isfinite(Length) || Length == 0)
    return makeError("tengine: quaternion must be finite and nonzero");
  return Quaternion{static_cast<float>(Value.X / Length),
                    static_cast<float>(Value.Y / Length),
                    static_cast<float>(Value.Z / Length),
                    static_cast<float>(Value.W / Length)};
}

Expected<Quaternion> Quaternion::fromEulerDegrees(float Pitch, float Yaw,
                                                  float Roll) {
  if (!std::isfinite(Pitch) || !std::isfinite(Yaw) || !std::isfinite(Roll))
    return makeError("tengine: rotation angles must be finite");

  // Reduce angles before converting to half-angle radians.
  auto Half = [](float Angle) {
    return std::remainder(static_cast<double>(Angle), 360.0) *
           std::numbers::pi / 360.0;
  };
  auto Axis = [&](float Angle, Vector3 Direction) {
    const float S = static_cast<float>(std::sin(Half(Angle)));
    return Quaternion{Direction.X * S, Direction.Y * S, Direction.Z * S,
                      static_cast<float>(std::cos(Half(Angle)))};
  };

  // Compose yaw, pitch, and roll; the rightmost rotation is applied first.
  return normalized(Axis(Yaw, {0, 1, 0}) * Axis(Pitch, {1, 0, 0}) *
                    Axis(Roll, {0, 0, 1}));
}

Expected<Vector3> rotate(Quaternion Rotation, Vector3 Value) {
  auto Unit = normalized(Rotation);
  if (!Unit)
    return Unit.takeError();
  if (!isFinite(Value))
    return makeError("tengine: vector must be finite");

  // Rotate with t = 2 * cross(q.xyz, v), then v + q.w * t + cross(q.xyz, t).
  const double X = Unit->X;
  const double Y = Unit->Y;
  const double Z = Unit->Z;
  const double W = Unit->W;
  const double TwiceX = 2 * (Y * Value.Z - Z * Value.Y);
  const double TwiceY = 2 * (Z * Value.X - X * Value.Z);
  const double TwiceZ = 2 * (X * Value.Y - Y * Value.X);
  const double ResultX = Value.X + W * TwiceX + Y * TwiceZ - Z * TwiceY;
  const double ResultY = Value.Y + W * TwiceY + Z * TwiceX - X * TwiceZ;
  const double ResultZ = Value.Z + W * TwiceZ + X * TwiceY - Y * TwiceX;
  const double Limit = std::numeric_limits<float>::max();
  if (!std::isfinite(ResultX) || !std::isfinite(ResultY) ||
      !std::isfinite(ResultZ) || std::abs(ResultX) > Limit ||
      std::abs(ResultY) > Limit || std::abs(ResultZ) > Limit)
    return makeError("tengine: rotated vector overflow");
  return Vector3{static_cast<float>(ResultX), static_cast<float>(ResultY),
                 static_cast<float>(ResultZ)};
}

Matrix4 operator*(const Matrix4 &Left, const Matrix4 &Right) {
  Matrix4 Result;
  for (unsigned Col = 0; Col < 4; ++Col)
    for (unsigned Row = 0; Row < 4; ++Row) {
      double Value = 0;
      for (unsigned K = 0; K < 4; ++K)
        Value += static_cast<double>(Left.Elements[K * 4 + Row]) *
                 Right.Elements[Col * 4 + K];
      Result.Elements[Col * 4 + Row] = static_cast<float>(Value);
    }
  return Result;
}

Expected<Matrix4> inverse(const Matrix4 &Matrix) {
  if (!isFinite(Matrix))
    return makeError("tengine: cannot invert a non-finite matrix");

  // Augment the matrix with identity; elimination produces its inverse.
  double A[4][8]{};
  for (unsigned R = 0; R < 4; ++R) {
    for (unsigned C = 0; C < 4; ++C)
      A[R][C] = Matrix.Elements[C * 4 + R];
    A[R][R + 4] = 1;
  }
  for (unsigned C = 0; C < 4; ++C) {
    // Use the largest available pivot to reduce numerical error.
    unsigned Pivot = C;
    for (unsigned R = C + 1; R < 4; ++R)
      if (std::abs(A[R][C]) > std::abs(A[Pivot][C]))
        Pivot = R;
    if (A[Pivot][C] == 0)
      return makeError("tengine: singular matrix");
    for (unsigned J = 0; J < 8; ++J)
      std::swap(A[C][J], A[Pivot][J]);
    const double Scale = A[C][C];
    for (double &Value : A[C])
      Value /= Scale;

    // Eliminate this column from the other rows.
    for (unsigned R = 0; R < 4; ++R) {
      if (R == C)
        continue;
      const double Factor = A[R][C];
      for (unsigned J = 0; J < 8; ++J)
        A[R][J] -= Factor * A[C][J];
    }
  }
  Matrix4 Result;
  for (unsigned R = 0; R < 4; ++R)
    for (unsigned C = 0; C < 4; ++C) {
      const double Value = A[R][C + 4];
      if (!std::isfinite(Value) ||
          std::abs(Value) > std::numeric_limits<float>::max())
        return makeError("tengine: matrix inverse overflow");
      Result.Elements[C * 4 + R] = static_cast<float>(Value);
    }
  return Result;
}

Vector3 transformPoint(const Matrix4 &Matrix, Vector3 Point) {
  const auto &M = Matrix.Elements;
  return {M[0] * Point.X + M[4] * Point.Y + M[8] * Point.Z + M[12],
          M[1] * Point.X + M[5] * Point.Y + M[9] * Point.Z + M[13],
          M[2] * Point.X + M[6] * Point.Y + M[10] * Point.Z + M[14]};
}

bool isFinite(const Matrix4 &Matrix) {
  return std::all_of(Matrix.Elements.begin(), Matrix.Elements.end(),
                     [](float Value) { return std::isfinite(Value); });
}

Expected<Matrix4> Transform::matrix() const {
  if (!isFinite(Position) || !isFinite(Scale))
    return makeError("tengine: transform must be finite");
  auto Q = normalized(Rotation);
  if (!Q)
    return Q.takeError();

  // Build T * R * S; scale the rotation columns, then set translation.
  const float X = Q->X;
  const float Y = Q->Y;
  const float Z = Q->Z;
  const float W = Q->W;
  Matrix4 Result;
  Result.Elements = {(1 - 2 * (Y * Y + Z * Z)) * Scale.X,
                     2 * (X * Y + Z * W) * Scale.X,
                     2 * (X * Z - Y * W) * Scale.X,
                     0,
                     2 * (X * Y - Z * W) * Scale.Y,
                     (1 - 2 * (X * X + Z * Z)) * Scale.Y,
                     2 * (Y * Z + X * W) * Scale.Y,
                     0,
                     2 * (X * Z + Y * W) * Scale.Z,
                     2 * (Y * Z - X * W) * Scale.Z,
                     (1 - 2 * (X * X + Y * Y)) * Scale.Z,
                     0,
                     Position.X,
                     Position.Y,
                     Position.Z,
                     1};
  if (!isFinite(Result))
    return makeError("tengine: transform matrix overflow");
  return Result;
}

Error Transform::setEulerDegrees(float Pitch, float Yaw, float Roll) {
  auto Value = Quaternion::fromEulerDegrees(Pitch, Yaw, Roll);
  if (!Value)
    return Value.takeError();
  Rotation = *Value;
  return Error::success();
}
} // namespace tengine::math

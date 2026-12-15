//==--- Math.h MATHS                              --------------------------==//
//
// TODO: 12/9/2026 - no GLM was used, but a decision to move
// forward in next iterations would be to keep the header
// as the interface for math functions, whilst using
// glm intenally in the lib .cpp impl detail
//
//==------------------------------------------------------------------------==//

#ifndef TENGINE_MATH_MATH_H
#define TENGINE_MATH_MATH_H

#include "tengine/Support/Error.h"

#include <array>

namespace tengine::math {
struct Vector3 {
  float X = 0;
  float Y = 0;
  float Z = 0;
  bool operator==(const Vector3 &) const = default;
};

Vector3 operator+(Vector3 A, Vector3 B);
Vector3 operator-(Vector3 A, Vector3 B);
Vector3 operator*(Vector3 Value, float Scale);
float dot(Vector3 A, Vector3 B);
Vector3 cross(Vector3 A, Vector3 B);
bool isFinite(Vector3 Value);
Expected<Vector3> normalized(Vector3 Value);

struct Quaternion {
  float X = 0;
  float Y = 0;
  float Z = 0;
  float W = 1;
  bool operator==(const Quaternion &) const = default;
  static Expected<Quaternion> fromEulerDegrees(float Pitch, float Yaw,
                                               float Roll = 0);
};

Quaternion operator*(Quaternion Left, Quaternion Right);
Expected<Quaternion> normalized(Quaternion Value);
Expected<Vector3> rotate(Quaternion Rotation, Vector3 Value);

struct Matrix4 {
  std::array<float, 16> Elements = {1, 0, 0, 0, 0, 1, 0, 0,
                                    0, 0, 1, 0, 0, 0, 0, 1};
};

Matrix4 operator*(const Matrix4 &Left, const Matrix4 &Right);
Expected<Matrix4> inverse(const Matrix4 &Matrix);
Vector3 transformPoint(const Matrix4 &Matrix, Vector3 Point);
bool isFinite(const Matrix4 &Matrix);

struct Transform {
  Vector3 Position;
  Quaternion Rotation;
  Vector3 Scale = {1, 1, 1};
  Expected<Matrix4> matrix() const;
  Error setEulerDegrees(float Pitch, float Yaw, float Roll = 0);
};
} // namespace tengine::math

#endif // TENGINE_MATH_MATH_H

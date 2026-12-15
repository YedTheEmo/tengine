//==----------------------- Normals.h - Mesh normals -----------------------==//
//
// Normalize existing normals or generate flat triangle normals.
//
//==------------------------------------------------------------------------==//

#ifndef TENGINE_MATH_NORMALS_H
#define TENGINE_MATH_NORMALS_H

#include "tengine/Math/Math.h"

#include <cmath>
#include <cstdint>
#include <limits>
#include <vector>

namespace tengine::math {
template <typename VertexT>
Error prepareNormals(std::vector<VertexT> &Vertices,
                     std::vector<uint32_t> &Indices, bool AllowMissing = true) {
  const size_t Count = Indices.empty() ? Vertices.size() : Indices.size();
  if (!Count || Count % 3 || Count > std::numeric_limits<uint32_t>::max())
    return makeError(
        "tengine: normals require a nonempty 32-bit triangle list");

  // Normals must be present for every vertex or missing for every vertex.
  size_t Missing = 0;
  for (const auto &V : Vertices) {
    const Vector3 N{V.Normal[0], V.Normal[1], V.Normal[2]};
    if (!isFinite(N) ||
        !isFinite(Vector3{V.Position[0], V.Position[1], V.Position[2]}))
      return makeError("tengine: non-finite normal or position");
    if (N == Vector3{})
      ++Missing;
  }
  for (auto Index : Indices)
    if (Index >= Vertices.size())
      return makeError("tengine: normal index outside vertex data");
  if (Missing && (Missing != Vertices.size() || !AllowMissing))
    return makeError(
        "tengine: normals must be supplied for every vertex and be nonzero");

  if (!Missing) {
    for (auto &V : Vertices) {
      auto N = normalized(Vector3{V.Normal[0], V.Normal[1], V.Normal[2]});
      if (!N)
        return N.takeError();
      V.Normal = {N->X, N->Y, N->Z};
    }
    return Error::success();
  }

  // Duplicate triangle vertices so each face can have its own flat normal.
  std::vector<VertexT> Expanded;
  Expanded.reserve(Count);
  for (size_t I = 0; I < Count; I += 3) {
    const auto &A = Vertices[Indices.empty() ? I : Indices[I]];
    const auto &B = Vertices[Indices.empty() ? I + 1 : Indices[I + 1]];
    const auto &C = Vertices[Indices.empty() ? I + 2 : Indices[I + 2]];
    double U[3], V[3];
    for (size_t J = 0; J < 3; ++J) {
      U[J] = static_cast<double>(B.Position[J]) - A.Position[J];
      V[J] = static_cast<double>(C.Position[J]) - A.Position[J];
    }
    const double X = U[1] * V[2] - U[2] * V[1];
    const double Y = U[2] * V[0] - U[0] * V[2];
    const double Z = U[0] * V[1] - U[1] * V[0];
    const double Length = std::hypot(X, Y, Z);
    const std::array<float, 3> N =
        Length == 0 ? std::array<float, 3>{0, 0, 1}
                    : std::array<float, 3>{static_cast<float>(X / Length),
                                           static_cast<float>(Y / Length),
                                           static_cast<float>(Z / Length)};
    for (auto Vertex : {A, B, C}) {
      Vertex.Normal = N;
      Expanded.push_back(Vertex);
    }
  }
  Vertices = std::move(Expanded);
  if (!Indices.empty())
    for (size_t I = 0; I < Count; ++I)
      Indices[I] = static_cast<uint32_t>(I);
  return Error::success();
}
} // namespace tengine::math

#endif // TENGINE_MATH_NORMALS_H

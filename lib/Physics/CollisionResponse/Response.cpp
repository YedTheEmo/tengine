#include "tengine/Physics/CollisionResponse/Response.h"

#include <algorithm>
#include <cmath>
#include <limits>

namespace tengine::physics {

static double length(math::Vector3 Value) {
  return std::hypot(double(Value.X), double(Value.Y), double(Value.Z));
}

static double dotDouble(math::Vector3 A, math::Vector3 B) {
  return double(A.X) * B.X + double(A.Y) * B.Y + double(A.Z) * B.Z;
}

static Expected<math::Vector3> vector(double X, double Y, double Z) {
  const double Limit = std::numeric_limits<float>::max();
  if (!std::isfinite(X) || !std::isfinite(Y) || !std::isfinite(Z) ||
      std::abs(X) > Limit || std::abs(Y) > Limit || std::abs(Z) > Limit)
    return makeError("tengine: collision response exceeds numeric limits");
  return math::Vector3{static_cast<float>(X), static_cast<float>(Y),
                       static_cast<float>(Z)};
}

static Expected<math::Vector3> slide(math::Vector3 Input,
                                     const std::vector<math::Vector3> &Planes) {
  const double Tolerance = std::max(1.0, length(Input)) * 1e-6;
  auto Feasible = [&](math::Vector3 Value) {
    return std::all_of(Planes.begin(), Planes.end(), [&](math::Vector3 Normal) {
      return dotDouble(Value, Normal) >= -Tolerance;
    });
  };
  if (Feasible(Input))
    return Input;
  math::Vector3 Best;
  double BestDistance = dotDouble(Input, Input);
  auto Consider = [&](math::Vector3 Candidate) {
    if (!Feasible(Candidate))
      return;
    const double X = double(Candidate.X) - Input.X;
    const double Y = double(Candidate.Y) - Input.Y;
    const double Z = double(Candidate.Z) - Input.Z;
    const double Distance = X * X + Y * Y + Z * Z;
    if (Distance < BestDistance) {
      Best = Candidate;
      BestDistance = Distance;
    }
  };

  // Choose the feasible projection closest to the requested movement.
  for (size_t I = 0; I < Planes.size(); ++I) {
    const auto Normal = Planes[I];
    const double Into = dotDouble(Input, Normal);
    auto OnPlane = vector(double(Input.X) - Normal.X * Into,
                          double(Input.Y) - Normal.Y * Into,
                          double(Input.Z) - Normal.Z * Into);
    if (!OnPlane)
      return OnPlane.takeError();
    Consider(*OnPlane);
    for (size_t J = 0; J < I; ++J) {
      const auto Cross = math::cross(Normal, Planes[J]);
      if (length(Cross) <= 1e-6)
        continue;
      auto Crease = math::normalized(Cross);
      if (!Crease)
        return Crease.takeError();
      const double Along = dotDouble(Input, *Crease);
      auto OnCrease =
          vector(Crease->X * Along, Crease->Y * Along, Crease->Z * Along);
      if (!OnCrease)
        return OnCrease.takeError();
      Consider(*OnCrease);
    }
  }
  return Best;
}

Expected<Response> resolve(const World &World, const Shape &Shape,
                           const math::Transform &Pose,
                           math::Vector3 Displacement,
                           const ResponseOptions &Options,
                           const QueryOptions &Query) {
  if ((Options.Mode != ResponseMode::Stop &&
       Options.Mode != ResponseMode::Slide) ||
      !Options.MaxIterations || !std::isfinite(Options.ContactMargin) ||
      Options.ContactMargin < 0 || !math::isFinite(Displacement))
    return makeError(
        "tengine: invalid collision response options or displacement");
  Response Result;
  Result.ResolvedPose = Pose;
  auto Contacts = World.overlap(Shape, Result.ResolvedPose, Query);
  if (!Contacts)
    return Contacts.takeError();

  // Resolve initial penetration before sweeping the requested displacement.
  for (uint32_t I = 0; I < Options.MaxIterations; ++I) {
    Result.Contacts.insert(Result.Contacts.end(), Contacts->begin(),
                           Contacts->end());
    const auto Deepest =
        std::max_element(Contacts->begin(), Contacts->end(),
                         [](const Contact &A, const Contact &B) {
                           return A.PenetrationDepth < B.PenetrationDepth;
                         });
    if (Deepest == Contacts->end() ||
        Deepest->PenetrationDepth <= Options.ContactMargin)
      break;
    const double Distance =
        double(Deepest->PenetrationDepth) + Options.ContactMargin;
    auto Position = vector(
        double(Result.ResolvedPose.Position.X) + Deepest->Normal.X * Distance,
        double(Result.ResolvedPose.Position.Y) + Deepest->Normal.Y * Distance,
        double(Result.ResolvedPose.Position.Z) + Deepest->Normal.Z * Distance);
    if (!Position)
      return Position.takeError();
    Result.ResolvedPose.Position = *Position;
    Contacts = World.overlap(Shape, Result.ResolvedPose, Query);
    if (!Contacts)
      return Contacts.takeError();
  }
  if (std::any_of(Contacts->begin(), Contacts->end(),
                  [&](const Contact &Contact) {
                    return Contact.PenetrationDepth > Options.ContactMargin;
                  }))
    return makeError(
        "tengine: initial penetration could not be resolved within the iteration limit");

  // Sweep the remaining movement, then stop or slide at each contact.
  math::Vector3 Remaining = Displacement;
  std::vector<math::Vector3> Planes;
  for (uint32_t I = 0; I < Options.MaxIterations; ++I) {
    const double Distance = length(Remaining);
    if (Distance <= 1e-6)
      break;
    auto Hit = World.sweep(Shape, Result.ResolvedPose, Remaining, Query);
    if (!Hit)
      return Hit.takeError();
    if (!*Hit) {
      Result.ResolvedPose.Position = Result.ResolvedPose.Position + Remaining;
      Remaining = {};
      break;
    }
    const auto &Collision = **Hit;
    Result.Contacts.push_back(Collision.Collision);

    // Stop short of the hit by the contact margin.
    const double Fraction = std::clamp(double(Collision.Fraction) -
                                           Options.ContactMargin / Distance,
                                       0.0, 1.0);
    auto Position =
        vector(double(Result.ResolvedPose.Position.X) + Remaining.X * Fraction,
               double(Result.ResolvedPose.Position.Y) + Remaining.Y * Fraction,
               double(Result.ResolvedPose.Position.Z) + Remaining.Z * Fraction);
    if (!Position)
      return Position.takeError();
    Result.ResolvedPose.Position = *Position;
    if (Options.Mode == ResponseMode::Stop)
      break;
    auto Tail =
        vector(Remaining.X * (1 - Fraction), Remaining.Y * (1 - Fraction),
               Remaining.Z * (1 - Fraction));
    if (!Tail)
      return Tail.takeError();
    const auto Normal = Collision.Collision.Normal;
    if (std::none_of(Planes.begin(), Planes.end(), [&](math::Vector3 Existing) {
          return dotDouble(Existing, Normal) > 1 - 1e-5;
        }))
      Planes.push_back(Normal);
    auto Projected = slide(*Tail, Planes);
    if (!Projected)
      return Projected.takeError();
    const double Change = std::hypot(double(Projected->X) - Tail->X,
                                     double(Projected->Y) - Tail->Y,
                                     double(Projected->Z) - Tail->Z);
    Remaining = *Projected;
    if (Fraction * Distance <= 1e-6 && Change <= 1e-6)
      break;
  }

  auto Applied =
      vector(double(Result.ResolvedPose.Position.X) - Pose.Position.X,
             double(Result.ResolvedPose.Position.Y) - Pose.Position.Y,
             double(Result.ResolvedPose.Position.Z) - Pose.Position.Z);
  if (!Applied)
    return Applied.takeError();
  auto Unapplied = vector(double(Displacement.X) - Applied->X,
                          double(Displacement.Y) - Applied->Y,
                          double(Displacement.Z) - Applied->Z);
  if (!Unapplied)
    return Unapplied.takeError();
  Result.AppliedDisplacement = *Applied;
  Result.RemainingDisplacement = *Unapplied;
  return Result;
}
} // namespace tengine::physics

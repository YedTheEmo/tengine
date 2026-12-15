#include "tengine/Physics/CollisionDetection/World.h"

#include "tengine/Assets/AssetManager.h"

#include <Jolt/Jolt.h>

#include <Jolt/Core/Factory.h>
#include <Jolt/Physics/Body/BodyCreationSettings.h>
#include <Jolt/Physics/Body/BodyFilter.h>
#include <Jolt/Physics/Body/BodyLock.h>
#include <Jolt/Physics/Collision/CastResult.h>
#include <Jolt/Physics/Collision/CollideShape.h>
#include <Jolt/Physics/Collision/CollisionCollectorImpl.h>
#include <Jolt/Physics/Collision/NarrowPhaseQuery.h>
#include <Jolt/Physics/Collision/RayCast.h>
#include <Jolt/Physics/Collision/Shape/BoxShape.h>
#include <Jolt/Physics/Collision/Shape/CapsuleShape.h>
#include <Jolt/Physics/Collision/Shape/MeshShape.h>
#include <Jolt/Physics/Collision/Shape/SphereShape.h>
#include <Jolt/Physics/Collision/ShapeCast.h>
#include <Jolt/Physics/PhysicsSystem.h>
#include <Jolt/RegisterTypes.h>

#include <algorithm>
#include <atomic>
#include <cmath>
#include <limits>
#include <mutex>
#include <tuple>
#include <type_traits>
#include <unordered_map>
#include <utility>

namespace tengine::physics {

static JPH::Vec3 toJolt(math::Vector3 Value) {
  return {Value.X, Value.Y, Value.Z};
}

template <typename T> static math::Vector3 fromJolt(const T &Value) {
  return {static_cast<float>(Value.GetX()), static_cast<float>(Value.GetY()),
          static_cast<float>(Value.GetZ())};
}

namespace {
struct RuntimeControl {
  std::mutex Mutex;
  uint64_t Users = 0;
  std::unique_ptr<JPH::Factory> Factory;
};
} // namespace

static RuntimeControl &runtimeControl() {
  static RuntimeControl Control;
  return Control;
}

namespace {
struct Runtime {
  ~Runtime() {
    auto &Control = runtimeControl();
    std::lock_guard Lock(Control.Mutex);
    --Control.Users;
    if (Control.Users == 0) {
      JPH::UnregisterTypes();
      JPH::Factory::sInstance = nullptr;
      Control.Factory.reset();
    }
  }
};
} // namespace

static Expected<std::shared_ptr<Runtime>> acquireRuntime() {
  auto &Control = runtimeControl();
  std::lock_guard Lock(Control.Mutex);

  // Register Jolt types once; collision worlds share this runtime lifetime.
  if (!Control.Users) {
    if (JPH::Factory::sInstance)
      return makeError("tengine: Jolt factory is owned by another runtime");
    JPH::RegisterDefaultAllocator();
    Control.Factory = std::make_unique<JPH::Factory>();
    JPH::Factory::sInstance = Control.Factory.get();
    JPH::RegisterTypes();
  }
  ++Control.Users;
  return std::make_shared<Runtime>();
}

static uint64_t nextOwner() {
  static std::atomic<uint64_t> Next{0};
  auto Current = Next.load();
  while (Current != std::numeric_limits<uint64_t>::max())
    if (Next.compare_exchange_weak(Current, Current + 1))
      return Current + 1;
  return 0;
}

static Expected<math::Transform> rigidPose(const math::Transform &Pose) {
  if (!math::isFinite(Pose.Position) || Pose.Scale != math::Vector3{1, 1, 1})
    return makeError(
        "tengine: collider poses require finite positions and unit scale");
  auto Rotation = math::normalized(Pose.Rotation);
  if (!Rotation)
    return Rotation.takeError();
  return math::Transform{Pose.Position, *Rotation, {1, 1, 1}};
}

static JPH::Quat toJolt(math::Quaternion Value) {
  return {Value.X, Value.Y, Value.Z, Value.W};
}

static JPH::RMat44 worldTransform(const math::Transform &Pose) {
  return JPH::RMat44::sRotationTranslation(toJolt(Pose.Rotation),
                                           JPH::RVec3(toJolt(Pose.Position)));
}

static Expected<JPH::ShapeRefC> makeShape(const Shape &Shape) {
  return std::visit(
      [](const auto &Value) -> Expected<JPH::ShapeRefC> {
        using T = std::decay_t<decltype(Value)>;
        if constexpr (std::is_same_v<T, TriangleMesh>) {
          const auto Count = Value.Indices.empty() ? Value.Positions.size()
                                                   : Value.Indices.size();
          if (Value.Positions.empty() || !Count || Count % 3 ||
              Count > std::numeric_limits<uint32_t>::max() ||
              Value.Positions.size() > std::numeric_limits<uint32_t>::max())
            return makeError(
                "tengine: collision mesh needs a 32-bit triangle list");
          for (const auto Position : Value.Positions)
            if (!math::isFinite(Position))
              return makeError("tengine: non-finite collision mesh vertex");
          for (const auto Index : Value.Indices)
            if (Index >= Value.Positions.size())
              return makeError(
                  "tengine: collision mesh index exceeds vertex bounds");
          JPH::TriangleList Triangles;
          Triangles.reserve(Count / 3);
          for (size_t I = 0; I < Count; I += 3) {
            const auto A =
                Value.Positions[Value.Indices.empty() ? I : Value.Indices[I]];
            const auto B =
                Value.Positions[Value.Indices.empty() ? I + 1
                                                      : Value.Indices[I + 1]];
            const auto C =
                Value.Positions[Value.Indices.empty() ? I + 2
                                                      : Value.Indices[I + 2]];
            const double UX = double(B.X) - A.X;
            const double UY = double(B.Y) - A.Y;
            const double UZ = double(B.Z) - A.Z;
            const double VX = double(C.X) - A.X;
            const double VY = double(C.Y) - A.Y;
            const double VZ = double(C.Z) - A.Z;
            const double X = UY * VZ - UZ * VY;
            const double Y = UZ * VX - UX * VZ;
            const double Z = UX * VY - UY * VX;
            const double Area = X * X + Y * Y + Z * Z;
            if (!std::isfinite(Area) ||
                Area > std::numeric_limits<float>::max())
              return makeError(
                  "tengine: collision triangle exceeds numeric limits");
            if (Area > 0)
              Triangles.emplace_back(toJolt(A), toJolt(B), toJolt(C));
          }
          if (Triangles.empty())
            return makeError(
                "tengine: collision mesh contains no usable triangles");
          auto Result = JPH::MeshShapeSettings(Triangles).Create();
          if (Result.HasError())
            return makeError("tengine: collision mesh: " +
                             std::string(Result.GetError()));
          return JPH::ShapeRefC(Result.Get());
        } else if constexpr (std::is_same_v<T, Box>) {
          if (!math::isFinite(Value.HalfExtents) || Value.HalfExtents.X <= 0 ||
              Value.HalfExtents.Y <= 0 || Value.HalfExtents.Z <= 0)
            return makeError(
                "tengine: box half extents must be finite and positive");
          auto Result =
              JPH::BoxShapeSettings(toJolt(Value.HalfExtents), 0).Create();
          if (Result.HasError())
            return makeError("tengine: collision box: " +
                             std::string(Result.GetError()));
          return JPH::ShapeRefC(Result.Get());
        } else {
          if (!std::isfinite(Value.Radius) || Value.Radius <= 0)
            return makeError(
                "tengine: collision radius must be finite and positive");
          if constexpr (std::is_same_v<T, Capsule>) {
            if (!std::isfinite(Value.HalfHeight) || Value.HalfHeight < 0 ||
                !std::isfinite(Value.HalfHeight + Value.Radius))
              return makeError("tengine: invalid capsule half height");
            if (Value.HalfHeight > 0) {
              auto Result =
                  JPH::CapsuleShapeSettings(Value.HalfHeight, Value.Radius)
                      .Create();
              if (Result.HasError())
                return makeError("tengine: collision capsule: " +
                                 std::string(Result.GetError()));
              return JPH::ShapeRefC(Result.Get());
            }
          }
          auto Result = JPH::SphereShapeSettings(Value.Radius).Create();
          if (Result.HasError())
            return makeError("tengine: collision sphere: " +
                             std::string(Result.GetError()));
          return JPH::ShapeRefC(Result.Get());
        }
      },
      Shape);
}

namespace {
struct BroadPhase final : JPH::BroadPhaseLayerInterface {
  JPH::uint GetNumBroadPhaseLayers() const override { return 1; }

  JPH::BroadPhaseLayer GetBroadPhaseLayer(JPH::ObjectLayer) const override {
    return JPH::BroadPhaseLayer(0);
  }
#if defined(JPH_EXTERNAL_PROFILE) || defined(JPH_PROFILE_ENABLED)
  const char *GetBroadPhaseLayerName(JPH::BroadPhaseLayer) const override {
    return "World";
  }
#endif
};

struct BroadFilter final : JPH::ObjectVsBroadPhaseLayerFilter {
  bool ShouldCollide(JPH::ObjectLayer, JPH::BroadPhaseLayer) const override {
    return true;
  }
};

struct PairFilter final : JPH::ObjectLayerPairFilter {
  bool ShouldCollide(JPH::ObjectLayer, JPH::ObjectLayer) const override {
    return false;
  }
};
} // namespace

struct World::Impl {
  struct Slot {
    JPH::BodyID Body;
    math::Transform Pose;
    uint32_t Generation = 1;
    bool Active = false;
  };

  std::shared_ptr<Runtime> Lifetime;
  BroadPhase Broad;
  BroadFilter BroadPairs;
  PairFilter Pairs;
  JPH::PhysicsSystem Physics;
  uint64_t Owner = 0;
  std::vector<Slot> Slots;
  std::unordered_map<uint32_t, uint32_t> BodySlots;

  Impl(std::shared_ptr<Runtime> Lifetime, uint64_t Owner)
      : Lifetime(std::move(Lifetime)), Owner(Owner) {
    Physics.Init(65536, 0, 65536, 65536, Broad, BroadPairs, Pairs);
  }

  ~Impl() {
    for (const auto &Slot : Slots)
      if (Slot.Active) {
        Physics.GetBodyInterface().RemoveBody(Slot.Body);
        Physics.GetBodyInterface().DestroyBody(Slot.Body);
      }
  }

  bool contains(ColliderHandle Handle) const {
    return Handle.Owner == Owner && Handle.Index < Slots.size() &&
           Slots[Handle.Index].Active &&
           Slots[Handle.Index].Generation == Handle.Generation;
  }

  Expected<JPH::BodyID> ignored(const QueryOptions &Options) const {
    if (!Options.Ignore)
      return JPH::BodyID{};
    if (!contains(*Options.Ignore))
      return makeError("tengine: query ignore handle is stale or foreign");
    return Slots[Options.Ignore->Index].Body;
  }

  Expected<ColliderHandle> handle(JPH::BodyID Body) const {
    const auto Found = BodySlots.find(Body.GetIndexAndSequenceNumber());
    if (Found == BodySlots.end())
      return makeError("tengine: query returned an unknown collider");
    ColliderHandle Result;
    Result.Owner = Owner;
    Result.Index = Found->second;
    Result.Generation = Slots[Result.Index].Generation;
    return Result;
  }

  Expected<Contact> contact(const JPH::CollideShapeResult &Hit,
                            math::Vector3 Base) const {
    auto Collider = handle(Hit.mBodyID2);
    if (!Collider)
      return Collider.takeError();
    const auto Position = Base + fromJolt(Hit.mContactPointOn2);
    if (!math::isFinite(Position) || !std::isfinite(Hit.mPenetrationDepth))
      return makeError("tengine: collision contact exceeds numeric limits");
    auto Normal = math::normalized(fromJolt(-Hit.mPenetrationAxis));
    if (!Normal) {
      JPH::BodyLockRead Lock(Physics.GetBodyLockInterface(), Hit.mBodyID2);
      if (!Lock.Succeeded())
        return makeError("tengine: contact collider disappeared");
      Normal =
          math::normalized(fromJolt(Lock.GetBody().GetWorldSpaceSurfaceNormal(
              Hit.mSubShapeID2, JPH::RVec3(toJolt(Position)))));
      if (!Normal)
        return makeError("tengine: collision query produced an invalid normal");
    }
    return Contact{*Collider, Position, *Normal,
                   std::max(0.0f, Hit.mPenetrationDepth)};
  }
};

Expected<std::unique_ptr<World>> World::create() {
  const auto Owner = nextOwner();
  if (!Owner)
    return makeError("tengine: collision world identity capacity exhausted");
  auto Lifetime = acquireRuntime();
  if (!Lifetime)
    return Lifetime.takeError();
  return std::unique_ptr<World>(
      new World(std::make_unique<Impl>(std::move(*Lifetime), Owner)));
}

World::World(std::unique_ptr<Impl> State) : State(std::move(State)) {}

World::~World() = default;

Expected<ColliderHandle> World::add(const Shape &Shape,
                                    const math::Transform &Pose) {
  auto Rigid = rigidPose(Pose);
  if (!Rigid)
    return Rigid.takeError();
  auto Created = makeShape(Shape);
  if (!Created)
    return Created.takeError();
  size_t Index = 0;
  while (
      Index < State->Slots.size() &&
      (State->Slots[Index].Active ||
       State->Slots[Index].Generation == std::numeric_limits<uint32_t>::max()))
    ++Index;
  if (Index == State->Slots.size()) {
    if (Index >= std::numeric_limits<uint32_t>::max())
      return makeError("tengine: collider handle capacity exhausted");
    State->Slots.emplace_back();
  }

  // Register static bodies for queries; game code supplies movement.
  JPH::BodyCreationSettings Settings(
      Created->GetPtr(), JPH::RVec3(toJolt(Rigid->Position)),
      toJolt(Rigid->Rotation), JPH::EMotionType::Static, 0);
  const auto Body = State->Physics.GetBodyInterface().CreateAndAddBody(
      Settings, JPH::EActivation::DontActivate);
  if (Body.IsInvalid())
    return makeError("tengine: cannot allocate collider body");

  auto &Slot = State->Slots[Index];
  Slot.Body = Body;
  Slot.Pose = *Rigid;
  Slot.Active = true;
  State->BodySlots.emplace(Body.GetIndexAndSequenceNumber(),
                           static_cast<uint32_t>(Index));
  ColliderHandle Result;
  Result.Owner = State->Owner;
  Result.Index = static_cast<uint32_t>(Index);
  Result.Generation = Slot.Generation;
  return Result;
}

Expected<ColliderHandle> World::addModel(assets::ModelHandle Model,
                                         const assets::AssetManager &Assets,
                                         const math::Transform &Pose) {
  auto Rigid = rigidPose(Pose);
  if (!Rigid)
    return Rigid.takeError();
  auto Resource = Assets.model(Model);
  if (!Resource)
    return Resource.takeError();

  // Apply part placements when flattening model collision geometry.
  TriangleMesh Geometry;
  for (const auto &Part : (*Resource)->Parts) {
    const auto &M = Part.Placement.Elements;
    auto Inverse = math::inverse(Part.Placement);
    if (!Inverse || M[3] != 0 || M[7] != 0 || M[11] != 0 || M[15] != 1)
      return makeError(
          "tengine: model collision requires invertible affine part transforms");
    auto Mesh = Assets.mesh(Part.Mesh);
    if (!Mesh)
      return Mesh.takeError();
    const auto &Data = **Mesh;
    const auto Count =
        Data.Indices.empty() ? Data.Vertices.size() : Data.Indices.size();
    if (!Count || Count % 3 ||
        Count >
            std::numeric_limits<uint32_t>::max() - Geometry.Positions.size())
      return makeError("tengine: collision model exceeds triangle limits");
    for (size_t I = 0; I < Count; ++I) {
      const auto Index = Data.Indices.empty() ? I : Data.Indices[I];
      if (Index >= Data.Vertices.size())
        return makeError("tengine: collision model contains an invalid index");
      const auto &V = Data.Vertices[Index].Position;
      const auto Position =
          math::transformPoint(Part.Placement, {V[0], V[1], V[2]});
      if (!math::isFinite(Position))
        return makeError("tengine: collision model vertex overflow");
      Geometry.Positions.push_back(Position);
    }
  }
  return add(Geometry, *Rigid);
}

bool World::contains(ColliderHandle Collider) const {
  return State->contains(Collider);
}

Error World::remove(ColliderHandle Collider) {
  if (!contains(Collider))
    return makeError("tengine: invalid collider handle");
  auto &Slot = State->Slots[Collider.Index];
  State->Physics.GetBodyInterface().RemoveBody(Slot.Body);
  State->Physics.GetBodyInterface().DestroyBody(Slot.Body);
  State->BodySlots.erase(Slot.Body.GetIndexAndSequenceNumber());
  Slot.Active = false;
  if (Slot.Generation < std::numeric_limits<uint32_t>::max())
    ++Slot.Generation;
  return Error::success();
}

Error World::setTransform(ColliderHandle Collider,
                          const math::Transform &Pose) {
  if (!contains(Collider))
    return makeError("tengine: invalid collider handle");
  auto Rigid = rigidPose(Pose);
  if (!Rigid)
    return Rigid.takeError();
  auto &Slot = State->Slots[Collider.Index];
  State->Physics.GetBodyInterface().SetPositionAndRotation(
      Slot.Body, JPH::RVec3(toJolt(Rigid->Position)), toJolt(Rigid->Rotation),
      JPH::EActivation::DontActivate);
  Slot.Pose = *Rigid;
  return Error::success();
}

Expected<math::Transform> World::transform(ColliderHandle Collider) const {
  if (!contains(Collider))
    return makeError("tengine: invalid collider handle");
  return State->Slots[Collider.Index].Pose;
}

Expected<std::optional<RayHit>>
World::raycast(const Ray &Ray, const QueryOptions &Options) const {
  auto Direction = math::normalized(Ray.Direction);
  if (!Direction || !math::isFinite(Ray.Origin) ||
      !std::isfinite(Ray.MaxDistance) || Ray.MaxDistance <= 0 ||
      !math::isFinite(*Direction * Ray.MaxDistance))
    return makeError("tengine: invalid collision ray");
  auto Ignored = State->ignored(Options);
  if (!Ignored)
    return Ignored.takeError();
  const JPH::IgnoreSingleBodyFilter Filter(*Ignored);
  const JPH::RRayCast Cast(JPH::RVec3(toJolt(Ray.Origin)),
                           toJolt(*Direction * Ray.MaxDistance));
  JPH::RayCastSettings Settings;
  Settings.mBackFaceModeTriangles = JPH::EBackFaceMode::CollideWithBackFaces;
  JPH::ClosestHitCollisionCollector<JPH::CastRayCollector> Hit;
  State->Physics.GetNarrowPhaseQuery().CastRay(Cast, Settings, Hit, {}, {},
                                               Filter);
  if (!Hit.HadHit())
    return std::optional<RayHit>{};
  const auto &Found = Hit.mHit;
  auto Collider = State->handle(Found.mBodyID);
  if (!Collider)
    return Collider.takeError();
  const auto Point = Cast.GetPointOnRay(Found.mFraction);
  math::Vector3 Normal = *Direction * -1;
  if (Found.mFraction > 0) {
    JPH::BodyLockRead Lock(State->Physics.GetBodyLockInterface(),
                           Found.mBodyID);
    if (!Lock.Succeeded())
      return makeError("tengine: ray collider disappeared");
    auto Unit = math::normalized(fromJolt(
        Lock.GetBody().GetWorldSpaceSurfaceNormal(Found.mSubShapeID2, Point)));
    if (!Unit)
      return Unit.takeError();
    Normal = math::dot(*Unit, *Direction) > 0 ? *Unit * -1 : *Unit;
  }
  const auto Position = fromJolt(Point);
  if (!math::isFinite(Position))
    return makeError("tengine: ray contact exceeds numeric limits");
  return std::optional<RayHit>{
      RayHit{*Collider, Position, Normal, Ray.MaxDistance * Found.mFraction}};
}

Expected<std::vector<Contact>>
World::overlap(const Shape &Shape, const math::Transform &Pose,
               const QueryOptions &Options) const {
  if (std::holds_alternative<TriangleMesh>(Shape))
    return makeError(
        "tengine: overlap queries require a box, sphere or capsule");
  auto Rigid = rigidPose(Pose);
  if (!Rigid)
    return Rigid.takeError();
  auto Query = makeShape(Shape);
  if (!Query)
    return Query.takeError();
  auto Ignored = State->ignored(Options);
  if (!Ignored)
    return Ignored.takeError();
  const JPH::IgnoreSingleBodyFilter Filter(*Ignored);
  const auto Transform =
      worldTransform(*Rigid).PreTranslated((*Query)->GetCenterOfMass());
  JPH::CollideShapeSettings Settings;
  Settings.mBackFaceMode = JPH::EBackFaceMode::CollideWithBackFaces;
  JPH::AllHitCollisionCollector<JPH::CollideShapeCollector> Hits;
  State->Physics.GetNarrowPhaseQuery().CollideShape(
      Query->GetPtr(), JPH::Vec3::sReplicate(1), Transform, Settings,
      JPH::RVec3(toJolt(Rigid->Position)), Hits, {}, {}, Filter);
  std::vector<Contact> Result;
  for (const auto &Hit : Hits.mHits) {
    if (Hit.mPenetrationDepth < 0)
      continue;
    auto Contact = State->contact(Hit, Rigid->Position);
    if (!Contact)
      return Contact.takeError();
    Result.push_back(*Contact);
  }
  std::sort(
      Result.begin(), Result.end(), [](const Contact &A, const Contact &B) {
        return std::tie(A.Collider.Index, A.Collider.Generation, A.Position.X,
                        A.Position.Y, A.Position.Z, A.Normal.X, A.Normal.Y,
                        A.Normal.Z, A.PenetrationDepth) <
               std::tie(B.Collider.Index, B.Collider.Generation, B.Position.X,
                        B.Position.Y, B.Position.Z, B.Normal.X, B.Normal.Y,
                        B.Normal.Z, B.PenetrationDepth);
      });
  return Result;
}

Expected<std::optional<SweepHit>>
World::sweep(const Shape &Shape, const math::Transform &Pose,
             math::Vector3 Displacement, const QueryOptions &Options) const {
  if (std::holds_alternative<TriangleMesh>(Shape))
    return makeError("tengine: sweeps require a box, sphere or capsule");
  if (!math::isFinite(Displacement))
    return makeError("tengine: sweep displacement must be finite");
  auto Rigid = rigidPose(Pose);
  if (!Rigid)
    return Rigid.takeError();
  if (!math::isFinite(Rigid->Position + Displacement))
    return makeError("tengine: sweep end position exceeds numeric limits");
  if (Displacement == math::Vector3{}) {
    auto Contacts = overlap(Shape, Pose, Options);
    if (!Contacts)
      return Contacts.takeError();
    if (Contacts->empty())
      return std::optional<SweepHit>{};
    const auto Deepest =
        std::max_element(Contacts->begin(), Contacts->end(),
                         [](const Contact &A, const Contact &B) {
                           return A.PenetrationDepth < B.PenetrationDepth;
                         });
    return std::optional<SweepHit>{SweepHit{*Deepest, 0}};
  }
  auto Query = makeShape(Shape);
  if (!Query)
    return Query.takeError();
  auto Ignored = State->ignored(Options);
  if (!Ignored)
    return Ignored.takeError();
  const JPH::IgnoreSingleBodyFilter Filter(*Ignored);
  const auto Cast = JPH::RShapeCast::sFromWorldTransform(
      Query->GetPtr(), JPH::Vec3::sReplicate(1), worldTransform(*Rigid),
      toJolt(Displacement));
  JPH::ShapeCastSettings Settings;
  Settings.mBackFaceModeTriangles = JPH::EBackFaceMode::CollideWithBackFaces;
  Settings.mReturnDeepestPoint = true;
  Settings.mActiveEdgeMovementDirection = toJolt(Displacement);
  JPH::AllHitCollisionCollector<JPH::CastShapeCollector> Hits;
  State->Physics.GetNarrowPhaseQuery().CastShape(
      Cast, Settings, JPH::RVec3(toJolt(Rigid->Position)), Hits, {}, {},
      Filter);
  std::optional<SweepHit> Result;
  for (const auto &Hit : Hits.mHits) {
    if (!std::isfinite(Hit.mFraction) || Hit.mFraction < 0 || Hit.mFraction > 1)
      return makeError("tengine: invalid collision sweep fraction");
    auto Contact = State->contact(Hit, Rigid->Position);
    if (!Contact)
      return Contact.takeError();
    if (Hit.mFraction > 0)
      Contact->PenetrationDepth = 0;
    if (Hit.mFraction == 0 && Contact->PenetrationDepth <= 1e-6f &&
        math::dot(Contact->Normal, Displacement) >= 0)
      continue;
    if (!Result || Hit.mFraction < Result->Fraction ||
        (Hit.mFraction == Result->Fraction &&
         Contact->PenetrationDepth > Result->Collision.PenetrationDepth))
      Result = SweepHit{*Contact, Hit.mFraction};
  }
  return Result;
}
} // namespace tengine::physics

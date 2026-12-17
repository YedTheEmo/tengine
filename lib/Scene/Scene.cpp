#include "tengine/Scene/Scene.h"

#include "SceneAccess.h"

#include <algorithm>
#include <atomic>
#include <cmath>
#include <limits>
#include <map>
#include <random>
#include <set>
#include <tuple>
#include <type_traits>
#include <utility>

namespace tengine::scene {

static Expected<math::Transform> checked(const math::Transform &Value) {
  auto Matrix = Value.matrix();
  if (!Matrix)
    return Matrix.takeError();
  auto Rotation = math::normalized(Value.Rotation);
  if (!Rotation)
    return Rotation.takeError();
  return math::Transform{Value.Position, *Rotation, Value.Scale};
}

static bool tint(const std::array<float, 4> &Tint) {
  return std::all_of(Tint.begin(), Tint.end(),
                     [](float Value) { return std::isfinite(Value); });
}

static math::Quaternion interpolate(math::Quaternion A, math::Quaternion B,
                                    float Alpha) {
  double Dot = double(A.X) * B.X + double(A.Y) * B.Y + double(A.Z) * B.Z +
               double(A.W) * B.W;

  // Use the shortest quaternion path; q and -q represent the same rotation.
  if (Dot < 0) {
    B = {-B.X, -B.Y, -B.Z, -B.W};
    Dot = -Dot;
  }
  double Left = 1 - Alpha;
  double Right = Alpha;
  if (Dot < .9995) {
    const double Angle = std::acos(std::clamp(Dot, 0.0, 1.0));
    Left = std::sin((1 - Alpha) * Angle) / std::sin(Angle);
    Right = std::sin(Alpha * Angle) / std::sin(Angle);
  }
  auto Result = math::normalized(
      math::Quaternion{static_cast<float>(A.X * Left + B.X * Right),
                       static_cast<float>(A.Y * Left + B.Y * Right),
                       static_cast<float>(A.Z * Left + B.Z * Right),
                       static_cast<float>(A.W * Left + B.W * Right)});
  return Result ? *Result : A;
}

static math::Vector3 interpolate(math::Vector3 A, math::Vector3 B,
                                 float Alpha) {
  return {static_cast<float>(double(A.X) * (1 - Alpha) + double(B.X) * Alpha),
          static_cast<float>(double(A.Y) * (1 - Alpha) + double(B.Y) * Alpha),
          static_cast<float>(double(A.Z) * (1 - Alpha) + double(B.Z) * Alpha)};
}

static math::Transform mapTransform(const MapPose &Pose) {
  return {Pose.Position, Pose.Rotation, {1, 1, 1}};
}

static physics::Shape shape(const HexCollider &Collider) {
  return std::visit([](const auto &Value) -> physics::Shape { return Value; },
                    Collider.Shape);
}

Error validate(const SpriteOptions &Options) {
  if (!std::isfinite(Options.Size[0]) || !std::isfinite(Options.Size[1]) ||
      Options.Size[0] <= 0 || Options.Size[1] <= 0 ||
      !std::isfinite(Options.Pivot[0]) || !std::isfinite(Options.Pivot[1]) ||
      !tint(Options.Tint) || !std::isfinite(Options.AlphaCutoff) ||
      Options.AlphaCutoff < 0 || Options.AlphaCutoff > 1 ||
      (Options.Orientation != SpriteOrientation::Upright &&
       Options.Orientation != SpriteOrientation::Full &&
       Options.Orientation != SpriteOrientation::Fixed) ||
      (Options.Shading != SpriteShading::CelLit &&
       Options.Shading != SpriteShading::AuthoredColor))
    return makeError("tengine: invalid world sprite options");
  auto Normal = math::normalized(Options.LightingNormal);
  return Normal ? Error::success() : Normal.takeError();
}

Error validate(const SpritePlaybackOptions &Options) {
  if (!std::isfinite(Options.Speed) || Options.Speed <= 0)
    return makeError(
        "tengine: sprite playback speed must be finite and positive");
  return Error::success();
}

struct Scene::Impl {
  struct Association {
    ColliderAssociation Public;
    physics::Shape Shape;
  };

  struct Node {
    bool Alive = false;
    bool Visible = true;
    uint32_t Generation = 1;
    uint64_t Order = 0;
    std::string ID;
    std::optional<uint32_t> Parent;
    math::Transform Current;
    math::Transform Previous;
    decltype(ObjectSnapshot::Resource) Resource;
    assets::Material Material;
    ModelOptions Model;
    SpriteState Sprite;
    std::shared_ptr<const assets::SpriteData> SpriteData;
    std::optional<Association> Collider;
  };

  struct WorldPose {
    math::Matrix4 Matrix;
    math::Quaternion Rotation;
    bool Visible = true;
  };

  struct Edit {
    uint32_t Index;
    std::optional<math::Transform> Transform;
    bool Reparent = false;
    std::optional<uint32_t> Parent;
  };

  struct BarrierPart {
    ObjectHandle Object;
    HexCollider Collider;
  };

  struct Barrier {
    ObjectHandle Root;
    std::vector<BarrierPart> Parts;
    bool Open = false;
  };

  struct Particle {
    assets::SpriteHandle Sprite;
    uint32_t Frame = 0;
    math::Vector3 PreviousPosition;
    math::Vector3 Position;
    math::Vector3 Velocity;
    math::Vector3 Gravity;
    float Age = 0;
    float Lifetime = 0.6f;
    float StartScale = 0.25f;
    float EndScale = 0.05f;
    std::array<float, 4> StartColor = {1, 1, 1, 1};
    std::array<float, 4> EndColor = {1, 1, 1, 1};
    SpriteOrientation Orientation = SpriteOrientation::Full;
    ParticleBlendMode BlendMode = ParticleBlendMode::AlphaTest;
    float AlphaCutoff = 0.5f;
    bool Outlined = false;
    bool Unlit = false;
    bool StopOnCollision = false;
    bool Stopped = false;
  };

  struct Decal {
    assets::SpriteHandle Sprite;
    uint32_t Frame = 0;
    math::Matrix4 Placement;
    math::Quaternion FacingRotation;
    SpriteOptions Options;
    float Age = 0;
    float Lifetime = 0;
  };

  SceneID ID;
  const assets::AssetManager *Assets = nullptr;
  HexMap Map;
  std::unique_ptr<physics::World> Physics;
  std::vector<Node> Nodes;
  uint64_t NextOrder = 0;
  std::map<std::string, ObjectHandle> IDs;
  std::map<std::string, MapPose> Markers;
  std::map<std::string, CameraInstance> Cameras;
  std::map<std::string, Barrier> Barriers;
  std::vector<Particle> Particles;
  std::vector<Decal> Decals;
  std::mt19937 ParticleRng{0x54454E47u};
  std::optional<CameraInstance> Camera;
  std::optional<CameraInstance> PreviousCamera;
  bool Simulating = false;

  bool contains(ObjectHandle Object) const {
    return Object.Owner == ID && Object.Index < Nodes.size() &&
           Nodes[Object.Index].Alive &&
           Nodes[Object.Index].Generation == Object.Generation;
  }

  ObjectHandle handle(uint32_t Index) const {
    ObjectHandle Object;
    Object.Owner = ID;
    Object.Index = Index;
    Object.Generation = Nodes[Index].Generation;
    return Object;
  }

  std::optional<uint32_t> parent(uint32_t Index, const Edit *Change) const {
    return Change && Change->Index == Index && Change->Reparent
               ? Change->Parent
               : Nodes[Index].Parent;
  }

  const math::Transform &local(uint32_t Index, const Edit *Change) const {
    return Change && Change->Index == Index && Change->Transform
               ? *Change->Transform
               : Nodes[Index].Current;
  }

  Expected<std::vector<WorldPose>>
  evaluate(float Alpha = 1, const Edit *Change = nullptr) const {
    if (!std::isfinite(Alpha) || Alpha < 0 || Alpha > 1)
      return makeError("tengine: scene interpolation must be in [0,1]");
    std::vector<WorldPose> Result(Nodes.size());
    std::vector<uint8_t> Marks(Nodes.size());
    std::vector<uint32_t> Stack;
    for (size_t I = 0; I < Nodes.size(); ++I) {
      if (!Nodes[I].Alive || Marks[I] == 2)
        continue;

      // Visit parents before children and reject cycles in the hierarchy.
      std::optional<uint32_t> Current = static_cast<uint32_t>(I);
      while (Current) {
        if (*Current >= Nodes.size() || !Nodes[*Current].Alive)
          return makeError("tengine: invalid scene parent");
        if (Marks[*Current] == 2)
          break;
        if (Marks[*Current] == 1)
          return makeError("tengine: cyclic scene hierarchy");
        Marks[*Current] = 1;
        Stack.push_back(*Current);
        Current = parent(*Current, Change);
      }
      while (!Stack.empty()) {
        const auto Index = Stack.back();
        Stack.pop_back();
        const auto &Node = Nodes[Index];
        auto Value = local(Index, Change);
        if (Alpha < 1) {
          Value.Position =
              interpolate(Node.Previous.Position, Value.Position, Alpha);
          Value.Scale = interpolate(Node.Previous.Scale, Value.Scale, Alpha);
          Value.Rotation =
              interpolate(Node.Previous.Rotation, Value.Rotation, Alpha);
        }
        auto Matrix = Value.matrix();
        if (!Matrix)
          return Matrix.takeError();
        auto &World = Result[Index];
        World.Matrix = *Matrix;
        World.Rotation = Value.Rotation;
        World.Visible = Node.Visible;
        if (const auto Parent = parent(Index, Change)) {
          World.Matrix = Result[*Parent].Matrix * World.Matrix;
          auto Rotation =
              math::normalized(Result[*Parent].Rotation * World.Rotation);
          if (!Rotation)
            return Rotation.takeError();
          World.Rotation = *Rotation;
          World.Visible &= Result[*Parent].Visible;
        }
        if (!math::isFinite(World.Matrix))
          return makeError("tengine: scene world transform overflow");
        Marks[Index] = 2;
      }
    }
    return Result;
  }

  Error rigidChain(uint32_t Index, const Edit *Change = nullptr) const {
    for (std::optional<uint32_t> Current = Index; Current;
         Current = parent(*Current, Change))
      if (local(*Current, Change).Scale != math::Vector3{1, 1, 1})
        return makeError(
            "tengine: collider and camera parent chains require unit scale");
    return Error::success();
  }

  Expected<math::Transform> colliderPose(uint32_t Index,
                                         const WorldPose &World) const {
    const auto &Offset = Nodes[Index].Collider->Public.Offset;
    auto Translation = math::rotate(World.Rotation, Offset.Position);
    if (!Translation)
      return Translation.takeError();
    const math::Vector3 Position{World.Matrix.Elements[12],
                                 World.Matrix.Elements[13],
                                 World.Matrix.Elements[14]};
    return checked(
        {Position + *Translation, World.Rotation * Offset.Rotation, {1, 1, 1}});
  }

  Error stage(const Edit &Change) {
    auto World = evaluate(1, &Change);
    if (!World)
      return World.takeError();

    // Collect collider changes before applying the scene edit.
    struct Update {
      physics::ColliderHandle Handle;
      math::Transform Before;
      math::Transform After;
    };

    std::vector<Update> Updates;
    for (size_t I = 0; I < Nodes.size(); ++I) {
      if (!Nodes[I].Alive || !Nodes[I].Collider)
        continue;
      if (auto Failure = rigidChain(static_cast<uint32_t>(I), &Change))
        return Failure;
      auto After = colliderPose(static_cast<uint32_t>(I), (*World)[I]);
      if (!After)
        return After.takeError();
      const auto Handle = Nodes[I].Collider->Public.Collider;
      auto Before = Physics->transform(Handle);
      if (!Before)
        return Before.takeError();
      Updates.push_back({Handle, *Before, *After});
    }
    if (Camera && Camera->Parent)
      if (auto Failure = rigidChain(Camera->Parent->Index, &Change))
        return Failure;
    if (Camera) {
      auto Candidate = worldCamera(*Camera, *World);
      if (!Candidate)
        return Candidate.takeError();
      if (auto Failure = Candidate->validate())
        return Failure;
    }
    for (size_t I = 0; I < Updates.size(); ++I)
      if (auto Failure =
              Physics->setTransform(Updates[I].Handle, Updates[I].After)) {
        for (size_t J = 0; J < I; ++J)
          Physics->setTransform(Updates[J].Handle, Updates[J].Before);
        return Failure;
      }
    return Error::success();
  }

  Expected<camera::Camera>
  worldCamera(const CameraInstance &Instance,
              const std::vector<WorldPose> &World) const {
    if (!Instance.Parent)
      return Instance.Camera;
    if (!contains(*Instance.Parent))
      return makeError("tengine: camera parent no longer exists");
    const auto &Parent = World[Instance.Parent->Index];
    camera::Camera Result = Instance.Camera;
    if (auto Failure = Result.setView(camera::CustomView{
            math::transformPoint(Parent.Matrix, Instance.Camera.position()),
            Parent.Rotation * Instance.Camera.rotation(),
            {}}))
      return Failure;
    return Result;
  }

  Error material(const assets::Material &Value) const {
    if (!tint(Value.Tint))
      return makeError("tengine: material tint must be finite");
    if (Value.Texture) {
      auto Resource = Assets->texture(Value.Texture);
      if (!Resource)
        return Resource.takeError();
    }
    return Error::success();
  }

  Error model(const ModelOptions &Options) const {
    if (!tint(Options.Tint))
      return makeError("tengine: model tint must be finite");
    if (Options.TextureOverride) {
      auto Resource = Assets->texture(*Options.TextureOverride);
      if (!Resource)
        return Resource.takeError();
    }
    return Error::success();
  }

  Expected<ObjectHandle> add(const math::Transform &Transform) {
    auto Value = checked(Transform);
    if (!Value)
      return Value.takeError();
    if (NextOrder == std::numeric_limits<uint64_t>::max())
      return makeError("tengine: scene creation order exhausted");
    size_t Index = 0;
    while (Index < Nodes.size() &&
           (Nodes[Index].Alive ||
            Nodes[Index].Generation == std::numeric_limits<uint32_t>::max()))
      ++Index;
    if (Index == Nodes.size()) {
      if (Index >= std::numeric_limits<uint32_t>::max())
        return makeError("tengine: scene object capacity exhausted");
      Nodes.emplace_back();
    }
    const auto Generation = Nodes[Index].Generation;
    Nodes[Index] = {};
    auto &Node = Nodes[Index];
    Node.Generation = Generation;
    Node.Alive = true;
    Node.Order = NextOrder++;
    Node.Current = Node.Previous = *Value;
    return handle(static_cast<uint32_t>(Index));
  }

  void internalID(ObjectHandle Object, const std::string &Name) {
    Nodes[Object.Index].ID = Name;
    IDs.emplace(Name, Object);
  }

  std::vector<uint32_t> subtree(uint32_t Root) const {
    std::vector<uint32_t> Result{Root};
    for (size_t I = 0; I < Result.size(); ++I)
      for (size_t J = 0; J < Nodes.size(); ++J)
        if (Nodes[J].Alive && Nodes[J].Parent == Result[I])
          Result.push_back(static_cast<uint32_t>(J));
    return Result;
  }

  static Expected<std::vector<BarrierPart>>
  geometry(Scene &Owner, assets::AssetScope &Resources,
           const HexGeometry &Geometry,
           const std::vector<assets::Material> &Materials, ObjectHandle Root,
           bool Attach) {
    for (const auto &Surface : Geometry.Surfaces) {
      auto Mesh = Resources.createMesh(Surface.LocalGeometry);
      if (!Mesh)
        return Mesh.takeError();
      auto Object =
          Owner.createMesh(*Mesh, {}, Materials[Surface.MaterialIndex]);
      if (!Object)
        return Object.takeError();
      if (auto Failure = Owner.setParent(*Object, Root))
        return Failure;
    }
    std::vector<BarrierPart> Parts;
    for (const auto &Collider : Geometry.Colliders) {
      auto Object = Owner.createObject(mapTransform(Collider.LocalPose));
      if (!Object)
        return Object.takeError();
      if (auto Failure = Owner.setParent(*Object, Root))
        return Failure;
      if (Attach) {
        auto Handle = Owner.attachCollider(*Object, shape(Collider));
        if (!Handle)
          return Handle.takeError();
      }
      Parts.push_back({*Object, Collider});
    }
    return Parts;
  }
};

Scene::Scene(std::unique_ptr<Impl> State) : State(std::move(State)) {}

Scene::~Scene() = default;

Expected<std::unique_ptr<Scene>>
Scene::create(CompiledHexMap Map, assets::AssetScope &Resources,
              const assets::AssetManager &Assets) {
  if (auto Failure = validate(Map))
    return Failure;
  if (!Assets.contains(Resources.id()) || !Resources.ready())
    return makeError(
        "tengine: scene requires a ready scope from its asset manager");
  static std::atomic<uint64_t> Next{0};
  auto ID = Next.load();
  do {
    if (ID == std::numeric_limits<uint64_t>::max())
      return makeError("tengine: scene identity capacity exhausted");
  } while (!Next.compare_exchange_weak(ID, ID + 1));
  auto World = physics::World::create();
  if (!World)
    return World.takeError();
  auto State = std::make_unique<Impl>();
  State->ID.Value = ID + 1;
  State->Assets = &Assets;
  State->Map = Map.Map;
  State->Physics = std::move(*World);
  auto Result = std::unique_ptr<Scene>(new Scene(std::move(State)));
  std::vector<assets::Material> Materials;
  for (const auto &Material : Map.Materials) {
    assets::Material Value;
    Value.Tint = Material.Tint;
    Value.Unlit = Material.Unlit;
    Value.Outlined = Material.Outlined;
    if (Material.Texture) {
      auto Texture = Resources.texture(*Material.Texture, Material.Sampling);
      if (!Texture)
        return Texture.takeError();
      Value.Texture = *Texture;
    }
    Materials.push_back(Value);
  }
  auto Root = Result->createObject({Map.Map.Layout.Origin, {}, {1, 1, 1}});
  if (!Root)
    return Root.takeError();
  Result->State->internalID(*Root, "@engine/base");
  auto Base = Impl::geometry(*Result, Resources, Map.OriginLocalGeometry,
                             Materials, *Root, true);
  if (!Base)
    return Base.takeError();
  for (const auto &Barrier : Map.Barriers) {
    auto Object = Result->createObject(mapTransform(Barrier.WorldPose));
    if (!Object)
      return Object.takeError();
    Result->State->internalID(*Object, Barrier.ID);
    auto Parts = Impl::geometry(*Result, Resources, Barrier.LocalGeometry,
                                Materials, *Object, !Barrier.InitiallyOpen);
    if (!Parts)
      return Parts.takeError();
    Result->setVisible(*Object, !Barrier.InitiallyOpen);
    Result->State->Barriers.emplace(
        Barrier.ID,
        Impl::Barrier{*Object, std::move(*Parts), Barrier.InitiallyOpen});
  }
  for (const auto &Model : Map.Models) {
    auto Asset = Resources.model(Model.Model);
    if (!Asset)
      return Asset.takeError();
    auto Object = Result->createObject(mapTransform(Model.WorldPose));
    if (!Object)
      return Object.takeError();
    Result->State->internalID(*Object, Model.ID);
    auto Visual = Result->createModel(*Asset, {{}, {}, Model.VisualScale});
    if (!Visual)
      return Visual.takeError();
    if (auto Failure = Result->setParent(*Visual, *Object))
      return Failure;
    if (Model.RootLocalCollision) {
      const auto &Collider = *Model.RootLocalCollision;
      auto Attached = Result->attachCollider(
          *Object, shape(Collider),
          {Collider.LocalPose.Position, Collider.LocalPose.Rotation});
      if (!Attached)
        return Attached.takeError();
    }
  }
  for (const auto &Marker : Map.Markers)
    Result->State->Markers.emplace(Marker.ID, Marker.WorldPose);
  for (const auto &Marker : Map.Cameras) {
    camera::Camera Camera;
    if (auto Failure = Camera.setView(camera::CustomView{
            Marker.WorldPose.Position, Marker.WorldPose.Rotation, {}}))
      return Failure;
    if (auto Failure = Camera.setProjection(Marker.Projection))
      return Failure;
    Result->State->Cameras.emplace(Marker.ID, CameraInstance{Camera, {}});
  }
  if (Map.DefaultCameraID)
    if (auto Failure = Result->selectCameraMarker(*Map.DefaultCameraID))
      return Failure;
  return Result;
}

SceneID Scene::id() const { return State->ID; }

const HexMap &Scene::hexMap() const { return State->Map; }

Expected<std::optional<HexCoordinate>>
Scene::tileAt(math::Vector3 Position) const {
  return scene::tileAt(State->Map, Position);
}

Expected<math::Vector3> Scene::tilePosition(const HexPosition &Position) const {
  return tileToWorld(State->Map, Position);
}

bool Scene::contains(ObjectHandle Object) const {
  return State->contains(Object);
}

Expected<std::optional<ObjectHandle>>
Scene::objectByID(const std::string &ID) const {
  if (ID.empty())
    return makeError("tengine: object ID cannot be empty");
  const auto Found = State->IDs.find(ID);
  return Found == State->IDs.end() ? std::optional<ObjectHandle>{}
                                   : std::optional<ObjectHandle>{Found->second};
}

Error Scene::setObjectID(ObjectHandle Object, const std::string &ID) {
  if (!contains(Object) || ID.empty() || ID.starts_with("@engine/"))
    return makeError("tengine: invalid object handle or reserved/empty ID");
  const auto Found = State->IDs.find(ID);
  if (Found != State->IDs.end() && Found->second != Object)
    return makeError("tengine: scene object ID already exists");
  auto &Node = State->Nodes[Object.Index];
  if (Node.ID.starts_with("@engine/") || State->Barriers.contains(Node.ID))
    return makeError(
        "tengine: generated object and barrier IDs cannot be renamed");
  if (!Node.ID.empty())
    State->IDs.erase(Node.ID);
  Node.ID = ID;
  State->IDs.insert_or_assign(ID, Object);
  return Error::success();
}

Expected<MapPose> Scene::marker(const std::string &ID) const {
  const auto Found = State->Markers.find(ID);
  if (Found == State->Markers.end())
    return makeError("tengine: map marker does not exist");
  return Found->second;
}

Expected<CameraInstance> Scene::cameraMarker(const std::string &ID) const {
  const auto Found = State->Cameras.find(ID);
  if (Found == State->Cameras.end())
    return makeError("tengine: camera marker does not exist");
  return Found->second;
}

Error Scene::selectCameraMarker(const std::string &ID) {
  auto Camera = cameraMarker(ID);
  if (!Camera)
    return Camera.takeError();
  if (auto Failure = setActiveCamera(*Camera))
    return Failure;
  State->PreviousCamera = State->Camera;
  return Error::success();
}

Expected<bool> Scene::barrierOpen(const std::string &ID) const {
  const auto Found = State->Barriers.find(ID);
  if (Found == State->Barriers.end())
    return makeError("tengine: map barrier does not exist");
  return Found->second.Open;
}

Error Scene::setBarrierOpen(const std::string &ID, bool Open) {
  auto Found = State->Barriers.find(ID);
  if (Found == State->Barriers.end() || !contains(Found->second.Root))
    return makeError("tengine: map barrier does not exist");
  auto &Barrier = Found->second;
  if (Barrier.Open == Open)
    return Error::success();
  for (const auto &Part : Barrier.Parts) {
    if (!contains(Part.Object))
      return makeError("tengine: barrier geometry was removed");
    const auto &Collider = State->Nodes[Part.Object.Index].Collider;
    if ((!Open && Collider) ||
        (Open &&
         (!Collider || !State->Physics->contains(Collider->Public.Collider))))
      return makeError("tengine: barrier collider ownership was modified");
  }
  std::vector<ObjectHandle> Added;
  if (!Open) {
    for (const auto &Part : Barrier.Parts) {
      auto Collider = attachCollider(Part.Object, shape(Part.Collider));
      if (!Collider) {
        for (auto Object : Added)
          removeCollider(Object);
        return Collider.takeError();
      }
      Added.push_back(Part.Object);
    }
  } else {
    for (const auto &Part : Barrier.Parts)
      if (auto Failure = removeCollider(Part.Object))
        return Failure;
  }
  State->Nodes[Barrier.Root.Index].Visible = !Open;
  Barrier.Open = Open;
  return Error::success();
}

Expected<ObjectHandle> Scene::createObject(const math::Transform &Transform) {
  return State->add(Transform);
}

Expected<ObjectHandle> Scene::createMesh(assets::MeshHandle Mesh,
                                         const math::Transform &Transform,
                                         const assets::Material &Material) {
  auto Asset = State->Assets->mesh(Mesh);
  if (!Asset)
    return Asset.takeError();
  if (auto Failure = State->material(Material))
    return Failure;
  auto Object = State->add(Transform);
  if (!Object)
    return Object.takeError();
  State->Nodes[Object->Index].Resource = Mesh;
  State->Nodes[Object->Index].Material = Material;
  return *Object;
}

Expected<ObjectHandle> Scene::createModel(assets::ModelHandle Model,
                                          const math::Transform &Transform,
                                          const ModelOptions &Options) {
  auto Asset = State->Assets->model(Model);
  if (!Asset)
    return Asset.takeError();
  if (auto Failure = State->model(Options))
    return Failure;
  auto Object = State->add(Transform);
  if (!Object)
    return Object.takeError();
  State->Nodes[Object->Index].Resource = Model;
  State->Nodes[Object->Index].Model = Options;
  return *Object;
}

Expected<ObjectHandle> Scene::createModelAt(assets::ModelHandle Model,
                                            const HexPlacementPose &Placement,
                                            const ModelOptions &Options) {
  auto Transform = worldTransform(State->Map, Placement);
  if (!Transform)
    return Transform.takeError();
  return createModel(Model, *Transform, Options);
}

Expected<ObjectHandle> Scene::createSprite(assets::SpriteHandle Sprite,
                                           const math::Transform &Transform,
                                           const SpriteOptions &Options) {
  auto Asset = State->Assets->sprite(Sprite);
  if (!Asset)
    return Asset.takeError();
  if (auto Failure = validate(Options))
    return Failure;
  auto Object = State->add(Transform);
  if (!Object)
    return Object.takeError();
  auto &Node = State->Nodes[Object->Index];
  Node.Resource = Sprite;
  Node.Sprite.Sprite = Sprite;
  Node.Sprite.Options = Options;
  Node.SpriteData = *Asset;
  return *Object;
}

Expected<SpriteState> Scene::sprite(ObjectHandle Object) const {
  if (!contains(Object) || !std::holds_alternative<assets::SpriteHandle>(
                               State->Nodes[Object.Index].Resource))
    return makeError("tengine: object is not a sprite");
  return State->Nodes[Object.Index].Sprite;
}

Error Scene::setSpriteOptions(ObjectHandle Object,
                              const SpriteOptions &Options) {
  if (auto Value = sprite(Object); !Value)
    return Value.takeError();
  if (auto Failure = validate(Options))
    return Failure;
  State->Nodes[Object.Index].Sprite.Options = Options;
  return Error::success();
}

Error Scene::setSpriteFrame(ObjectHandle Object, uint32_t Frame) {
  if (auto Value = sprite(Object); !Value)
    return Value.takeError();
  auto &Node = State->Nodes[Object.Index];
  if (Frame >= Node.SpriteData->Frames.size())
    return makeError("tengine: sprite frame is out of range");
  Node.Sprite.Playback = {};
  Node.Sprite.Playback.Frame = Frame;
  return Error::success();
}

Error Scene::playSprite(ObjectHandle Object, const std::string &Clip,
                        const SpritePlaybackOptions &Options) {
  if (auto Value = sprite(Object); !Value)
    return Value.takeError();
  if (auto Failure = validate(Options))
    return Failure;
  auto &Node = State->Nodes[Object.Index];
  const auto Found =
      std::find_if(Node.SpriteData->Clips.begin(), Node.SpriteData->Clips.end(),
                   [&](const auto &Value) { return Value.Name == Clip; });
  if (Found == Node.SpriteData->Clips.end())
    return makeError("tengine: sprite clip does not exist");
  auto &Playback = Node.Sprite.Playback;
  const bool Restart = Playback.Clip != Clip || Options.Restart;
  if (Restart) {
    Playback.ClipTimeSeconds = 0;
    Playback.Frame = Found->Frames.front();
  }
  if (Restart || Playback.State != SpritePlaybackState::Completed)
    Playback.State = SpritePlaybackState::Playing;
  Playback.Clip = Clip;
  Playback.Options = Options;
  return Error::success();
}

Error Scene::pauseSprite(ObjectHandle Object) {
  if (auto Value = sprite(Object); !Value)
    return Value.takeError();
  auto &Playback = State->Nodes[Object.Index].Sprite.Playback;
  if (Playback.State == SpritePlaybackState::Playing)
    Playback.State = SpritePlaybackState::Paused;
  return Error::success();
}

Error Scene::resumeSprite(ObjectHandle Object) {
  if (auto Value = sprite(Object); !Value)
    return Value.takeError();
  auto &Playback = State->Nodes[Object.Index].Sprite.Playback;
  if (Playback.State == SpritePlaybackState::Paused)
    Playback.State = SpritePlaybackState::Playing;
  return Error::success();
}

void advanceSprite(const assets::SpriteData &Data, SpritePlayback &Playback,
                   float DeltaTime) {
  if (!std::isfinite(DeltaTime) || DeltaTime <= 0 ||
      Playback.State != SpritePlaybackState::Playing || !Playback.Clip)
    return;
  const auto Clip = std::find_if(
      Data.Clips.begin(), Data.Clips.end(),
      [&](const auto &Value) { return Value.Name == *Playback.Clip; });
  if (Clip == Data.Clips.end() || Clip->Frames.empty())
    return;

  std::vector<uint32_t> Sequence = Clip->Frames;
  if (Playback.Options.PingPong && Clip->Frames.size() > 1) {
    const size_t Stop = Playback.Options.Loop ? 1 : 0;
    for (size_t I = Clip->Frames.size() - 1; I > Stop; --I)
      Sequence.push_back(Clip->Frames[I - 1]);
  }

  double Duration = 0;
  for (auto Frame : Sequence)
    Duration += Data.Frames[Frame].DurationSeconds;
  if (Duration <= 0)
    return;

  Playback.ClipTimeSeconds += double(DeltaTime) * Playback.Options.Speed;
  if (Playback.Options.Loop) {
    Playback.ClipTimeSeconds = std::fmod(Playback.ClipTimeSeconds, Duration);
  } else if (Playback.ClipTimeSeconds >= Duration) {
    Playback.Frame = Sequence.back();
    Playback.State = SpritePlaybackState::Completed;
    Playback.ClipTimeSeconds = Duration;
    return;
  }

  double End = 0;
  for (auto Frame : Sequence) {
    End += Data.Frames[Frame].DurationSeconds;
    if (Playback.ClipTimeSeconds < End) {
      Playback.Frame = Frame;
      break;
    }
  }
}

void Scene::advanceSpriteAnimations(float DeltaTime) {
  if (!std::isfinite(DeltaTime) || DeltaTime <= 0)
    return;
  for (auto &Node : State->Nodes) {
    if (!Node.Alive || !Node.SpriteData)
      continue;
    advanceSprite(*Node.SpriteData, Node.Sprite.Playback, DeltaTime);
  }
}

Expected<math::Transform> Scene::transform(ObjectHandle Object) const {
  if (!contains(Object))
    return makeError("tengine: invalid scene object");
  return State->Nodes[Object.Index].Current;
}

Error Scene::setTransform(ObjectHandle Object,
                          const math::Transform &Transform) {
  if (!contains(Object))
    return makeError("tengine: invalid scene object");
  auto Value = checked(Transform);
  if (!Value)
    return Value.takeError();
  if (auto Failure = State->stage({Object.Index, *Value, false, {}}))
    return Failure;
  auto &Node = State->Nodes[Object.Index];
  Node.Current = *Value;
  if (!State->Simulating)
    Node.Previous = Node.Current;
  return Error::success();
}

Expected<std::optional<ObjectHandle>> Scene::parent(ObjectHandle Object) const {
  if (!contains(Object))
    return makeError("tengine: invalid scene object");
  const auto Parent = State->Nodes[Object.Index].Parent;
  return Parent ? std::optional<ObjectHandle>{State->handle(*Parent)}
                : std::optional<ObjectHandle>{};
}

Error Scene::setParent(ObjectHandle Object,
                       std::optional<ObjectHandle> Parent) {
  if (!contains(Object) || (Parent && !contains(*Parent)))
    return makeError("tengine: invalid scene object or parent");
  const auto Index = Parent ? std::optional<uint32_t>{Parent->Index}
                            : std::optional<uint32_t>{};
  for (auto Ancestor = Index; Ancestor;
       Ancestor = State->Nodes[*Ancestor].Parent)
    if (*Ancestor == Object.Index)
      return makeError("tengine: scene parenting would create a cycle");
  if (State->Nodes[Object.Index].Parent == Index)
    return Error::success();
  if (auto Failure = State->stage({Object.Index, {}, true, Index}))
    return Failure;
  State->Nodes[Object.Index].Parent = Index;
  for (const auto Child : State->subtree(Object.Index))
    State->Nodes[Child].Previous = State->Nodes[Child].Current;
  State->PreviousCamera = State->Camera;
  return Error::success();
}

Error Scene::removeSubtree(ObjectHandle Object) {
  if (!contains(Object))
    return makeError("tengine: invalid scene object");
  const auto Removed = State->subtree(Object.Index);
  for (const auto Index : Removed)
    if (State->Nodes[Index].Collider &&
        !State->Physics->contains(
            State->Nodes[Index].Collider->Public.Collider))
      return makeError("tengine: object collider no longer exists");
  if (State->Camera && State->Camera->Parent &&
      std::find(Removed.begin(), Removed.end(), State->Camera->Parent->Index) !=
          Removed.end()) {
    auto World = State->evaluate();
    if (!World)
      return World.takeError();
    auto Camera = State->worldCamera(*State->Camera, *World);
    if (!Camera)
      return Camera.takeError();
    if (auto Failure = Camera->setView(
            camera::CustomView{Camera->position(), Camera->rotation(), {}}))
      return Failure;
    State->Camera = CameraInstance{*Camera, {}};
    State->PreviousCamera = State->Camera;
  }
  std::erase_if(State->Barriers, [&](const auto &Entry) {
    if (std::find(Removed.begin(), Removed.end(), Entry.second.Root.Index) !=
        Removed.end())
      return true;
    return std::any_of(Entry.second.Parts.begin(), Entry.second.Parts.end(),
                       [&](const auto &Part) {
                         return std::find(Removed.begin(), Removed.end(),
                                          Part.Object.Index) != Removed.end();
                       });
  });
  for (const auto Index : Removed) {
    auto &Node = State->Nodes[Index];
    if (Node.Collider)
      State->Physics->remove(Node.Collider->Public.Collider);
    if (!Node.ID.empty())
      State->IDs.erase(Node.ID);
    const auto Generation = Node.Generation;
    Node = {};
    Node.Generation = Generation == std::numeric_limits<uint32_t>::max()
                          ? Generation
                          : Generation + 1;
  }
  return Error::success();
}

Error Scene::setVisible(ObjectHandle Object, bool Visible) {
  if (!contains(Object))
    return makeError("tengine: invalid scene object");
  State->Nodes[Object.Index].Visible = Visible;
  return Error::success();
}

Error Scene::setMaterial(ObjectHandle Object,
                         const assets::Material &Material) {
  if (!contains(Object) || !std::holds_alternative<assets::MeshHandle>(
                               State->Nodes[Object.Index].Resource))
    return makeError("tengine: material requires a mesh object");
  if (auto Failure = State->material(Material))
    return Failure;
  State->Nodes[Object.Index].Material = Material;
  return Error::success();
}

Error Scene::setModelOptions(ObjectHandle Object, const ModelOptions &Options) {
  if (!contains(Object) || !std::holds_alternative<assets::ModelHandle>(
                               State->Nodes[Object.Index].Resource))
    return makeError("tengine: model options require a model object");
  if (auto Failure = State->model(Options))
    return Failure;
  State->Nodes[Object.Index].Model = Options;
  return Error::success();
}

Expected<math::Matrix4> Scene::worldMatrix(ObjectHandle Object) const {
  if (!contains(Object))
    return makeError("tengine: invalid scene object");
  auto World = State->evaluate();
  if (!World)
    return World.takeError();
  return (*World)[Object.Index].Matrix;
}

Expected<math::Quaternion> Scene::worldRotation(ObjectHandle Object) const {
  if (!contains(Object))
    return makeError("tengine: invalid scene object");
  auto World = State->evaluate();
  if (!World)
    return World.takeError();
  return (*World)[Object.Index].Rotation;
}

Error Scene::setActiveCamera(const CameraInstance &Camera) {
  if (auto Failure = Camera.Camera.validate())
    return Failure;
  if (Camera.Parent) {
    if (!contains(*Camera.Parent))
      return makeError("tengine: camera parent does not exist");
    if (auto Failure = State->rigidChain(Camera.Parent->Index))
      return Failure;
  }
  auto World = State->evaluate();
  if (!World)
    return World.takeError();
  auto Candidate = State->worldCamera(Camera, *World);
  if (!Candidate)
    return Candidate.takeError();
  if (auto Failure = Candidate->validate())
    return Failure;
  const bool Blend = State->Simulating && State->Camera &&
                     State->Camera->Parent == Camera.Parent &&
                     State->Camera->Camera.mode() == Camera.Camera.mode();
  State->Camera = Camera;
  if (!Blend)
    State->PreviousCamera = Camera;
  return Error::success();
}

bool Scene::hasActiveCamera() const { return State->Camera.has_value(); }

Expected<CameraInstance> Scene::activeCamera() const {
  if (!State->Camera)
    return makeError("tengine: scene has no active camera");
  return *State->Camera;
}

Expected<camera::Matrices> Scene::cameraMatrices(uint32_t Width,
                                                 uint32_t Height,
                                                 float Interpolation) const {
  if (!State->Camera)
    return makeError("tengine: scene has no active camera");
  auto World = State->evaluate(Interpolation);
  if (!World)
    return World.takeError();
  auto Instance = *State->Camera;
  if (Interpolation < 1 && State->PreviousCamera &&
      State->PreviousCamera->Parent == Instance.Parent) {
    const auto &Before = State->PreviousCamera->Camera;
    if (auto Failure = Instance.Camera.setView(camera::CustomView{
            interpolate(Before.position(), Instance.Camera.position(),
                        Interpolation),
            interpolate(Before.rotation(), Instance.Camera.rotation(),
                        Interpolation),
            {}}))
      return Failure;
  }
  auto Camera = State->worldCamera(Instance, *World);
  if (!Camera)
    return Camera.takeError();
  return Camera->matrices(Width, Height);
}

Expected<std::vector<ObjectSnapshot>>
Scene::snapshot(float Interpolation) const {
  auto World = State->evaluate(Interpolation);
  if (!World)
    return World.takeError();
  std::vector<std::pair<uint64_t, ObjectSnapshot>> Ordered;
  for (size_t I = 0; I < State->Nodes.size(); ++I) {
    const auto &Node = State->Nodes[I];
    if (!Node.Alive)
      continue;
    auto Failure = std::visit(
        [&](const auto Handle) -> Error {
          using T = std::decay_t<decltype(Handle)>;
          if constexpr (std::is_same_v<T, std::monostate>)
            return Error::success();
          else if constexpr (std::is_same_v<T, assets::MeshHandle>) {
            auto Value = State->Assets->mesh(Handle);
            return Value ? State->material(Node.Material) : Value.takeError();
          } else if constexpr (std::is_same_v<T, assets::ModelHandle>) {
            auto Value = State->Assets->model(Handle);
            return Value ? State->model(Node.Model) : Value.takeError();
          } else {
            auto Value = State->Assets->sprite(Handle);
            return Value ? Error::success() : Value.takeError();
          }
        },
        Node.Resource);
    if (Failure)
      return Failure;
    const auto &Pose = (*World)[I];
    Ordered.emplace_back(
        Node.Order,
        ObjectSnapshot{State->handle(static_cast<uint32_t>(I)), Pose.Matrix,
                       Pose.Rotation, Pose.Visible, Node.Resource,
                       Node.Material, Node.Model, Node.Sprite});
  }
  std::sort(Ordered.begin(), Ordered.end(),
            [](const auto &A, const auto &B) { return A.first < B.first; });
  std::vector<ObjectSnapshot> Result;
  for (auto &Entry : Ordered)
    Result.push_back(std::move(Entry.second));
  return Result;
}

Expected<physics::ColliderHandle>
Scene::attachCollider(ObjectHandle Object, const physics::Shape &Shape,
                      const ColliderOffset &Offset) {
  if (!contains(Object) || State->Nodes[Object.Index].Collider)
    return makeError("tengine: object is invalid or already has a collider");
  if (auto Failure = State->rigidChain(Object.Index))
    return Failure;
  auto Checked = checked({Offset.Position, Offset.Rotation, {1, 1, 1}});
  if (!Checked)
    return Checked.takeError();
  auto World = State->evaluate();
  if (!World)
    return World.takeError();
  auto &Node = State->Nodes[Object.Index];
  Node.Collider =
      Impl::Association{{{}, {Checked->Position, Checked->Rotation}}, Shape};
  auto Pose = State->colliderPose(Object.Index, (*World)[Object.Index]);
  if (!Pose) {
    Node.Collider.reset();
    return Pose.takeError();
  }
  auto Handle = State->Physics->add(Shape, *Pose);
  if (!Handle) {
    Node.Collider.reset();
    return Handle.takeError();
  }
  Node.Collider->Public.Collider = *Handle;
  return *Handle;
}

Expected<physics::ColliderHandle>
Scene::attachModelCollider(ObjectHandle Object, assets::ModelHandle Model,
                           const assets::AssetManager &Assets,
                           const ColliderOffset &Offset) {
  if (&Assets != State->Assets)
    return makeError(
        "tengine: collider model must use the scene asset manager");
  auto Resource = Assets.model(Model);
  if (!Resource)
    return Resource.takeError();
  physics::TriangleMesh Geometry;
  for (const auto &Part : (*Resource)->Parts) {
    auto Inverse = math::inverse(Part.Placement);
    const auto &M = Part.Placement.Elements;
    if (!Inverse || M[3] != 0 || M[7] != 0 || M[11] != 0 || M[15] != 1)
      return makeError(
          "tengine: collider model part must have an invertible affine transform");
    auto Mesh = Assets.mesh(Part.Mesh);
    if (!Mesh)
      return Mesh.takeError();
    const auto &Data = **Mesh;
    const auto Count =
        Data.Indices.empty() ? Data.Vertices.size() : Data.Indices.size();
    if (Count >
        std::numeric_limits<uint32_t>::max() - Geometry.Positions.size())
      return makeError("tengine: collision model exceeds index limits");
    for (size_t I = 0; I < Count; ++I) {
      const auto Index = Data.Indices.empty() ? I : Data.Indices[I];
      if (Index >= Data.Vertices.size())
        return makeError("tengine: invalid collision model index");
      const auto &P = Data.Vertices[Index].Position;
      Geometry.Positions.push_back(
          math::transformPoint(Part.Placement, {P[0], P[1], P[2]}));
    }
  }
  return attachCollider(Object, Geometry, Offset);
}

Error Scene::removeCollider(ObjectHandle Object) {
  if (!contains(Object) || !State->Nodes[Object.Index].Collider)
    return makeError("tengine: object has no collider");
  auto &Node = State->Nodes[Object.Index];
  if (auto Failure = State->Physics->remove(Node.Collider->Public.Collider))
    return Failure;
  Node.Collider.reset();
  return Error::success();
}

Expected<std::optional<ColliderAssociation>>
Scene::colliderForObject(ObjectHandle Object) const {
  if (!contains(Object))
    return makeError("tengine: invalid scene object");
  const auto &Collider = State->Nodes[Object.Index].Collider;
  return Collider ? std::optional<ColliderAssociation>{Collider->Public}
                  : std::optional<ColliderAssociation>{};
}

Expected<std::optional<ObjectHandle>>
Scene::objectForCollider(physics::ColliderHandle Collider) const {
  if (!State->Physics->contains(Collider))
    return makeError("tengine: collider does not belong to this scene");
  for (size_t I = 0; I < State->Nodes.size(); ++I)
    if (State->Nodes[I].Alive && State->Nodes[I].Collider &&
        State->Nodes[I].Collider->Public.Collider == Collider)
      return std::optional<ObjectHandle>{
          State->handle(static_cast<uint32_t>(I))};
  return std::optional<ObjectHandle>{};
}

Expected<CollisionResult>
Scene::applyCollisionResponse(ObjectHandle Object, math::Vector3 Displacement,
                              const physics::ResponseOptions &Options) {
  if (!contains(Object) || !State->Nodes[Object.Index].Collider)
    return makeError(
        "tengine: collision response requires an associated collider");
  const auto &Association = *State->Nodes[Object.Index].Collider;
  auto Pose = State->Physics->transform(Association.Public.Collider);
  if (!Pose)
    return Pose.takeError();
  auto Response =
      physics::resolve(*State->Physics, Association.Shape, *Pose, Displacement,
                       Options, {Association.Public.Collider});
  if (!Response)
    return Response.takeError();
  const auto Shift = Response->ResolvedPose.Position - Pose->Position;
  auto World = State->evaluate();
  if (!World)
    return World.takeError();
  const auto &Before = (*World)[Object.Index];
  math::Transform ObjectWorld{{Before.Matrix.Elements[12] + Shift.X,
                               Before.Matrix.Elements[13] + Shift.Y,
                               Before.Matrix.Elements[14] + Shift.Z},
                              Before.Rotation,
                              {1, 1, 1}};

  // Convert the resolved world position back into the parent coordinate space.
  auto Local = State->Nodes[Object.Index].Current;
  Local.Position = ObjectWorld.Position;
  if (const auto Parent = State->Nodes[Object.Index].Parent) {
    auto Inverse = math::inverse((*World)[*Parent].Matrix);
    if (!Inverse)
      return Inverse.takeError();
    Local.Position = math::transformPoint(*Inverse, ObjectWorld.Position);
  }
  if (auto Failure = setTransform(Object, Local))
    return Failure;
  return CollisionResult{ObjectWorld, *Response};
}

const physics::World &Scene::physics() const { return *State->Physics; }

void Scene::beginSimulationTick() {
  for (auto &Node : State->Nodes)
    if (Node.Alive)
      Node.Previous = Node.Current;
  for (auto &Particle : State->Particles)
    Particle.PreviousPosition = Particle.Position;
  State->PreviousCamera = State->Camera;
  State->Simulating = true;
}

void Scene::advanceParticles(float DeltaTime) {
  if (!std::isfinite(DeltaTime) || DeltaTime <= 0)
    return;
  for (auto &Particle : State->Particles) {
    Particle.Age += DeltaTime;
    if (Particle.Age >= Particle.Lifetime || Particle.Stopped)
      continue;
    Particle.Velocity = Particle.Velocity + Particle.Gravity * DeltaTime;
    const math::Vector3 Step = Particle.Velocity * DeltaTime;
    math::Vector3 Next = Particle.Position + Step;
    if (Particle.StopOnCollision && State->Physics) {
      const float DistSq = math::dot(Step, Step);
      if (DistSq > 1e-12f) {
        const float Dist = std::sqrt(DistSq);
        const physics::Ray Ray{Particle.Position, Step * (1.0f / Dist), Dist};
        auto Hit = State->Physics->raycast(Ray);
        if (Hit && *Hit) {
          Next = (*Hit)->Position + (*Hit)->Normal * 0.01f;
          Particle.Velocity = {0, 0, 0};
          Particle.Stopped = true;
        }
      }
    }
    Particle.Position = Next;
  }
  std::erase_if(State->Particles, [](const Impl::Particle &Particle) {
    return Particle.Age >= Particle.Lifetime;
  });
}

Error Scene::emitParticles(uint32_t Count,
                           const ParticleEmitterOptions &Options) {
  if (Count == 0)
    return Error::success();
  if (!math::isFinite(Options.Position) || !math::isFinite(Options.Velocity) ||
      !math::isFinite(Options.VelocitySpread) ||
      !math::isFinite(Options.Gravity) || !std::isfinite(Options.Lifetime) ||
      Options.Lifetime <= 0 || !std::isfinite(Options.LifetimeVariance) ||
      Options.LifetimeVariance < 0 || !std::isfinite(Options.StartScale) ||
      Options.StartScale <= 0 || !std::isfinite(Options.EndScale) ||
      Options.EndScale < 0 || !tint(Options.StartColor) ||
      !tint(Options.EndColor) || !std::isfinite(Options.AlphaCutoff) ||
      Options.AlphaCutoff < 0 || Options.AlphaCutoff > 1 ||
      (Options.BlendMode != ParticleBlendMode::AlphaTest &&
       Options.BlendMode != ParticleBlendMode::AlphaBlend))
    return makeError("tengine: invalid particle emitter options");
  if (!State->Assets)
    return makeError("tengine: scene has no asset manager");
  auto SpriteData = State->Assets->sprite(Options.Sprite);
  if (!SpriteData)
    return SpriteData.takeError();
  if (Options.Frame >= (*SpriteData)->Frames.size())
    return makeError("tengine: particle sprite frame out of range");

  constexpr size_t MaxParticles = 2048;
  std::uniform_real_distribution<float> Unit(-1.0f, 1.0f);
  for (uint32_t I = 0; I < Count; ++I) {
    if (State->Particles.size() >= MaxParticles)
      State->Particles.erase(State->Particles.begin());
    Impl::Particle Particle;
    Particle.Sprite = Options.Sprite;
    Particle.Frame = Options.Frame;
    Particle.PreviousPosition = Options.Position;
    Particle.Position = Options.Position;
    Particle.Velocity = {Options.Velocity.X + Unit(State->ParticleRng) *
                                                  Options.VelocitySpread.X,
                         Options.Velocity.Y + Unit(State->ParticleRng) *
                                                  Options.VelocitySpread.Y,
                         Options.Velocity.Z + Unit(State->ParticleRng) *
                                                  Options.VelocitySpread.Z};
    Particle.Gravity = Options.Gravity;
    const float Variance = Unit(State->ParticleRng) * Options.LifetimeVariance;
    Particle.Lifetime = std::max(0.05f, Options.Lifetime + Variance);
    Particle.StartScale = Options.StartScale;
    Particle.EndScale = Options.EndScale;
    Particle.StartColor = Options.StartColor;
    Particle.EndColor = Options.EndColor;
    Particle.Orientation = Options.Orientation;
    Particle.BlendMode = Options.BlendMode;
    Particle.AlphaCutoff = Options.AlphaCutoff;
    Particle.Outlined = Options.Outlined;
    Particle.Unlit = Options.Unlit;
    Particle.StopOnCollision = Options.StopOnCollision;
    State->Particles.push_back(Particle);
  }
  return Error::success();
}

void Scene::clearParticles() { State->Particles.clear(); }

size_t Scene::particleCount() const { return State->Particles.size(); }

Expected<std::vector<ParticleSnapshot>>
Scene::particleSnapshots(float Interpolation) const {
  if (!std::isfinite(Interpolation))
    return makeError("tengine: non-finite interpolation factor");
  const float Alpha =
      State->Simulating ? std::clamp(Interpolation, 0.0f, 1.0f) : 1.0f;
  std::vector<ParticleSnapshot> Result;
  Result.reserve(State->Particles.size());
  for (const auto &Particle : State->Particles) {
    const float Life = std::clamp(
        Particle.Age / std::max(Particle.Lifetime, 1e-4f), 0.0f, 1.0f);
    const float Scale = std::max(
        Particle.StartScale + (Particle.EndScale - Particle.StartScale) * Life,
        1e-4f);
    const math::Vector3 Position =
        interpolate(Particle.PreviousPosition, Particle.Position, Alpha);
    auto Matrix = math::Transform{Position, {}, {Scale, Scale, Scale}}.matrix();
    if (!Matrix)
      return Matrix.takeError();
    ParticleSnapshot Snapshot;
    Snapshot.Sprite = Particle.Sprite;
    Snapshot.Frame = Particle.Frame;
    Snapshot.Placement = *Matrix;
    Snapshot.Options.Size = {1, 1};
    Snapshot.Options.Pivot = {0.5f, 0.5f};
    Snapshot.Options.Orientation = Particle.Orientation;
    Snapshot.Options.Shading =
        Particle.Unlit ? SpriteShading::AuthoredColor : SpriteShading::CelLit;
    for (size_t C = 0; C < 4; ++C)
      Snapshot.Options.Tint[C] =
          Particle.StartColor[C] +
          (Particle.EndColor[C] - Particle.StartColor[C]) * Life;
    Snapshot.Options.AlphaCutoff = Particle.AlphaCutoff;
    Snapshot.Options.AlphaBlend =
        Particle.BlendMode == ParticleBlendMode::AlphaBlend;
    Snapshot.Options.Outlined = Particle.Outlined;
    Result.push_back(Snapshot);
  }
  return Result;
}

void Scene::advanceDecals(float DeltaTime) {
  if (!std::isfinite(DeltaTime) || DeltaTime <= 0)
    return;
  for (auto &Decal : State->Decals)
    if (Decal.Lifetime > 0)
      Decal.Age += DeltaTime;
  std::erase_if(State->Decals, [](const Impl::Decal &Decal) {
    return Decal.Lifetime > 0 && Decal.Age >= Decal.Lifetime;
  });
}

Error Scene::addDecal(const DecalOptions &Options) {
  if (!math::isFinite(Options.Position) || !math::isFinite(Options.Normal) ||
      !std::isfinite(Options.Size[0]) || !std::isfinite(Options.Size[1]) ||
      Options.Size[0] <= 0 || Options.Size[1] <= 0 ||
      !std::isfinite(Options.RotationDegrees) ||
      !std::isfinite(Options.NormalOffset) || Options.NormalOffset < 0 ||
      !std::isfinite(Options.Lifetime) || Options.Lifetime < 0 ||
      !tint(Options.Color) || !std::isfinite(Options.AlphaCutoff) ||
      Options.AlphaCutoff < 0 || Options.AlphaCutoff > 1)
    return makeError("tengine: invalid decal options");
  auto Normal = math::normalized(Options.Normal);
  if (!Normal)
    return Normal.takeError();
  if (!State->Assets)
    return makeError("tengine: scene has no asset manager");
  auto SpriteData = State->Assets->sprite(Options.Sprite);
  if (!SpriteData)
    return SpriteData.takeError();
  if (Options.Frame >= (*SpriteData)->Frames.size())
    return makeError("tengine: decal sprite frame out of range");

  math::Quaternion Align{1, 0, 0, 0};
  if (Normal->Z >= -0.999f) {
    auto Rot = math::normalized(
        math::Quaternion{-Normal->Y, Normal->X, 0, 1.0f + Normal->Z});
    if (!Rot)
      return Rot.takeError();
    Align = *Rot;
  }
  auto Roll = math::Quaternion::fromEulerDegrees(0, 0, Options.RotationDegrees);
  if (!Roll)
    return Roll.takeError();
  auto Facing = math::normalized(Align * *Roll);
  if (!Facing)
    return Facing.takeError();

  const math::Vector3 Pos = Options.Position + *Normal * Options.NormalOffset;
  auto Matrix = math::Transform{Pos, *Facing, {1, 1, 1}}.matrix();
  if (!Matrix)
    return Matrix.takeError();

  constexpr size_t MaxDecals = 512;
  if (State->Decals.size() >= MaxDecals)
    State->Decals.erase(State->Decals.begin());

  Impl::Decal Entry;
  Entry.Sprite = Options.Sprite;
  Entry.Frame = Options.Frame;
  Entry.Placement = *Matrix;
  Entry.FacingRotation = *Facing;
  Entry.Options.Size = Options.Size;
  Entry.Options.Pivot = {0.5f, 0.5f};
  Entry.Options.Orientation = SpriteOrientation::Fixed;
  Entry.Options.Shading =
      Options.Unlit ? SpriteShading::AuthoredColor : SpriteShading::CelLit;
  Entry.Options.Tint = Options.Color;
  Entry.Options.LightingNormal = {0, 0, 1};
  Entry.Options.AlphaCutoff = Options.AlphaCutoff;
  Entry.Options.AlphaBlend = Options.AlphaBlend;
  Entry.Options.Outlined = Options.Outlined;
  Entry.Lifetime = Options.Lifetime;
  State->Decals.push_back(Entry);
  return Error::success();
}

void Scene::clearDecals() { State->Decals.clear(); }

size_t Scene::decalCount() const { return State->Decals.size(); }

Expected<std::vector<DecalSnapshot>> Scene::decalSnapshots() const {
  std::vector<DecalSnapshot> Result;
  Result.reserve(State->Decals.size());
  for (const auto &Decal : State->Decals)
    Result.push_back({Decal.Sprite, Decal.Frame, Decal.Placement,
                      Decal.FacingRotation, Decal.Options});
  return Result;
}

namespace detail {
void SceneAccess::beginTick(Scene &Scene) { Scene.beginSimulationTick(); }

void SceneAccess::finishTick(Scene &Scene, float DeltaTime) {
  Scene.advanceSpriteAnimations(DeltaTime);
  Scene.advanceParticles(DeltaTime);
  Scene.advanceDecals(DeltaTime);
  Scene.State->Simulating = false;
}

void SceneAccess::resetInterpolation(Scene &Scene) {
  for (auto &Node : Scene.State->Nodes)
    if (Node.Alive)
      Node.Previous = Node.Current;
  for (auto &Particle : Scene.State->Particles)
    Particle.PreviousPosition = Particle.Position;
  Scene.State->PreviousCamera = Scene.State->Camera;
  Scene.State->Simulating = false;
}
} // namespace detail
} // namespace tengine::scene

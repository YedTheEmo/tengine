//==-------------------- Scene.h - World representation --------------------==//
//
// Scene objects, hierarchy, cameras, and collider associations.
//
//==------------------------------------------------------------------------==//

#ifndef TENGINE_SCENE_SCENE_H
#define TENGINE_SCENE_SCENE_H

#include "tengine/Assets/Model/Model.h"
#include "tengine/Camera/Camera.h"
#include "tengine/Physics/CollisionResponse/Response.h"
#include "tengine/Scene/Decals.h"
#include "tengine/Scene/HexMap.h"
#include "tengine/Scene/Particles.h"
#include "tengine/Scene/Sprite.h"

#include <cstdint>
#include <memory>
#include <optional>
#include <string>
#include <variant>
#include <vector>

namespace tengine::scene {
namespace detail {
class SceneAccess;
} // namespace detail
class Scene;

struct SceneID {
  uint64_t Value = 0;
  bool operator==(const SceneID &) const = default;
};

class ObjectHandle {
public:
  ObjectHandle() = default;
  bool operator==(const ObjectHandle &) const = default;

private:
  friend class Scene;
  SceneID Owner;
  uint32_t Index = 0;
  uint32_t Generation = 0;
};

struct ModelOptions {
  std::optional<assets::TextureHandle> TextureOverride;
  std::array<float, 4> Tint = {1, 1, 1, 1};
  std::optional<bool> Unlit;
  bool Outlined = true;
};

struct CameraInstance {
  camera::Camera Camera;
  std::optional<ObjectHandle> Parent;
};

struct ColliderOffset {
  math::Vector3 Position;
  math::Quaternion Rotation;
};

struct ColliderAssociation {
  physics::ColliderHandle Collider;
  ColliderOffset Offset;
};

struct CollisionResult {
  math::Transform ObjectWorldPose;
  physics::Response ColliderResponse;
};

struct ObjectSnapshot {
  ObjectHandle Object;
  math::Matrix4 WorldMatrix;
  math::Quaternion WorldRotation;
  bool Visible = true;
  std::variant<std::monostate, assets::MeshHandle, assets::ModelHandle,
               assets::SpriteHandle>
      Resource;
  assets::Material Material;
  ModelOptions Model;
  SpriteState Sprite;
};

class Scene {
public:
  static Expected<std::unique_ptr<Scene>>
  create(CompiledHexMap Map, assets::AssetScope &Resources,
         const assets::AssetManager &Assets);
  ~Scene();
  Scene(const Scene &) = delete;
  Scene &operator=(const Scene &) = delete;

  SceneID id() const;
  const HexMap &hexMap() const;
  Expected<std::optional<HexCoordinate>>
  tileAt(math::Vector3 WorldPosition) const;
  Expected<math::Vector3> tilePosition(const HexPosition &Position) const;
  Expected<std::optional<ObjectHandle>> objectByID(const std::string &ID) const;
  Error setObjectID(ObjectHandle Object, const std::string &ID);

  Expected<MapPose> marker(const std::string &ID) const;
  Expected<CameraInstance> cameraMarker(const std::string &ID) const;
  Error selectCameraMarker(const std::string &ID);
  Expected<bool> barrierOpen(const std::string &ID) const;
  Error setBarrierOpen(const std::string &ID, bool Open);

  Expected<ObjectHandle> createObject(const math::Transform &Transform = {});
  Expected<ObjectHandle> createMesh(assets::MeshHandle Mesh,
                                    const math::Transform &Transform = {},
                                    const assets::Material &Material = {});
  Expected<ObjectHandle> createModel(assets::ModelHandle Model,
                                     const math::Transform &Transform = {},
                                     const ModelOptions &Options = {});
  Expected<ObjectHandle> createSprite(assets::SpriteHandle Sprite,
                                      const math::Transform &Transform = {},
                                      const SpriteOptions &Options = {});

  Expected<SpriteState> sprite(ObjectHandle Object) const;
  Error setSpriteOptions(ObjectHandle Object, const SpriteOptions &Options);
  Error setSpriteFrame(ObjectHandle Object, uint32_t Frame);
  Error playSprite(ObjectHandle Object, const std::string &Clip,
                   const SpritePlaybackOptions &Options = {});
  Error pauseSprite(ObjectHandle Object);
  Error resumeSprite(ObjectHandle Object);

  Error emitParticles(uint32_t Count, const ParticleEmitterOptions &Options);
  void clearParticles();
  size_t particleCount() const;
  Expected<std::vector<ParticleSnapshot>>
  particleSnapshots(float Interpolation = 1) const;

  Error addDecal(const DecalOptions &Options);
  void clearDecals();
  size_t decalCount() const;
  Expected<std::vector<DecalSnapshot>> decalSnapshots() const;
  Expected<ObjectHandle> createModelAt(assets::ModelHandle Model,
                                       const HexPlacementPose &Placement,
                                       const ModelOptions &Options = {});

  bool contains(ObjectHandle Object) const;
  Error removeSubtree(ObjectHandle Object);

  Expected<math::Transform> transform(ObjectHandle Object) const;
  Error setTransform(ObjectHandle Object, const math::Transform &Transform);
  Expected<std::optional<ObjectHandle>> parent(ObjectHandle Object) const;
  Error setParent(ObjectHandle Object, std::optional<ObjectHandle> Parent = {});
  Error setVisible(ObjectHandle Object, bool Visible);
  Error setMaterial(ObjectHandle Object, const assets::Material &Material);
  Error setModelOptions(ObjectHandle Object, const ModelOptions &Options);
  Expected<math::Matrix4> worldMatrix(ObjectHandle Object) const;
  Expected<math::Quaternion> worldRotation(ObjectHandle Object) const;

  Error setActiveCamera(const CameraInstance &Camera);
  bool hasActiveCamera() const;
  Expected<CameraInstance> activeCamera() const;
  Expected<std::vector<ObjectSnapshot>> snapshot(float Interpolation = 1) const;
  Expected<camera::Matrices> cameraMatrices(uint32_t Width, uint32_t Height,
                                            float Interpolation = 1) const;

  Expected<physics::ColliderHandle>
  attachCollider(ObjectHandle Object, const physics::Shape &Shape,
                 const ColliderOffset &Offset = {});
  Expected<physics::ColliderHandle>
  attachModelCollider(ObjectHandle Object, assets::ModelHandle Model,
                      const assets::AssetManager &Assets,
                      const ColliderOffset &Offset = {});
  Error removeCollider(ObjectHandle Object);
  Expected<std::optional<ColliderAssociation>>
  colliderForObject(ObjectHandle Object) const;
  Expected<std::optional<ObjectHandle>>
  objectForCollider(physics::ColliderHandle Collider) const;
  Expected<CollisionResult>
  applyCollisionResponse(ObjectHandle Object, math::Vector3 Displacement,
                         const physics::ResponseOptions &Options = {});
  const physics::World &physics() const;

private:
  friend class detail::SceneAccess;
  void beginSimulationTick();
  void advanceSpriteAnimations(float DeltaTime);
  void advanceParticles(float DeltaTime);
  void advanceDecals(float DeltaTime);
  struct Impl;
  explicit Scene(std::unique_ptr<Impl> State);
  std::unique_ptr<Impl> State;
};
} // namespace tengine::scene

#endif // TENGINE_SCENE_SCENE_H

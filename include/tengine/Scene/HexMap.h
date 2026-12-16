//==------------------------- HexMap.h - Hex maps --------------------------==//
//
// Hex coordinates, map definitions, and compiled geometry.
//
//==------------------------------------------------------------------------==//

#ifndef TENGINE_SCENE_HEXMAP_H
#define TENGINE_SCENE_HEXMAP_H

#include "tengine/Assets/Manifest.h"
#include "tengine/Assets/Model/Model.h"
#include "tengine/Assets/Texture/Texture.h"
#include "tengine/Assets/VFS/VirtualFileSystem.h"
#include "tengine/Camera/Camera.h"
#include "tengine/Math/Math.h"
#include "tengine/Physics/CollisionDetection/Shapes.h"

#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <variant>
#include <vector>

namespace tengine::scene {
inline constexpr uint32_t HexMapFormatVersion = 3;

struct HexCoordinate {
  int32_t Q = 0;
  int32_t R = 0;
  bool operator==(const HexCoordinate &) const = default;
};
enum class HexSide { East, NorthEast, NorthWest, West, SouthWest, SouthEast };

struct HexEdge {
  HexCoordinate Cell;
  HexSide Side = HexSide::East;
  bool operator==(const HexEdge &) const = default;
};

struct HexLayout {
  float Radius = 1;
  math::Vector3 Origin;
};

struct HexPosition {
  HexCoordinate Cell;
  math::Vector3 LocalOffset;
};

struct HexPlacementPose {
  HexPosition Position;
  math::Quaternion Rotation;
  math::Vector3 Scale = {1, 1, 1};
};

struct MapPose {
  math::Vector3 Position;
  math::Quaternion Rotation;
};

Expected<HexCoordinate> neighbour(HexCoordinate Cell, HexSide Side);
HexSide opposite(HexSide Side);
Expected<HexEdge> canonicalEdge(HexEdge Edge);
Expected<math::Vector3> tileToWorld(const HexLayout &Layout,
                                    const HexPosition &Position);
Expected<HexCoordinate> worldToTile(const HexLayout &Layout,
                                    math::Vector3 Position);
Expected<math::Transform> worldTransform(const HexLayout &Layout,
                                         const HexPlacementPose &Placement);

struct HexMaterial {
  std::string ID;
  std::optional<assets::vfs::Path> Texture;
  assets::TextureOptions Sampling;
  std::array<float, 4> Tint = {1, 1, 1, 1};
  bool Unlit = false;
  bool Outlined = true;
};

enum class HexTileType { Ground, Water, Open };

enum class HexSmoothness { Straight, Curved };

struct HexCell {
  HexCoordinate Coordinate;
  std::optional<std::string> FloorMaterial;
  HexTileType Type = HexTileType::Ground;
  float Height = 0;
};
enum class HexBoundaryKind { Open, Solid, Barrier };

struct HexBoundary {
  HexEdge Edge;
  HexBoundaryKind Kind = HexBoundaryKind::Solid;
  std::optional<std::string> Material;
  std::optional<float> Height;
  std::optional<float> Thickness;
  std::string BarrierID;
  bool InitiallyOpen = false;
  HexSmoothness Smoothness = HexSmoothness::Straight;
};

struct HexMapDefaults {
  std::string FloorMaterial = "floor";
  std::string WallMaterial = "wall";
  float WallHeight = 3;
  float WallThickness = .2f;
};
enum class MapModelCollision { None, Box, ModelMesh };

struct MapModelCollider {
  MapModelCollision Mode = MapModelCollision::None;
  math::Vector3 BoxHalfExtents = {.5f, .5f, .5f};
  MapPose BoxLocalPose;
};

struct HexModelPlacement {
  std::string ID;
  assets::vfs::Path Model;
  HexPlacementPose Pose;
  MapModelCollider Collision;
};

struct HexMarker {
  std::string ID;
  HexPosition Position;
  math::Quaternion Rotation;
};

struct HexCameraMarker {
  std::string ID;
  HexPosition Position;
  math::Quaternion Rotation;
  camera::Projection Projection = camera::Perspective{};
};

struct HexMapLayer {
  float Elevation = 4.0f;
  std::optional<float> WallHeight;
  std::vector<HexCell> Cells;
  std::vector<HexBoundary> EdgeOverrides;
  std::vector<HexModelPlacement> Models;
  std::vector<HexMarker> Markers;
  std::vector<HexCameraMarker> Cameras;
};

struct HexMapSource {
  std::string ID;
  HexLayout Layout;
  HexMapDefaults Defaults;
  std::vector<HexMaterial> Materials;
  std::vector<HexCell> Cells;
  std::vector<HexBoundary> EdgeOverrides;
  std::vector<HexModelPlacement> Models;
  std::vector<HexMarker> Markers;
  std::vector<HexCameraMarker> Cameras;
  std::vector<HexMapLayer> Layers;
  std::optional<std::string> DefaultCameraID;
};

struct HexMap {
  std::string ID;
  HexLayout Layout;
  HexMapDefaults Defaults;
  std::vector<HexCell> Cells;
  std::vector<HexBoundary> Boundaries;
};

Expected<math::Vector3> tileToWorld(const HexMap &Map,
                                    const HexPosition &Position);
Expected<math::Transform> worldTransform(const HexMap &Map,
                                         const HexPlacementPose &Placement);

const HexCell *findCell(const HexMap &Map, HexCoordinate Coordinate);
Expected<std::optional<HexCoordinate>> tileAt(const HexMap &Map,
                                              math::Vector3 WorldPosition);
Expected<const HexBoundary *> findBoundary(const HexMap &Map, HexEdge Edge);

struct HexSurface {
  assets::MeshData LocalGeometry;
  uint32_t MaterialIndex = 0;
};

struct HexCollider {
  MapPose LocalPose;
  std::variant<physics::Box, physics::TriangleMesh> Shape;
};

struct HexGeometry {
  std::vector<HexSurface> Surfaces;
  std::vector<HexCollider> Colliders;
};

struct CompiledHexBarrier {
  std::string ID;
  HexEdge Edge;
  MapPose WorldPose;
  HexGeometry LocalGeometry;
  bool InitiallyOpen = false;
};

struct CompiledHexModel {
  std::string ID;
  assets::vfs::Path Model;
  MapPose WorldPose;
  math::Vector3 VisualScale = {1, 1, 1};
  std::optional<HexCollider> RootLocalCollision;
};

struct CompiledHexMarker {
  std::string ID;
  MapPose WorldPose;
};

struct CompiledHexCamera {
  std::string ID;
  MapPose WorldPose;
  camera::Projection Projection = camera::Perspective{};
};

struct CompiledHexMap {
  uint32_t FormatVersion = HexMapFormatVersion;
  HexMap Map;
  assets::AssetManifest Resources;
  std::vector<HexMaterial> Materials;
  HexGeometry OriginLocalGeometry;
  std::vector<CompiledHexBarrier> Barriers;
  std::vector<CompiledHexModel> Models;
  std::vector<CompiledHexMarker> Markers;
  std::vector<CompiledHexCamera> Cameras;
  std::optional<std::string> DefaultCameraID;
};

Error validate(const HexMapSource &Source);
Error validate(const CompiledHexMap &Map);
Expected<std::vector<std::byte>> encodeHexMap(const CompiledHexMap &Map);
Expected<CompiledHexMap> decodeHexMap(std::span<const std::byte> Bytes);
Expected<CompiledHexMap> loadHexMap(const assets::vfs::FileSystem &Content,
                                    const assets::vfs::Path &Path);
} // namespace tengine::scene

#endif // TENGINE_SCENE_HEXMAP_H

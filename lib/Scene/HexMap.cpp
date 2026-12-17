#include "tengine/Scene/HexMap.h"

#include <algorithm>
#include <cmath>
#include <limits>
#include <map>
#include <set>
#include <tuple>
#include <type_traits>

namespace tengine::scene {

static auto key(HexCoordinate Cell) { return std::pair{Cell.Q, Cell.R}; }

static auto key(HexEdge Edge) {
  return std::tuple{Edge.Cell.Q, Edge.Cell.R, Edge.Side};
}

static Error layout(const HexLayout &Layout) {
  if (!std::isfinite(Layout.Radius) || Layout.Radius <= 0 ||
      !math::isFinite(Layout.Origin))
    return makeError(
        "tengine: hex layout requires finite origin and positive radius");
  return Error::success();
}

static Error defaults(const HexMapDefaults &Defaults) {
  if (Defaults.FloorMaterial.empty() || Defaults.WallMaterial.empty() ||
      !std::isfinite(Defaults.WallHeight) || Defaults.WallHeight <= 0 ||
      !std::isfinite(Defaults.WallThickness) || Defaults.WallThickness <= 0)
    return makeError("tengine: invalid hex-map defaults");
  return Error::success();
}

static Error pose(const MapPose &Pose) {
  auto Rotation = math::normalized(Pose.Rotation);
  if (!math::isFinite(Pose.Position) || !Rotation)
    return makeError("tengine: invalid map pose");
  return Error::success();
}

static Error material(const HexMaterial &Material) {
  const auto &S = Material.Sampling;
  auto Filter = [](assets::TextureFilter F) {
    return F == assets::TextureFilter::Nearest ||
           F == assets::TextureFilter::Linear;
  };
  auto Wrap = [](assets::TextureWrap W) {
    return W == assets::TextureWrap::Repeat ||
           W == assets::TextureWrap::ClampToEdge ||
           W == assets::TextureWrap::MirroredRepeat;
  };
  if (Material.ID.empty() || (Material.Texture && Material.Texture->empty()) ||
      !Filter(S.Minification) || !Filter(S.Magnification) || !Wrap(S.U) ||
      !Wrap(S.V) ||
      !std::all_of(Material.Tint.begin(), Material.Tint.end(),
                   [](float Value) { return std::isfinite(Value); }))
    return makeError("tengine: invalid hex material");
  return Error::success();
}

static Error boundary(const HexBoundary &Boundary) {
  if (Boundary.Smoothness != HexSmoothness::Straight &&
      Boundary.Smoothness != HexSmoothness::Curved)
    return makeError("tengine: invalid edge smoothness");
  auto Edge = canonicalEdge(Boundary.Edge);
  if (!Edge ||
      (Boundary.Kind != HexBoundaryKind::Open &&
       Boundary.Kind != HexBoundaryKind::Solid &&
       Boundary.Kind != HexBoundaryKind::Barrier) ||
      (Boundary.Height &&
       (!std::isfinite(*Boundary.Height) || *Boundary.Height <= 0)) ||
      (Boundary.Thickness &&
       (!std::isfinite(*Boundary.Thickness) || *Boundary.Thickness <= 0)) ||
      (Boundary.Material && Boundary.Material->empty()) ||
      (Boundary.Kind == HexBoundaryKind::Barrier &&
       Boundary.BarrierID.empty()) ||
      (Boundary.Kind != HexBoundaryKind::Barrier &&
       (!Boundary.BarrierID.empty() || Boundary.InitiallyOpen)))
    return makeError("tengine: invalid hex boundary");
  return Error::success();
}

static Error collider(const HexCollider &Collider) {
  if (auto Failure = pose(Collider.LocalPose))
    return Failure;
  return std::visit(
      [](const auto &Shape) -> Error {
        using T = std::decay_t<decltype(Shape)>;
        if constexpr (std::is_same_v<T, physics::Box>) {
          if (!math::isFinite(Shape.HalfExtents) || Shape.HalfExtents.X <= 0 ||
              Shape.HalfExtents.Y <= 0 || Shape.HalfExtents.Z <= 0)
            return makeError("tengine: invalid compiled collision box");
        } else {
          const auto Count = Shape.Indices.empty() ? Shape.Positions.size()
                                                   : Shape.Indices.size();
          if (!Count || Count % 3 ||
              Count > std::numeric_limits<uint32_t>::max() ||
              Shape.Positions.size() > std::numeric_limits<uint32_t>::max())
            return makeError("tengine: invalid compiled collision triangles");
          for (const auto Position : Shape.Positions)
            if (!math::isFinite(Position))
              return makeError("tengine: non-finite compiled collision vertex");
          for (const auto Index : Shape.Indices)
            if (Index >= Shape.Positions.size())
              return makeError(
                  "tengine: compiled collision index exceeds vertex bounds");
          bool Usable = false;
          for (size_t I = 0; I < Count; I += 3) {
            const auto A =
                Shape.Positions[Shape.Indices.empty() ? I : Shape.Indices[I]];
            const auto B =
                Shape.Positions[Shape.Indices.empty() ? I + 1
                                                      : Shape.Indices[I + 1]];
            const auto C =
                Shape.Positions[Shape.Indices.empty() ? I + 2
                                                      : Shape.Indices[I + 2]];
            const auto Area = math::cross(B - A, C - A);
            if (!math::isFinite(Area))
              return makeError(
                  "tengine: compiled collision triangle overflows");
            Usable |= Area != math::Vector3{};
          }
          if (!Usable)
            return makeError(
                "tengine: compiled collision mesh has no usable triangles");
        }
        return Error::success();
      },
      Collider.Shape);
}

Expected<HexCoordinate> neighbour(HexCoordinate Cell, HexSide Side) {
  constexpr int Offsets[6][2] = {{1, 0},  {1, -1}, {0, -1},
                                 {-1, 0}, {-1, 1}, {0, 1}};
  const auto Index = static_cast<unsigned>(Side);
  if (Index >= 6)
    return makeError("tengine: invalid hex side");
  const int64_t Q = int64_t(Cell.Q) + Offsets[Index][0];
  const int64_t R = int64_t(Cell.R) + Offsets[Index][1];
  if (Q < std::numeric_limits<int32_t>::min() ||
      Q > std::numeric_limits<int32_t>::max() ||
      R < std::numeric_limits<int32_t>::min() ||
      R > std::numeric_limits<int32_t>::max())
    return makeError("tengine: hex neighbor coordinate overflow");
  return HexCoordinate{static_cast<int32_t>(Q), static_cast<int32_t>(R)};
}

HexSide opposite(HexSide Side) {
  const auto Index = static_cast<unsigned>(Side);
  return Index < 6 ? static_cast<HexSide>((Index + 3) % 6) : Side;
}

Expected<HexEdge> canonicalEdge(HexEdge Edge) {
  auto Other = neighbour(Edge.Cell, Edge.Side);
  if (!Other)
    return Other.takeError();
  return key(*Other) < key(Edge.Cell) ? HexEdge{*Other, opposite(Edge.Side)}
                                      : Edge;
}

Expected<math::Vector3> tileToWorld(const HexLayout &Layout,
                                    const HexPosition &Position) {
  if (auto Failure = layout(Layout))
    return Failure;
  if (!math::isFinite(Position.LocalOffset))
    return makeError("tengine: hex local offset must be finite");

  // Convert pointy-top axial coordinates into the world XZ plane.
  const double X = Layout.Origin.X +
                   std::sqrt(3.0) * Layout.Radius *
                       (double(Position.Cell.Q) + double(Position.Cell.R) / 2) +
                   Position.LocalOffset.X;
  const double Y = double(Layout.Origin.Y) + Position.LocalOffset.Y;
  const double Z = Layout.Origin.Z + 1.5 * Layout.Radius * Position.Cell.R +
                   Position.LocalOffset.Z;
  const double Limit = std::numeric_limits<float>::max();
  if (!std::isfinite(X) || !std::isfinite(Y) || !std::isfinite(Z) ||
      std::abs(X) > Limit || std::abs(Y) > Limit || std::abs(Z) > Limit)
    return makeError("tengine: hex world position overflow");
  return math::Vector3{static_cast<float>(X), static_cast<float>(Y),
                       static_cast<float>(Z)};
}

Expected<HexCoordinate> worldToTile(const HexLayout &Layout,
                                    math::Vector3 Position) {
  if (auto Failure = layout(Layout))
    return Failure;
  if (!math::isFinite(Position))
    return makeError("tengine: tile query position must be finite");
  const double X = (double(Position.X) - Layout.Origin.X) / Layout.Radius;
  const double Z = (double(Position.Z) - Layout.Origin.Z) / Layout.Radius;
  const double Q = X / std::sqrt(3.0) - Z / 3;
  const double R = 2 * Z / 3;
  if (Q < double(std::numeric_limits<int32_t>::min()) - 2 ||
      Q > double(std::numeric_limits<int32_t>::max()) + 2 ||
      R < double(std::numeric_limits<int32_t>::min()) - 2 ||
      R > double(std::numeric_limits<int32_t>::max()) + 2)
    return makeError("tengine: tile query exceeds coordinate limits");

  // Choose the nearest integer cube coordinate; break ties by axial coordinate.
  double Best = std::numeric_limits<double>::infinity();
  HexCoordinate Result;
  const int64_t BaseQ = static_cast<int64_t>(std::floor(Q));
  const int64_t BaseR = static_cast<int64_t>(std::floor(R));
  for (int64_t CQ = BaseQ - 1; CQ <= BaseQ + 2; ++CQ)
    for (int64_t CR = BaseR - 1; CR <= BaseR + 2; ++CR) {
      if (CQ < std::numeric_limits<int32_t>::min() ||
          CQ > std::numeric_limits<int32_t>::max() ||
          CR < std::numeric_limits<int32_t>::min() ||
          CR > std::numeric_limits<int32_t>::max())
        continue;
      const double DQ = CQ - Q;
      const double DR = CR - R;
      const double Distance = DQ * DQ + DR * DR + (DQ + DR) * (DQ + DR);
      const HexCoordinate Candidate{static_cast<int32_t>(CQ),
                                    static_cast<int32_t>(CR)};
      if (Distance < Best ||
          (Distance == Best && key(Candidate) < key(Result))) {
        Best = Distance;
        Result = Candidate;
      }
    }
  if (!std::isfinite(Best))
    return makeError("tengine: no representable tile for world position");
  return Result;
}

Expected<math::Transform> worldTransform(const HexLayout &Layout,
                                         const HexPlacementPose &Placement) {
  auto Position = tileToWorld(Layout, Placement.Position);
  if (!Position)
    return Position.takeError();
  auto Rotation = math::normalized(Placement.Rotation);
  if (!Rotation)
    return Rotation.takeError();
  math::Transform Result{*Position, *Rotation, Placement.Scale};
  auto Matrix = Result.matrix();
  if (!Matrix)
    return Matrix.takeError();
  return Result;
}

Expected<math::Vector3> tileToWorld(const HexMap &Map,
                                    const HexPosition &Position) {
  const auto *Cell = findCell(Map, Position.Cell);
  if (!Cell)
    return makeError("tengine: tile position references a missing cell");
  auto WorldPosition = tileToWorld(Map.Layout, Position);
  if (!WorldPosition)
    return WorldPosition.takeError();
  WorldPosition->Y += Cell->Height;
  if (!math::isFinite(*WorldPosition))
    return makeError("tengine: tile position overflows");
  return *WorldPosition;
}

Expected<math::Transform> worldTransform(const HexMap &Map,
                                         const HexPlacementPose &Placement) {
  auto Transform = worldTransform(Map.Layout, Placement);
  if (!Transform)
    return Transform.takeError();
  auto Position = tileToWorld(Map, Placement.Position);
  if (!Position)
    return Position.takeError();
  Transform->Position = *Position;
  return *Transform;
}

const HexCell *findCell(const HexMap &Map, HexCoordinate Coordinate) {
  auto Found = std::find_if(
      Map.Cells.begin(), Map.Cells.end(),
      [&](const HexCell &Cell) { return Cell.Coordinate == Coordinate; });
  return Found == Map.Cells.end() ? nullptr : &*Found;
}

Expected<std::optional<HexCoordinate>> tileAt(const HexMap &Map,
                                              math::Vector3 Position) {
  auto Cell = worldToTile(Map.Layout, Position);
  if (!Cell)
    return Cell.takeError();
  return findCell(Map, *Cell) ? std::optional<HexCoordinate>{*Cell}
                              : std::optional<HexCoordinate>{};
}

Expected<const HexBoundary *> findBoundary(const HexMap &Map, HexEdge Edge) {
  auto Canonical = canonicalEdge(Edge);
  if (!Canonical)
    return Canonical.takeError();
  auto Found = std::find_if(
      Map.Boundaries.begin(), Map.Boundaries.end(),
      [&](const HexBoundary &Boundary) { return Boundary.Edge == *Canonical; });
  return Found == Map.Boundaries.end()
             ? static_cast<const HexBoundary *>(nullptr)
             : &*Found;
}

Error validate(const HexMapSource &Source) {
  if (Source.ID.empty() || Source.Cells.empty())
    return makeError("tengine: hex map requires an ID and at least one cell");
  if (auto Failure = layout(Source.Layout))
    return Failure;
  if (auto Failure = defaults(Source.Defaults))
    return Failure;
  std::set<std::string> Materials{"floor", "wall", "water"};
  std::set<std::string> Authored;
  for (const auto &Value : Source.Materials) {
    if (auto Failure = material(Value))
      return Failure;
    if (!Authored.insert(Value.ID).second)
      return makeError("tengine: duplicate map material ID");
    Materials.insert(Value.ID);
  }
  if (!Materials.contains(Source.Defaults.FloorMaterial) ||
      !Materials.contains(Source.Defaults.WallMaterial))
    return makeError("tengine: undefined default map material");
  std::set<std::string> ObjectIDs;
  std::set<std::string> Markers;
  std::set<std::string> Cameras;
  auto ValidateLayer = [&](float Elevation,
                           const std::vector<HexCell> &LayerCells,
                           const std::vector<HexBoundary> &LayerEdges,
                           const std::vector<HexModelPlacement> &LayerModels,
                           const std::vector<HexMarker> &LayerMarkers,
                           const std::vector<HexCameraMarker> &LayerCameras,
                           float &MaxHeight) -> Error {
    std::set<std::pair<int32_t, int32_t>> Cells;
    MaxHeight = -std::numeric_limits<float>::infinity();
    for (const auto &Cell : LayerCells) {
      if (!std::isfinite(Cell.Height) ||
          !std::isfinite(Source.Layout.Origin.Y + Elevation + Cell.Height) ||
          (Cell.Type != HexTileType::Ground &&
           Cell.Type != HexTileType::Water && Cell.Type != HexTileType::Open))
        return makeError("tengine: invalid tile type or height");
      if (!Cells.insert(key(Cell.Coordinate)).second ||
          (Cell.FloorMaterial && !Materials.contains(*Cell.FloorMaterial)))
        return makeError("tengine: duplicate cell or undefined floor material");
      if (auto Position = tileToWorld(Source.Layout, {Cell.Coordinate, {}});
          !Position)
        return Position.takeError();
      MaxHeight = std::max(MaxHeight, Elevation + Cell.Height);
    }
    std::set<std::tuple<int32_t, int32_t, HexSide>> Edges;
    for (const auto &Edge : LayerEdges) {
      if (auto Failure = boundary(Edge))
        return Failure;
      auto Canonical = canonicalEdge(Edge.Edge);
      auto Other = neighbour(Edge.Edge.Cell, Edge.Edge.Side);
      if (!Canonical || !Other || !Edges.insert(key(*Canonical)).second ||
          (!Cells.contains(key(Edge.Edge.Cell)) &&
           !Cells.contains(key(*Other))) ||
          (Edge.Material && !Materials.contains(*Edge.Material)))
        return makeError(
            "tengine: duplicate, unrelated or invalid map boundary");
      if (Edge.Kind == HexBoundaryKind::Barrier &&
          !ObjectIDs.insert(Edge.BarrierID).second)
        return makeError("tengine: duplicate barrier ID");
    }
    for (const auto &Model : LayerModels) {
      auto Transform = worldTransform(Source.Layout, Model.Pose);
      if (Model.ID.empty() || Model.ID.starts_with("@engine/") ||
          !ObjectIDs.insert(Model.ID).second || Model.Model.empty() ||
          !Cells.contains(key(Model.Pose.Position.Cell)) || !Transform ||
          Model.Pose.Scale.X == 0 || Model.Pose.Scale.Y == 0 ||
          Model.Pose.Scale.Z == 0)
        return makeError("tengine: invalid model placement");
      if (Model.Collision.Mode != MapModelCollision::None &&
          Model.Collision.Mode != MapModelCollision::Box &&
          Model.Collision.Mode != MapModelCollision::ModelMesh)
        return makeError("tengine: invalid model collision mode");
      if (Model.Collision.Mode == MapModelCollision::Box) {
        if (auto Failure =
                collider({Model.Collision.BoxLocalPose,
                          physics::Box{Model.Collision.BoxHalfExtents}}))
          return Failure;
      }
    }
    for (const auto &Marker : LayerMarkers) {
      if (Marker.ID.empty() || !Markers.insert(Marker.ID).second ||
          !Cells.contains(key(Marker.Position.Cell)))
        return makeError("tengine: invalid or duplicate marker");
      auto Position = tileToWorld(Source.Layout, Marker.Position);
      if (!Position)
        return Position.takeError();
      if (auto Failure = pose({*Position, Marker.Rotation}))
        return Failure;
    }
    for (const auto &Marker : LayerCameras) {
      if (Marker.ID.empty() || !Cameras.insert(Marker.ID).second ||
          !Cells.contains(key(Marker.Position.Cell)))
        return makeError("tengine: invalid or duplicate camera marker");
      auto Position = tileToWorld(Source.Layout, Marker.Position);
      if (!Position)
        return Position.takeError();
      camera::Camera Camera;
      if (auto Failure = Camera.setView(
              camera::CustomView{*Position, Marker.Rotation, {}}))
        return Failure;
      if (auto Failure = Camera.setProjection(Marker.Projection))
        return Failure;
    }
    return Error::success();
  };

  float PrevMaxHeight = 0;
  if (auto Failure =
          ValidateLayer(0.0f, Source.Cells, Source.EdgeOverrides, Source.Models,
                        Source.Markers, Source.Cameras, PrevMaxHeight))
    return Failure;
  constexpr float FloorThickness = 0.2f;
  for (const auto &Layer : Source.Layers) {
    if (Layer.Cells.empty() || !std::isfinite(Layer.Elevation))
      return makeError(
          "tengine: stacked layer requires cells and finite elevation");
    if (Layer.WallHeight &&
        (!std::isfinite(*Layer.WallHeight) || *Layer.WallHeight <= 0))
      return makeError("tengine: invalid stacked layer wall height");
    if (Layer.Elevation <= PrevMaxHeight + FloorThickness)
      return makeError(
          "tengine: upper layer elevation must clear lower layer terrain");
    float LayerMaxHeight = 0;
    if (auto Failure = ValidateLayer(
            Layer.Elevation, Layer.Cells, Layer.EdgeOverrides, Layer.Models,
            Layer.Markers, Layer.Cameras, LayerMaxHeight))
      return Failure;
    PrevMaxHeight = LayerMaxHeight;
  }
  if (Source.DefaultCameraID && !Cameras.contains(*Source.DefaultCameraID))
    return makeError("tengine: default camera marker does not exist");
  for (const auto &ID : ObjectIDs)
    if (ID.empty() || ID.starts_with("@engine/"))
      return makeError(
          "tengine: authored object ID uses the reserved engine prefix");
  return Error::success();
}

Error validate(const CompiledHexMap &Map) {
  if (Map.FormatVersion != HexMapFormatVersion)
    return makeError("tengine: unsupported compiled map version");
  HexMapSource Source;
  Source.ID = Map.Map.ID;
  Source.Layout = Map.Map.Layout;
  Source.Defaults = Map.Map.Defaults;
  Source.Materials = Map.Materials;
  Source.Cells = Map.Map.Cells;
  Source.EdgeOverrides = Map.Map.Boundaries;
  if (auto Failure = validate(Source))
    return Failure;
  std::set<std::string> MaterialIDs;
  for (const auto &Material : Map.Materials)
    MaterialIDs.insert(Material.ID);
  if (!MaterialIDs.contains(Map.Map.Defaults.FloorMaterial) ||
      !MaterialIDs.contains(Map.Map.Defaults.WallMaterial))
    return makeError("tengine: compiled map is missing default materials");
  std::set<std::tuple<int32_t, int32_t, HexSide>> ExpectedEdges;
  for (const auto &Cell : Map.Map.Cells) {
    if (Cell.FloorMaterial && !MaterialIDs.contains(*Cell.FloorMaterial))
      return makeError("tengine: compiled cell references a missing material");
    for (unsigned I = 0; I < 6; ++I) {
      auto Edge = canonicalEdge({Cell.Coordinate, static_cast<HexSide>(I)});
      if (!Edge)
        return Edge.takeError();
      ExpectedEdges.insert(key(*Edge));
    }
  }
  if (ExpectedEdges.size() != Map.Map.Boundaries.size())
    return makeError("tengine: compiled map is missing boundary definitions");
  for (const auto &Boundary : Map.Map.Boundaries)
    if (!ExpectedEdges.contains(key(Boundary.Edge)) ||
        (Boundary.Material && !MaterialIDs.contains(*Boundary.Material)))
      return makeError(
          "tengine: compiled boundary or material reference is invalid");
  auto Geometry = [&](const HexGeometry &Value) -> Error {
    for (const auto &Surface : Value.Surfaces) {
      if (Surface.MaterialIndex >= Map.Materials.size())
        return makeError("tengine: compiled surface material index is invalid");
      if (auto Failure = assets::validate(Surface.LocalGeometry))
        return Failure;
    }
    for (const auto &Collider : Value.Colliders)
      if (auto Failure = collider(Collider))
        return Failure;
    return Error::success();
  };
  if (Map.OriginLocalGeometry.Surfaces.empty())
    return makeError("tengine: compiled map requires base drawing geometry");
  if (Map.OriginLocalGeometry.Colliders.empty() &&
      std::any_of(
          Map.Map.Cells.begin(), Map.Map.Cells.end(),
          [](const HexCell &Cell) { return Cell.Type == HexTileType::Ground; }))
    return makeError(
        "tengine: compiled Ground tiles require collision geometry");
  if (auto Failure = Geometry(Map.OriginLocalGeometry))
    return Failure;
  std::set<std::string> IDs;
  std::map<std::string, const HexBoundary *> Barriers;
  for (const auto &Boundary : Map.Map.Boundaries) {
    auto Canonical = canonicalEdge(Boundary.Edge);
    if (!Canonical || *Canonical != Boundary.Edge)
      return makeError("tengine: compiled boundary is not canonical");
    if (Boundary.Kind == HexBoundaryKind::Barrier)
      Barriers.emplace(Boundary.BarrierID, &Boundary);
  }
  for (const auto &Barrier : Map.Barriers) {
    const auto Found = Barriers.find(Barrier.ID);
    if (Barrier.ID.empty() || !IDs.insert(Barrier.ID).second ||
        Found == Barriers.end() || Found->second->Edge != Barrier.Edge ||
        Found->second->InitiallyOpen != Barrier.InitiallyOpen)
      return makeError("tengine: invalid compiled barrier reference");
    if (auto Failure = pose(Barrier.WorldPose))
      return Failure;
    if (Barrier.LocalGeometry.Surfaces.empty() ||
        Barrier.LocalGeometry.Colliders.empty())
      return makeError(
          "tengine: compiled barrier requires drawing and collision geometry");
    if (auto Failure = Geometry(Barrier.LocalGeometry))
      return Failure;
  }
  if (Map.Barriers.size() != Barriers.size())
    return makeError("tengine: compiled map is missing barrier geometry");
  std::set<std::string> ModelPaths;
  std::set<std::tuple<std::string, assets::TextureFilter, assets::TextureFilter,
                      assets::TextureWrap, assets::TextureWrap>>
      Textures;
  for (const auto &Request : Map.Resources.Resources) {
    auto Failure = std::visit(
        [&](const auto &Value) -> Error {
          using T = std::decay_t<decltype(Value)>;
          if constexpr (std::is_same_v<T, assets::DefaultFontRequest>) {
            if (Value.Face != assets::BuiltinFontFace::LexendRegular &&
                Value.Face != assets::BuiltinFontFace::LexendSemibold)
              return makeError(
                  "tengine: invalid compiled default font request");
          } else if (Value.Path.empty()) {
            return makeError("tengine: compiled asset request needs a path");
          }
          if constexpr (std::is_same_v<T, assets::TextureRequest>) {
            HexMaterial Check;
            Check.ID = "request";
            Check.Sampling = Value.Options;
            if (auto Error = material(Check))
              return Error;
            Textures.emplace(Value.Path.string(), Value.Options.Minification,
                             Value.Options.Magnification, Value.Options.U,
                             Value.Options.V);
          } else if constexpr (std::is_same_v<T, assets::ModelRequest>) {
            ModelPaths.insert(Value.Path.string());
          } else if constexpr (std::is_same_v<T, assets::FontRequest> ||
                               std::is_same_v<T, assets::DefaultFontRequest>) {
            return assets::validate(Value.Options);
          } else if constexpr (std::is_same_v<T, assets::ShaderRequest>) {
            if (Value.Stage != assets::ShaderStage::Vertex &&
                Value.Stage != assets::ShaderStage::Fragment)
              return makeError("tengine: invalid compiled shader stage");
          }
          return Error::success();
        },
        Request);
    if (Failure)
      return Failure;
  }
  for (const auto &Material : Map.Materials) {
    if (Material.Texture &&
        !Textures.contains({Material.Texture->string(),
                            Material.Sampling.Minification,
                            Material.Sampling.Magnification,
                            Material.Sampling.U, Material.Sampling.V}))
      return makeError(
          "tengine: material texture is missing from the map manifest");
  }
  for (const auto &Model : Map.Models) {
    if (Model.ID.empty() || Model.ID.starts_with("@engine/") ||
        !IDs.insert(Model.ID).second || Model.Model.empty() ||
        !ModelPaths.contains(Model.Model.string()) ||
        !math::isFinite(Model.VisualScale) || Model.VisualScale.X == 0 ||
        Model.VisualScale.Y == 0 || Model.VisualScale.Z == 0)
      return makeError("tengine: invalid compiled model placement or resource");
    if (auto Failure = pose(Model.WorldPose))
      return Failure;
    if (Model.RootLocalCollision)
      if (auto Failure = collider(*Model.RootLocalCollision))
        return Failure;
  }
  std::set<std::string> Markers;
  for (const auto &Marker : Map.Markers) {
    if (Marker.ID.empty() || !Markers.insert(Marker.ID).second)
      return makeError("tengine: duplicate compiled marker");
    if (auto Failure = pose(Marker.WorldPose))
      return Failure;
  }
  std::set<std::string> Cameras;
  for (const auto &Marker : Map.Cameras) {
    if (Marker.ID.empty() || !Cameras.insert(Marker.ID).second)
      return makeError("tengine: duplicate compiled camera marker");
    camera::Camera Camera;
    if (auto Failure = Camera.setView(camera::CustomView{
            Marker.WorldPose.Position, Marker.WorldPose.Rotation, {}}))
      return Failure;
    if (auto Failure = Camera.setProjection(Marker.Projection))
      return Failure;
  }
  if (Map.DefaultCameraID && !Cameras.contains(*Map.DefaultCameraID))
    return makeError("tengine: compiled default camera does not exist");
  return Error::success();
}
} // namespace tengine::scene

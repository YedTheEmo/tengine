#include "tengine/CLI/Compiler/HexMapCompiler.h"

#include "AssetInternals.h"
#include "tengine/Platform/Storage/Storage.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <exception>
#include <iterator>
#include <limits>
#include <map>
#include <numbers>
#include <optional>
#include <set>
#include <tuple>
#include <utility>

namespace tengine::cli {

using namespace scene;

namespace {
struct BuildFailure {
  Error Failure;
};
} // namespace

static void require(Error Failure) {
  if (Failure)
    throw BuildFailure{std::move(Failure)};
}

template <typename T> static T take(Expected<T> Value) {
  if (!Value)
    throw BuildFailure{Value.takeError()};
  return std::move(*Value);
}

namespace {
using CellKey = std::pair<int32_t, int32_t>;
using EdgeKey = std::tuple<int32_t, int32_t, unsigned>;
} // namespace

static CellKey key(HexCoordinate Cell) { return {Cell.Q, Cell.R}; }

static EdgeKey key(HexEdge Edge) {
  return {Edge.Cell.Q, Edge.Cell.R, static_cast<unsigned>(Edge.Side)};
}

static math::Matrix4 matrix(const MapPose &Pose) {
  return take(
      math::Transform{Pose.Position, Pose.Rotation, {1, 1, 1}}.matrix());
}

static void append(assets::MeshData &Destination,
                   const assets::MeshData &Source,
                   const math::Matrix4 &Placement = {}) {
  if (Source.Vertices.size() >
      std::numeric_limits<uint32_t>::max() - Destination.Vertices.size())
    throw BuildFailure{
        makeError("tengine: hexmap mesh exceeds index capacity")};
  const auto BaseVertexIndex =
      static_cast<uint32_t>(Destination.Vertices.size());
  for (auto Vertex : Source.Vertices) {
    const auto WorldPosition =
        math::transformPoint(Placement, {Vertex.Position[0], Vertex.Position[1],
                                         Vertex.Position[2]});
    const auto &MatrixElements = Placement.Elements;
    const math::Vector3 LocalNormal{Vertex.Normal[0], Vertex.Normal[1],
                                    Vertex.Normal[2]};
    const auto Normal = take(math::normalized(math::Vector3{
        MatrixElements[0] * LocalNormal.X + MatrixElements[4] * LocalNormal.Y +
            MatrixElements[8] * LocalNormal.Z,
        MatrixElements[1] * LocalNormal.X + MatrixElements[5] * LocalNormal.Y +
            MatrixElements[9] * LocalNormal.Z,
        MatrixElements[2] * LocalNormal.X + MatrixElements[6] * LocalNormal.Y +
            MatrixElements[10] * LocalNormal.Z}));
    Vertex.Position = {WorldPosition.X, WorldPosition.Y, WorldPosition.Z};
    Vertex.Normal = {Normal.X, Normal.Y, Normal.Z};
    Destination.Vertices.push_back(Vertex);
  }
  for (auto Index : Source.Indices)
    Destination.Indices.push_back(BaseVertexIndex + Index);
}

static void collision(physics::TriangleMesh &Destination,
                      const assets::MeshData &Source,
                      const math::Matrix4 &Placement = {}) {
  if (Source.Vertices.size() >
      std::numeric_limits<uint32_t>::max() - Destination.Positions.size())
    throw BuildFailure{
        makeError("tengine: hexmap collision exceeds index capacity")};
  const auto BaseVertexIndex =
      static_cast<uint32_t>(Destination.Positions.size());
  for (const auto &Vertex : Source.Vertices)
    Destination.Positions.push_back(
        math::transformPoint(Placement, {Vertex.Position[0], Vertex.Position[1],
                                         Vertex.Position[2]}));
  if (Source.Indices.empty()) {
    for (uint32_t I = 0; I < Source.Vertices.size(); ++I)
      Destination.Indices.push_back(BaseVertexIndex + I);
  } else {
    for (auto Index : Source.Indices)
      Destination.Indices.push_back(BaseVertexIndex + Index);
  }
}

// Append a normal-checked triangle to mesh
static void triangle(assets::MeshData &Mesh, math::Vector3 A, math::Vector3 B,
                     math::Vector3 C, math::Vector3 Facing) {
  auto Normal = math::cross(B - A, C - A);
  if (math::dot(Normal, Normal) == 0)
    return;
  if (math::dot(Normal, Facing) < 0) {
    std::swap(B, C);
    Normal = Normal * -1;
  }
  Normal = take(math::normalized(Normal));
  const bool Planar = std::abs(Normal.Y) >= .5f;
  const auto UAxis =
      Planar ? math::Vector3{}
             : take(math::normalized(math::cross({0, 1, 0}, Normal)));
  const auto Base = static_cast<uint32_t>(Mesh.Vertices.size());
  for (auto Position : {A, B, C}) {
    const std::array<float, 2> UV =
        Planar ? std::array<float, 2>{Position.X, Position.Z}
               : std::array<float, 2>{math::dot(Position, UAxis), -Position.Y};
    Mesh.Vertices.push_back({{Position.X, Position.Y, Position.Z},
                             UV,
                             {Normal.X, Normal.Y, Normal.Z}});
  }
  Mesh.Indices.insert(Mesh.Indices.end(), {Base, Base + 1, Base + 2});
}

static assets::MeshData box(math::Vector3 HalfExtents) {
  assets::MeshData Mesh;
  const std::array<math::Vector3, 6> Normals{math::Vector3{1, 0, 0},
                                             {-1, 0, 0},
                                             {0, 1, 0},
                                             {0, -1, 0},
                                             {0, 0, 1},
                                             {0, 0, -1}};
  for (auto N : Normals) {
    const auto U = N.Y == 0 ? math::Vector3{0, 1, 0} : math::Vector3{1, 0, 0};
    const auto V = math::cross(N, U);
    const auto Base = static_cast<uint32_t>(Mesh.Vertices.size());
    for (const auto UV : std::array<std::array<float, 2>, 4>{
             std::array<float, 2>{-1, -1}, {1, -1}, {1, 1}, {-1, 1}}) {
      const auto P = N + U * UV[0] + V * UV[1];
      Mesh.Vertices.push_back(
          {{P.X * HalfExtents.X, P.Y * HalfExtents.Y, P.Z * HalfExtents.Z},
           {(UV[0] + 1) * .5f, (UV[1] + 1) * .5f},
           {N.X, N.Y, N.Z}});
    }
    Mesh.Indices.insert(Mesh.Indices.end(),
                        {Base, Base + 1, Base + 2, Base, Base + 2, Base + 3});
  }
  return Mesh;
}

namespace {
struct Baker {
  const HexMapSource &Source;
  CompiledHexMap Map;
  std::map<std::string, uint32_t> Materials;
  std::map<uint32_t, assets::MeshData> Surfaces;
  physics::TriangleMesh StaticCollision;
  std::map<CellKey, const HexCell *> Cells;
  std::map<EdgeKey, const HexBoundary *> Edges;
  std::vector<HexCell> ActiveCells;
  std::vector<HexBoundary> ActiveBoundaries;

  struct Corner {
    math::Vector3 Position;
    bool Curved = false;
  };

  std::map<CellKey, std::array<Corner, 6>> Corners;

  static std::pair<int64_t, int64_t> cornerKey(HexCoordinate Cell, unsigned I) {
    constexpr int X[6] = {1, 0, -1, -1, 0, 1};
    constexpr int Z[6] = {1, 2, 1, -1, -2, -1};
    return {2LL * Cell.Q + Cell.R + X[I], 3LL * Cell.R + Z[I]};
  }

  const HexCell *adjacent(HexCoordinate Cell, HexSide Side) const {
    const auto Other = take(neighbour(Cell, Side));
    const auto Found = Cells.find(key(Other));
    return Found == Cells.end() ? nullptr : Found->second;
  }

  static bool ramp(const HexCell &A, const HexCell &B) {
    return A.Type == HexTileType::Ground && B.Type == HexTileType::Ground &&
           std::abs(double(A.Height) - B.Height) <= 1.0;
  }

  bool curved(HexCoordinate Cell, HexSide Side) const {
    const auto Edge = take(canonicalEdge({Cell, Side}));
    return Edges.at(key(Edge))->Smoothness == HexSmoothness::Curved;
  }

  void terrainCorners(const std::vector<HexCell> &LayerCells,
                      const std::vector<HexBoundary> &LayerBoundaries) {
    Cells.clear();
    Edges.clear();
    Corners.clear();
    std::map<std::pair<int64_t, int64_t>, std::vector<const HexCell *>> Groups;
    for (const auto &Cell : LayerCells) {
      Cells.emplace(key(Cell.Coordinate), &Cell);
      for (unsigned I = 0; I < 6; ++I)
        Groups[cornerKey(Cell.Coordinate, I)].push_back(&Cell);
    }
    for (const auto &Edge : LayerBoundaries)
      Edges.emplace(key(Edge.Edge), &Edge);
    for (const auto &Cell : LayerCells) {
      for (unsigned I = 0; I < 6; ++I) {
        const auto Vertex = cornerKey(Cell.Coordinate, I);
        const auto &Incident = Groups.at(Vertex);
        std::vector<const HexCell *> Connected{&Cell};
        bool Curved = false;
        for (size_t J = 0; J < Connected.size(); ++J)
          for (unsigned SideIndex = 0; SideIndex < 6; ++SideIndex) {
            const auto Side = static_cast<HexSide>(SideIndex);
            const auto *Other = adjacent(Connected[J]->Coordinate, Side);
            if (!Other || !ramp(*Connected[J], *Other) ||
                std::find(Incident.begin(), Incident.end(), Other) ==
                    Incident.end())
              continue;
            Curved = Curved || curved(Connected[J]->Coordinate, Side);
            if (std::find(Connected.begin(), Connected.end(), Other) ==
                Connected.end())
              Connected.push_back(Other);
          }
        std::sort(Connected.begin(), Connected.end(),
                  [](const auto *A, const auto *B) {
                    return key(A->Coordinate) < key(B->Coordinate);
                  });
        double Height = 0;
        for (const auto *Other : Connected)
          Height += Other->Height;
        Height /= static_cast<double>(Connected.size());
        Corners[key(Cell.Coordinate)][I] = {
            {static_cast<float>(std::sqrt(3.0) * Source.Layout.Radius *
                                static_cast<double>(Vertex.first) / 2),
             static_cast<float>(Height),
             static_cast<float>(double(Source.Layout.Radius) *
                                static_cast<double>(Vertex.second) / 2)},
            Curved};
      }
    }
  }

  std::array<Corner, 3> edgeProfile(const HexCell &Cell, HexSide Side) const {
    const unsigned Index = static_cast<unsigned>(Side);
    const auto &Points = Corners.at(key(Cell.Coordinate));
    const auto A = Points[(11 - Index) % 6];
    const auto B = Points[(12 - Index) % 6];
    auto Middle = (A.Position + B.Position) * .5f;
    const auto *Other = adjacent(Cell.Coordinate, Side);
    Middle.Y =
        Other && ramp(Cell, *Other)
            ? static_cast<float>((double(Cell.Height) + Other->Height) * .5)
            : Cell.Height;
    return {A,
            Corner{Middle, Other && ramp(Cell, *Other) &&
                               curved(Cell.Coordinate, Side)},
            B};
  }

  static float blend(float T, bool Curved) {
    return Curved ? T * T * (1.5f - .5f * T) : T;
  }

  assets::MeshData terrain(const HexCell &Cell) const {
    assets::MeshData Mesh;
    auto Center = take(tileToWorld(Source.Layout, {Cell.Coordinate, {}})) -
                  Source.Layout.Origin + math::Vector3{0, Cell.Height, 0};
    for (unsigned I = 0; I < 6; ++I) {
      const auto Edge = edgeProfile(Cell, static_cast<HexSide>(I));
      for (unsigned Half = 0; Half < 2; ++Half) {
        auto Point = [&](unsigned Sample, unsigned End) {
          const float T = static_cast<float>(Sample) / 8;
          const auto &Control = Edge[Half + End];
          if (Sample == 8)
            return Control.Position;
          auto Position = Center + (Control.Position - Center) * T;
          Position.Y = Center.Y + (Control.Position.Y - Center.Y) *
                                      blend(T, Control.Curved);
          return Position;
        };
        for (unsigned Sample = 0; Sample < 8; ++Sample) {
          const auto A = Point(Sample, 0);
          const auto B = Point(Sample, 1);
          const auto C = Point(Sample + 1, 0);
          const auto D = Point(Sample + 1, 1);
          triangle(Mesh, A, B, D, {0, 1, 0});
          triangle(Mesh, A, D, C, {0, 1, 0});
        }
      }
    }
    return Mesh;
  }

  std::optional<float> surfaceHeight(const HexPosition &Position) const {
    const auto Found = Cells.find(key(Position.Cell));
    if (Found == Cells.end())
      throw BuildFailure{
          makeError("tengine: placement references missing tile")};
    const auto Mesh = terrain(*Found->second);
    const auto Center = take(tileToWorld(Source.Layout, {Position.Cell, {}})) -
                        Source.Layout.Origin;
    const double X = double(Center.X) + Position.LocalOffset.X;
    const double Z = double(Center.Z) + Position.LocalOffset.Z;
    for (size_t Index = 0; Index < Mesh.Indices.size(); Index += 3) {
      const auto &A = Mesh.Vertices[Mesh.Indices[Index]].Position;
      const auto &B = Mesh.Vertices[Mesh.Indices[Index + 1]].Position;
      const auto &C = Mesh.Vertices[Mesh.Indices[Index + 2]].Position;
      const double Denominator = (double(B[2]) - C[2]) * (double(A[0]) - C[0]) +
                                 (double(C[0]) - B[0]) * (double(A[2]) - C[2]);
      if (Denominator == 0)
        continue;
      const double WeightA = ((double(B[2]) - C[2]) * (X - C[0]) +
                              (double(C[0]) - B[0]) * (Z - C[2])) /
                             Denominator;
      const double WeightB = ((double(C[2]) - A[2]) * (X - C[0]) +
                              (double(A[0]) - C[0]) * (Z - C[2])) /
                             Denominator;
      const double WeightC = 1 - WeightA - WeightB;
      if (WeightA >= -1e-6 && WeightB >= -1e-6 && WeightC >= -1e-6)
        return static_cast<float>(WeightA * A[1] + WeightB * B[1] +
                                  WeightC * C[1]);
    }
    return std::nullopt;
  }

  math::Vector3 placementPosition(const HexPosition &Position) const {
    auto WorldPosition = take(tileToWorld(Source.Layout, Position));
    const auto Found = Cells.find(key(Position.Cell));
    if (Found == Cells.end())
      throw BuildFailure{
          makeError("tengine: placement references missing tile")};
    WorldPosition.Y += Found->second->Height;
    const auto Height = surfaceHeight(Position);
    if (Height)
      WorldPosition.Y =
          Source.Layout.Origin.Y + *Height + Position.LocalOffset.Y;
    if (!math::isFinite(WorldPosition))
      throw BuildFailure{makeError("tengine: placement position overflows")};
    return WorldPosition;
  }

  assets::MeshData terrainUnderslab(const HexCell &Cell,
                                    float Thickness) const {
    assets::MeshData Mesh;
    const auto &Points = Corners.at(key(Cell.Coordinate));
    const math::Vector3 Center =
        take(tileToWorld(Source.Layout, {Cell.Coordinate, {}})) -
        Source.Layout.Origin + math::Vector3{0, Cell.Height - Thickness, 0};
    for (unsigned I = 0; I < 6; ++I) {
      const unsigned Next = (I + 1) % 6;
      const math::Vector3 A =
          Points[I].Position - math::Vector3{0, Thickness, 0};
      const math::Vector3 B =
          Points[Next].Position - math::Vector3{0, Thickness, 0};
      triangle(Mesh, Center, B, A, {0, -1, 0});
      const auto Side = static_cast<HexSide>((11 - I) % 6);
      const auto *Other = adjacent(Cell.Coordinate, Side);
      if (!Other || Other->Type == HexTileType::Open) {
        const auto TopA = Points[I].Position;
        const auto TopB = Points[Next].Position;
        const auto Facing =
            take(math::normalized(math::cross(TopB - TopA, B - TopA)));
        triangle(Mesh, TopA, TopB, B, Facing);
        triangle(Mesh, TopA, B, A, Facing);
      }
    }
    return Mesh;
  }

  assets::MeshData boundaryMesh(const HexBoundary &Boundary, bool Wall,
                                float DefaultWallHeight,
                                std::optional<float> CeilingCapY) const {
    assets::MeshData Mesh;
    const auto OtherCoordinate =
        take(neighbour(Boundary.Edge.Cell, Boundary.Edge.Side));
    const auto First = Cells.find(key(Boundary.Edge.Cell));
    const auto Second = Cells.find(key(OtherCoordinate));
    const auto *Cell = First != Cells.end() ? First->second : Second->second;
    const auto Side = First != Cells.end() ? Boundary.Edge.Side
                                           : opposite(Boundary.Edge.Side);
    const auto Profile = edgeProfile(*Cell, Side);
    const auto *Other = adjacent(Cell->Coordinate, Side);
    if (!Wall && (!Other || Cell->Type != HexTileType::Ground ||
                  Other->Type != HexTileType::Ground || ramp(*Cell, *Other)))
      return Mesh;
    auto Opposite = Other ? edgeProfile(*Other, opposite(Side)) : Profile;
    if (Other)
      std::reverse(Opposite.begin(), Opposite.end());
    const auto A = take(tileToWorld(Source.Layout, {Cell->Coordinate, {}}));
    const auto B = take(tileToWorld(
        Source.Layout, {take(neighbour(Cell->Coordinate, Side)), {}}));
    const auto Normal = take(math::normalized(B - A));
    const auto Tangent =
        take(math::normalized(Profile[2].Position - Profile[0].Position));
    const float HalfThickness =
        Boundary.Thickness.value_or(Source.Defaults.WallThickness) * .5f;
    const float WallHeight = Boundary.Height.value_or(DefaultWallHeight);
    for (unsigned I = 0; I < 2; ++I) {
      auto BottomA = Profile[I].Position;
      auto BottomB = Profile[I + 1].Position;
      auto TopA = Opposite[I].Position;
      auto TopB = Opposite[I + 1].Position;
      if (!Wall) {
        const auto Facing =
            Normal * (Cell->Height > Other->Height ? 1.0f : -1.0f);
        triangle(Mesh, BottomA, BottomB, TopB, Facing);
        triangle(Mesh, BottomA, TopB, TopA, Facing);
        continue;
      }
      BottomA.Y = std::min(BottomA.Y, TopA.Y);
      BottomB.Y = std::min(BottomB.Y, TopB.Y);
      TopA.Y = std::max(Profile[I].Position.Y, TopA.Y) + WallHeight;
      TopB.Y = std::max(Profile[I + 1].Position.Y, TopB.Y) + WallHeight;
      if (CeilingCapY && !Boundary.Height) {
        TopA.Y = std::min(TopA.Y, *CeilingCapY);
        TopB.Y = std::min(TopB.Y, *CeilingCapY);
        if (TopA.Y <= BottomA.Y && TopB.Y <= BottomB.Y)
          continue;
      }
      const std::array<math::Vector3, 8> Points{
          BottomA + Normal * HalfThickness, BottomA - Normal * HalfThickness,
          BottomB - Normal * HalfThickness, BottomB + Normal * HalfThickness,
          TopA + Normal * HalfThickness,    TopA - Normal * HalfThickness,
          TopB - Normal * HalfThickness,    TopB + Normal * HalfThickness};
      auto Face = [&](unsigned P, unsigned Q, unsigned R, unsigned S,
                      math::Vector3 Facing) {
        triangle(Mesh, Points[P], Points[Q], Points[R], Facing);
        triangle(Mesh, Points[P], Points[R], Points[S], Facing);
      };
      Face(0, 1, 2, 3, {0, -1, 0});
      Face(4, 5, 6, 7, {0, 1, 0});
      Face(0, 3, 7, 4, Normal);
      Face(1, 2, 6, 5, Normal * -1);
      Face(0, 1, 5, 4, Tangent * -1);
      Face(3, 2, 6, 7, Tangent);
    }
    return Mesh;
  }

  explicit Baker(const HexMapSource &Source) : Source(Source) {}

  void materials() {
    std::map<std::string, HexMaterial> Definitions;
    for (const auto *ID : {"floor", "wall", "water"}) {
      HexMaterial Material;
      Material.ID = ID;
      Material.Tint = std::string_view(ID) == "water"
                          ? std::array<float, 4>{.08f, .25f, .4f, 1}
                          : std::array<float, 4>{.5f, .5f, .5f, 1};
      Definitions.emplace(ID, std::move(Material));
    }
    for (const auto &Material : Source.Materials)
      Definitions.insert_or_assign(Material.ID, Material);
    for (auto &[ID, Material] : Definitions) {
      if (Map.Materials.size() >= std::numeric_limits<uint32_t>::max())
        throw BuildFailure{makeError("tengine: too many hexmap materials")};
      Materials.emplace(ID, static_cast<uint32_t>(Map.Materials.size()));
      Map.Materials.push_back(std::move(Material));
    }
  }

  static std::vector<HexBoundary>
  buildBoundaries(const std::vector<HexCell> &LayerCells,
                  const std::vector<HexBoundary> &Overrides) {
    std::set<CellKey> Occupied;
    for (const auto &Cell : LayerCells)
      Occupied.insert(key(Cell.Coordinate));
    std::map<EdgeKey, HexBoundary> Boundaries;
    for (const auto &Cell : LayerCells)
      for (unsigned I = 0; I < 6; ++I) {
        const auto Side = static_cast<HexSide>(I);
        const auto Edge = take(canonicalEdge({Cell.Coordinate, Side}));
        HexBoundary Boundary;
        Boundary.Edge = Edge;
        Boundary.Kind =
            Occupied.contains(key(take(neighbour(Cell.Coordinate, Side))))
                ? HexBoundaryKind::Open
                : HexBoundaryKind::Solid;
        Boundaries.emplace(key(Edge), std::move(Boundary));
      }
    for (auto Boundary : Overrides) {
      Boundary.Edge = take(canonicalEdge(Boundary.Edge));
      Boundaries.at(key(Boundary.Edge)) = std::move(Boundary);
    }
    std::vector<HexBoundary> Result;
    Result.reserve(Boundaries.size());
    for (auto &[Key, Boundary] : Boundaries)
      Result.push_back(std::move(Boundary));
    return Result;
  }

  void boundaries() {
    Map.Map.Boundaries = buildBoundaries(Map.Map.Cells, Source.EdgeOverrides);
  }

  std::optional<float> nearestOverheadCeiling(size_t FirstUpperLayer,
                                              const HexEdge &Edge) const {
    constexpr float FloorThickness = 0.2f;
    const auto Other = take(neighbour(Edge.Cell, Edge.Side));
    for (size_t U = FirstUpperLayer; U < Source.Layers.size(); ++U) {
      const auto &Layer = Source.Layers[U];
      std::optional<float> Nearest;
      for (const auto &Cell : Layer.Cells) {
        if (Cell.Type == HexTileType::Open)
          continue;
        const auto CellKeyValue = key(Cell.Coordinate);
        if (CellKeyValue != key(Edge.Cell) && CellKeyValue != key(Other))
          continue;
        const float Ceiling = Layer.Elevation + Cell.Height - FloorThickness;
        Nearest = Nearest ? std::min(*Nearest, Ceiling) : Ceiling;
      }
      if (Nearest)
        return Nearest;
    }
    return std::nullopt;
  }

  void compileLayerGeometry(const std::vector<HexCell> &LayerCells,
                            const std::vector<HexBoundary> &LayerBoundaries,
                            float DefaultWallHeight, bool Underslab,
                            size_t FirstUpperLayer) {
    constexpr float FloorThickness = 0.2f;
    terrainCorners(LayerCells, LayerBoundaries);
    for (const auto &Cell : LayerCells) {
      if (Cell.Type == HexTileType::Open)
        continue;
      const auto Mesh = terrain(Cell);
      const auto Material = Materials.at(Cell.FloorMaterial.value_or(
          Cell.Type == HexTileType::Water ? "water"
                                          : Source.Defaults.FloorMaterial));
      append(Surfaces[Material], Mesh);
      if (Cell.Type == HexTileType::Ground)
        collision(StaticCollision, Mesh);
      if (Underslab) {
        const auto Slab = terrainUnderslab(Cell, FloorThickness);
        append(Surfaces[Material], Slab);
        if (Cell.Type == HexTileType::Ground)
          collision(StaticCollision, Slab);
      }
    }
    for (const auto &Boundary : LayerBoundaries) {
      const auto Cliff =
          boundaryMesh(Boundary, false, DefaultWallHeight, std::nullopt);
      if (!Cliff.Indices.empty()) {
        append(Surfaces[Materials.at(Source.Defaults.WallMaterial)], Cliff);
        collision(StaticCollision, Cliff);
      }
      if (Boundary.Kind == HexBoundaryKind::Open)
        continue;
      const auto Cap = nearestOverheadCeiling(FirstUpperLayer, Boundary.Edge);
      const auto Mesh = boundaryMesh(Boundary, true, DefaultWallHeight, Cap);
      if (Mesh.Indices.empty())
        continue;
      const auto Material = Materials.at(
          Boundary.Material.value_or(Source.Defaults.WallMaterial));
      if (Boundary.Kind == HexBoundaryKind::Barrier) {
        CompiledHexBarrier Barrier;
        Barrier.ID = Boundary.BarrierID;
        Barrier.Edge = Boundary.Edge;
        Barrier.WorldPose.Position = Source.Layout.Origin;
        Barrier.InitiallyOpen = Boundary.InitiallyOpen;
        Barrier.LocalGeometry.Surfaces.push_back({Mesh, Material});
        physics::TriangleMesh Shape;
        collision(Shape, Mesh);
        Barrier.LocalGeometry.Colliders.push_back({{}, std::move(Shape)});
        Map.Barriers.push_back(std::move(Barrier));
      } else {
        append(Surfaces[Material], Mesh);
        collision(StaticCollision, Mesh);
      }
    }
  }

  void geometry() {
    compileLayerGeometry(Map.Map.Cells, Map.Map.Boundaries,
                         Source.Defaults.WallHeight, false, 0);
    for (size_t I = 0; I < Source.Layers.size(); ++I) {
      const auto &Layer = Source.Layers[I];
      std::vector<HexCell> ShiftedCells = Layer.Cells;
      for (auto &Cell : ShiftedCells)
        Cell.Height += Layer.Elevation;
      const auto LayerBoundaries =
          buildBoundaries(ShiftedCells, Layer.EdgeOverrides);
      compileLayerGeometry(
          ShiftedCells, LayerBoundaries,
          Layer.WallHeight.value_or(Source.Defaults.WallHeight), true, I + 1);
    }
    for (auto &[Index, Mesh] : Surfaces)
      Map.OriginLocalGeometry.Surfaces.push_back({std::move(Mesh), Index});
    if (!StaticCollision.Indices.empty())
      Map.OriginLocalGeometry.Colliders.push_back(
          {{}, std::move(StaticCollision)});
  }

  void resources() {
    using TextureKey =
        std::tuple<std::string, unsigned, unsigned, unsigned, unsigned>;
    std::set<TextureKey> Textures;
    for (const auto &Material : Map.Materials) {
      if (!Material.Texture)
        continue;
      const auto &S = Material.Sampling;
      if (Textures
              .emplace(Material.Texture->string(),
                       static_cast<unsigned>(S.Minification),
                       static_cast<unsigned>(S.Magnification),
                       static_cast<unsigned>(S.U), static_cast<unsigned>(S.V))
              .second)
        Map.Resources.Resources.push_back(
            assets::TextureRequest{*Material.Texture, S});
    }
    std::set<std::string> Models;
    for (const auto &Model : Source.Models)
      Models.insert(Model.Model.string());
    for (const auto &Layer : Source.Layers)
      for (const auto &Model : Layer.Models)
        Models.insert(Model.Model.string());
    for (const auto &Path : Models)
      Map.Resources.Resources.push_back(
          assets::ModelRequest{take(assets::vfs::Path::parse(Path))});
  }

  void placementsForLayer(assets::AssetManager &Assets,
                          assets::AssetScope &Scope,
                          const std::vector<HexModelPlacement> &LayerModels,
                          const std::vector<HexMarker> &LayerMarkers,
                          const std::vector<HexCameraMarker> &LayerCameras) {
    for (const auto &SourceModel : LayerModels) {
      auto Placement = take(worldTransform(Source.Layout, SourceModel.Pose));
      Placement.Position = placementPosition(SourceModel.Pose.Position);
      CompiledHexModel Model;
      Model.ID = SourceModel.ID;
      Model.Model = SourceModel.Model;
      Model.WorldPose = {Placement.Position, Placement.Rotation};
      Model.VisualScale = Placement.Scale;
      const auto Scale = Placement.Scale;
      const auto Scaling = take(math::Transform{{}, {}, Scale}.matrix());
      if (SourceModel.Collision.Mode == MapModelCollision::Box) {
        const auto &Box = SourceModel.Collision;
        if (Scale.X > 0 && Scale.X == Scale.Y && Scale.X == Scale.Z) {
          auto Pose = Box.BoxLocalPose;
          Pose.Position = Pose.Position * Scale.X;
          Pose.Rotation = take(math::normalized(Pose.Rotation));
          Model.RootLocalCollision =
              HexCollider{Pose, physics::Box{Box.BoxHalfExtents * Scale.X}};
        } else {
          physics::TriangleMesh Shape;
          collision(Shape, box(Box.BoxHalfExtents),
                    Scaling * matrix(Box.BoxLocalPose));
          Model.RootLocalCollision = HexCollider{{}, std::move(Shape)};
        }
      } else if (SourceModel.Collision.Mode == MapModelCollision::ModelMesh) {
        const auto Handle = take(Scope.model(Model.Model));
        const auto Data = take(Assets.model(Handle));
        physics::TriangleMesh Shape;
        for (const auto &Part : Data->Parts) {
          const auto &M = Part.Placement.Elements;
          if (!math::inverse(Part.Placement) || M[3] != 0 || M[7] != 0 ||
              M[11] != 0 || M[15] != 1)
            throw BuildFailure{makeError(
                "tengine: model collision requires invertible affine part transforms")};
          const auto Mesh = take(Assets.mesh(Part.Mesh));
          collision(Shape, *Mesh, Scaling * Part.Placement);
        }
        Model.RootLocalCollision = HexCollider{{}, std::move(Shape)};
      }
      Map.Models.push_back(std::move(Model));
    }
    for (const auto &Marker : LayerMarkers)
      Map.Markers.push_back({Marker.ID,
                             {placementPosition(Marker.Position),
                              take(math::normalized(Marker.Rotation))}});
    for (const auto &Camera : LayerCameras)
      Map.Cameras.push_back({Camera.ID,
                             {placementPosition(Camera.Position),
                              take(math::normalized(Camera.Rotation))},
                             Camera.Projection});
  }

  void placements(assets::AssetManager &Assets, assets::AssetScope &Scope) {
    terrainCorners(Map.Map.Cells, Map.Map.Boundaries);
    placementsForLayer(Assets, Scope, Source.Models, Source.Markers,
                       Source.Cameras);
    for (const auto &Layer : Source.Layers) {
      std::vector<HexCell> ShiftedCells = Layer.Cells;
      for (auto &Cell : ShiftedCells)
        Cell.Height += Layer.Elevation;
      const auto LayerBoundaries =
          buildBoundaries(ShiftedCells, Layer.EdgeOverrides);
      terrainCorners(ShiftedCells, LayerBoundaries);
      placementsForLayer(Assets, Scope, Layer.Models, Layer.Markers,
                         Layer.Cameras);
    }
    auto ByID = [](const auto &A, const auto &B) { return A.ID < B.ID; };
    std::sort(Map.Models.begin(), Map.Models.end(), ByID);
    std::sort(Map.Markers.begin(), Map.Markers.end(), ByID);
    std::sort(Map.Cameras.begin(), Map.Cameras.end(), ByID);
    std::sort(Map.Barriers.begin(), Map.Barriers.end(), ByID);
  }
};
} // namespace

HexMapCompilation compileHexMap(const scene::HexMapSource &Source,
                                const assets::vfs::FileSystem &Content,
                                const HexMapCompileOptions &Options) {
  HexMapCompilation Result;
  try {
    require(scene::validate(Source));
    if (Options.SceneID.empty() || Options.SceneResource.empty())
      throw BuildFailure{makeError(
          "tengine: hexmap compilation requires scene ID and resource path")};
    Baker Build(Source);
    Build.Map.Map = {
        Source.ID, Source.Layout, Source.Defaults, Source.Cells, {}};
    Build.Map.DefaultCameraID = Source.DefaultCameraID;
    std::sort(Build.Map.Map.Cells.begin(), Build.Map.Map.Cells.end(),
              [](const auto &A, const auto &B) {
                return key(A.Coordinate) < key(B.Coordinate);
              });
    Build.materials();
    Build.boundaries();
    Build.geometry();
    Build.resources();
    auto Assets = take(assets::detail::AssetAccess::createReadOnly(Content));
    auto Scope = take(Assets->createScope());
    require(Scope.enqueue(Build.Map.Resources));
    while (!Scope.ready())
      take(Scope.preloadNext());
    std::set<std::string> Seen;
    auto PreloadModels = [&](const std::vector<HexModelPlacement> &List) {
      for (const auto &Model : List) {
        if (!Seen.insert(Model.Model.string()).second)
          continue;
        const auto ModelHandle = take(Scope.model(Model.Model));
        const auto ModelData = take(Assets->model(ModelHandle));
        for (const auto &Warning : ModelData->Warnings)
          Result.Diagnostics.push_back({HexMapDiagnosticSeverity::Warning,
                                        {},
                                        0,
                                        0,
                                        Model.Model.string() + ": " + Warning});
      }
    };
    PreloadModels(Source.Models);
    for (const auto &Layer : Source.Layers)
      PreloadModels(Layer.Models);
    Build.placements(*Assets, Scope);
    auto Bytes = take(scene::encodeHexMap(Build.Map));
    Result.Output =
        CompiledHexMapArtifact{Options.SceneID, Options.SceneResource,
                               std::move(Build.Map), std::move(Bytes)};
  } catch (const BuildFailure &Failure) {
    Result.Diagnostics.push_back({HexMapDiagnosticSeverity::Error,
                                  {},
                                  0,
                                  0,
                                  Failure.Failure.toString()});
  } catch (const std::exception &Failure) {
    Result.Diagnostics.push_back(
        {HexMapDiagnosticSeverity::Error, {}, 0, 0, Failure.what()});
  }
  return Result;
}

HexMapCompilation compileHexMap(const HexMapSourceFile &Source,
                                const assets::vfs::FileSystem &Content,
                                const HexMapCompileOptions &Options) {
  auto Parsed = parseHexMap(Source);
  if (!Parsed.Output)
    return {std::nullopt, std::move(Parsed.Diagnostics)};
  auto Result = compileHexMap(*Parsed.Output, Content, Options);
  for (auto &Diagnostic : Result.Diagnostics)
    if (Diagnostic.Source.empty())
      Diagnostic.Source = Source.Path;
  Result.Diagnostics.insert(Result.Diagnostics.begin(),
                            std::make_move_iterator(Parsed.Diagnostics.begin()),
                            std::make_move_iterator(Parsed.Diagnostics.end()));
  return Result;
}

Error writeHexMap(const CompiledHexMapArtifact &Map,
                  const std::filesystem::path &Output) {
  if (Map.SceneID.empty() || Map.SceneResource.empty() || Output.empty())
    return makeError(
        "tengine: hexmap output requires scene ID, resource and file path");
  auto Bytes = scene::encodeHexMap(Map.Map);
  if (!Bytes)
    return Bytes.takeError();
  return platform::storage::replaceFileAtomically(Output, *Bytes);
}
} // namespace tengine::cli

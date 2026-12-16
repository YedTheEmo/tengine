#include "tengine/CLI/Compiler/HexMapCompiler.h"

#include <toml.hpp>

#include <algorithm>
#include <cmath>
#include <fstream>
#include <initializer_list>
#include <limits>
#include <string_view>

namespace tengine::cli {
namespace {
struct ParseFailure {
  HexMapDiagnostic Diagnostic;
};

struct Parser {
  const HexMapSourceFile &Source;

  [[noreturn]] void fail(const toml::node *Node, std::string Message) const {
    HexMapDiagnostic Diagnostic;
    Diagnostic.Source = Source.Path;
    Diagnostic.Message = std::move(Message);
    if (Node) {
      Diagnostic.Line = Node->source().begin.line;
      Diagnostic.Column = Node->source().begin.column;
    }
    throw ParseFailure{std::move(Diagnostic)};
  }

  void keys(const toml::table &Table,
            std::initializer_list<std::string_view> Allowed) const {
    for (const auto &[Key, Value] : Table)
      if (std::find(Allowed.begin(), Allowed.end(), Key.str()) == Allowed.end())
        fail(&Value, "Unknown hex-map key: " + std::string(Key.str()));
  }

  const toml::table *table(const toml::table &Parent,
                           std::string_view Key) const {
    const auto *Node = Parent.get(Key);
    if (!Node)
      return nullptr;
    const auto *Result = Node->as_table();
    if (!Result)
      fail(Node, std::string(Key) + " must be a table");
    return Result;
  }

  std::string text(const toml::table &Table, std::string_view Key,
                   std::string Default = {}, bool Required = false) const {
    const auto *Node = Table.get(Key);
    if (!Node) {
      if (Required)
        fail(&Table, "Missing string: " + std::string(Key));
      return Default;
    }
    auto Value = Node->value<std::string>();
    if (!Node->is_string() || !Value)
      fail(Node, std::string(Key) + " must be a string");
    return *Value;
  }

  bool boolean(const toml::table &Table, std::string_view Key,
               bool Default) const {
    const auto *Node = Table.get(Key);
    if (!Node)
      return Default;
    auto Value = Node->value<bool>();
    if (!Node->is_boolean() || !Value)
      fail(Node, std::string(Key) + " must be a boolean");
    return *Value;
  }

  float scalar(const toml::node &Node) const {
    auto Value = Node.value<double>();
    if (!Node.is_number() || !Value || !std::isfinite(*Value) ||
        std::abs(*Value) > std::numeric_limits<float>::max())
      fail(&Node, "Expected a finite float-representable number");
    return static_cast<float>(*Value);
  }

  float number(const toml::table &Table, std::string_view Key,
               float Default) const {
    const auto *Node = Table.get(Key);
    return Node ? scalar(*Node) : Default;
  }

  template <size_t N>
  std::array<float, N> array(const toml::table &Table, std::string_view Key,
                             std::array<float, N> Default,
                             bool Required = false) const {
    const auto *Node = Table.get(Key);
    if (!Node) {
      if (Required)
        fail(&Table, "Missing array: " + std::string(Key));
      return Default;
    }
    const auto *Values = Node->as_array();
    if (!Values || Values->size() != N)
      fail(Node, std::string(Key) + " has the wrong array length");
    for (size_t I = 0; I < N; ++I)
      Default[I] = scalar(*Values->get(I));
    return Default;
  }

  math::Vector3 vector(const toml::table &Table, std::string_view Key,
                       math::Vector3 Default = {}) const {
    const auto Value = array<3>(Table, Key, {Default.X, Default.Y, Default.Z});
    return {Value[0], Value[1], Value[2]};
  }

  int32_t integer(const toml::node *Node, const toml::table &Context) const {
    if (!Node)
      fail(&Context, "Missing integer coordinate");
    auto Value = Node->value<int64_t>();
    if (!Node->is_integer() || !Value ||
        *Value < std::numeric_limits<int32_t>::min() ||
        *Value > std::numeric_limits<int32_t>::max())
      fail(Node, "Coordinate must be a signed 32-bit integer");
    return static_cast<int32_t>(*Value);
  }

  scene::HexCoordinate cell(const toml::table &Table) const {
    const auto *Node = Table.get("cell");
    const auto *Values = Node ? Node->as_array() : nullptr;
    if (!Values || Values->size() != 2)
      fail(Node ? Node : &Table, "cell must contain two axial integers");
    return {integer(Values->get(0), Table), integer(Values->get(1), Table)};
  }

  math::Quaternion rotation(const toml::table &Table) const {
    const auto Angles = array<3>(Table, "rotation_degrees", {0, 0, 0});
    auto Value =
        math::Quaternion::fromEulerDegrees(Angles[0], Angles[1], Angles[2]);
    if (!Value)
      fail(&Table, Value.takeError().toString());
    return *Value;
  }

  assets::vfs::Path path(const toml::table &Table, std::string_view Key) const {
    auto Value = assets::vfs::Path::parse(text(Table, Key, {}, true));
    if (!Value || Value->empty())
      fail(Table.get(Key), "Expected a nonempty logical resource path");
    return *Value;
  }

  scene::HexPosition position(const toml::table &Table) const {
    return {cell(Table), vector(Table, "offset")};
  }

  template <typename F>
  void records(const toml::table &Root, std::string_view Key, F Read) const {
    const auto *Node = Root.get(Key);
    if (!Node)
      return;
    const auto *Values = Node->as_array();
    if (!Values)
      fail(Node, std::string(Key) + " must be an array of tables");
    for (const auto &Value : *Values) {
      const auto *Table = Value.as_table();
      if (!Table)
        fail(&Value, std::string(Key) + " entries must be tables");
      Read(*Table);
    }
  }

  assets::TextureOptions sampling(const toml::table &Material) const {
    assets::TextureOptions Value;
    const auto *Table = table(Material, "sampling");
    if (!Table)
      return Value;
    keys(*Table, {"minification", "magnification", "u", "v"});
    auto Filter = [&](std::string_view Key) {
      const auto Name = text(*Table, Key, "linear");
      if (Name == "linear")
        return assets::TextureFilter::Linear;
      if (Name == "nearest")
        return assets::TextureFilter::Nearest;
      fail(Table->get(Key), "Unknown texture filter");
    };
    auto Wrap = [&](std::string_view Key) {
      const auto Name = text(*Table, Key, "repeat");
      if (Name == "repeat")
        return assets::TextureWrap::Repeat;
      if (Name == "clamp_to_edge")
        return assets::TextureWrap::ClampToEdge;
      if (Name == "mirrored_repeat")
        return assets::TextureWrap::MirroredRepeat;
      fail(Table->get(Key), "Unknown texture wrapping mode");
    };
    Value.Minification = Filter("minification");
    Value.Magnification = Filter("magnification");
    Value.U = Wrap("u");
    Value.V = Wrap("v");
    return Value;
  }

  camera::Projection projection(const toml::table &Camera) const {
    const auto *Table = table(Camera, "projection");
    if (!Table)
      return camera::Perspective{};
    const auto Kind = text(*Table, "kind", "perspective");
    if (Kind == "perspective") {
      keys(*Table, {"kind", "fov_degrees", "near_clip", "far_clip"});
      return camera::Perspective{number(*Table, "fov_degrees", 60),
                                 number(*Table, "near_clip", .1f),
                                 number(*Table, "far_clip", 1000)};
    }
    if (Kind == "orthographic") {
      keys(*Table, {"kind", "vertical_extent", "near_clip", "far_clip"});
      return camera::Orthographic{number(*Table, "vertical_extent", 10),
                                  number(*Table, "near_clip", .1f),
                                  number(*Table, "far_clip", 1000)};
    }
    if (Kind == "custom") {
      keys(*Table, {"kind", "matrix"});
      camera::CustomProjection Value;
      Value.Matrix.Elements = array<16>(*Table, "matrix", {}, true);
      return Value;
    }
    fail(Table, "Unknown camera projection kind");
  }

  scene::HexMapSource read(const toml::table &Root) const {
    keys(Root, {"id", "default_camera", "layout", "defaults", "materials",
                "cells", "edges", "models", "markers", "cameras", "layers"});
    scene::HexMapSource Result;
    Result.ID = text(Root, "id", {}, true);
    if (Root.contains("default_camera"))
      Result.DefaultCameraID = text(Root, "default_camera");
    if (const auto *Table = table(Root, "layout")) {
      keys(*Table, {"radius", "origin"});
      Result.Layout.Radius = number(*Table, "radius", 1);
      Result.Layout.Origin = vector(*Table, "origin");
    }
    if (const auto *Table = table(Root, "defaults")) {
      keys(*Table, {"floor_material", "wall_material", "wall_height",
                    "wall_thickness"});
      Result.Defaults.FloorMaterial = text(*Table, "floor_material", "floor");
      Result.Defaults.WallMaterial = text(*Table, "wall_material", "wall");
      Result.Defaults.WallHeight = number(*Table, "wall_height", 3);
      Result.Defaults.WallThickness = number(*Table, "wall_thickness", .2f);
    }
    records(Root, "materials", [&](const toml::table &Table) {
      keys(Table, {"id", "texture", "tint", "unlit", "outlined", "sampling"});
      scene::HexMaterial Value;
      Value.ID = text(Table, "id", {}, true);
      if (Table.contains("texture"))
        Value.Texture = path(Table, "texture");
      Value.Tint = array<4>(Table, "tint", {1, 1, 1, 1});
      Value.Unlit = boolean(Table, "unlit", false);
      Value.Outlined = boolean(Table, "outlined", true);
      Value.Sampling = sampling(Table);
      Result.Materials.push_back(std::move(Value));
    });
    auto ReadLayerContent =
        [&](const toml::table &Container, std::vector<scene::HexCell> &Cells,
            std::vector<scene::HexBoundary> &Edges,
            std::vector<scene::HexModelPlacement> &Models,
            std::vector<scene::HexMarker> &Markers,
            std::vector<scene::HexCameraMarker> &Cameras) {
          records(Container, "cells", [&](const toml::table &Table) {
            keys(Table, {"q", "r", "floor_material", "type", "height"});
            scene::HexCell Value;
            Value.Coordinate = {integer(Table.get("q"), Table),
                                integer(Table.get("r"), Table)};
            if (Table.contains("floor_material"))
              Value.FloorMaterial = text(Table, "floor_material");
            const auto Type = text(Table, "type", "ground");
            if (Type == "water")
              Value.Type = scene::HexTileType::Water;
            else if (Type == "open")
              Value.Type = scene::HexTileType::Open;
            else if (Type != "ground")
              fail(Table.get("type"), "Unknown tile type");
            Value.Height = number(Table, "height", 0);
            Cells.push_back(Value);
          });
          records(Container, "edges", [&](const toml::table &Table) {
            keys(Table,
                 {"cell", "side", "kind", "material", "height", "thickness",
                  "barrier_id", "initially_open", "smoothness"});
            scene::HexBoundary Value;
            Value.Edge.Cell = cell(Table);
            const auto Side = text(Table, "side", {}, true);
            const std::array<std::string_view, 6> Names{
                "east",       "north_east", "north_west",
                "west",       "south_west", "south_east"};
            const auto *const Found =
                std::find(Names.begin(), Names.end(), Side);
            if (Found == Names.end())
              fail(Table.get("side"), "Unknown hex side");
            Value.Edge.Side =
                static_cast<scene::HexSide>(Found - Names.begin());
            const auto Kind = text(Table, "kind", "solid");
            if (Kind == "solid")
              Value.Kind = scene::HexBoundaryKind::Solid;
            else if (Kind == "open")
              Value.Kind = scene::HexBoundaryKind::Open;
            else if (Kind == "barrier")
              Value.Kind = scene::HexBoundaryKind::Barrier;
            else
              fail(Table.get("kind"), "Unknown boundary kind");
            if (Table.contains("material"))
              Value.Material = text(Table, "material");
            if (Table.contains("height"))
              Value.Height = number(Table, "height", 0);
            if (Table.contains("thickness"))
              Value.Thickness = number(Table, "thickness", 0);
            Value.BarrierID = text(Table, "barrier_id");
            Value.InitiallyOpen = boolean(Table, "initially_open", false);
            const auto Smoothness = text(Table, "smoothness", "straight");
            if (Smoothness == "curved")
              Value.Smoothness = scene::HexSmoothness::Curved;
            else if (Smoothness != "straight")
              fail(Table.get("smoothness"), "Unknown edge smoothness");
            Edges.push_back(Value);
          });
          records(Container, "models", [&](const toml::table &Table) {
            keys(Table, {"id", "model", "cell", "offset", "rotation_degrees",
                         "scale", "collision"});
            scene::HexModelPlacement Value;
            Value.ID = text(Table, "id", {}, true);
            Value.Model = path(Table, "model");
            Value.Pose = {position(Table), rotation(Table),
                          vector(Table, "scale", {1, 1, 1})};
            if (const auto *Collision = table(Table, "collision")) {
              keys(*Collision,
                   {"mode", "half_extents", "offset", "rotation_degrees"});
              const auto Mode = text(*Collision, "mode", "none");
              if (Mode == "box")
                Value.Collision.Mode = scene::MapModelCollision::Box;
              else if (Mode == "model_mesh")
                Value.Collision.Mode = scene::MapModelCollision::ModelMesh;
              else if (Mode != "none")
                fail(Collision->get("mode"), "Unknown model collision mode");
              Value.Collision.BoxHalfExtents =
                  vector(*Collision, "half_extents", {.5f, .5f, .5f});
              Value.Collision.BoxLocalPose = {vector(*Collision, "offset"),
                                              rotation(*Collision)};
            }
            Models.push_back(std::move(Value));
          });
          records(Container, "markers", [&](const toml::table &Table) {
            keys(Table, {"id", "cell", "offset", "rotation_degrees"});
            Markers.push_back({text(Table, "id", {}, true), position(Table),
                               rotation(Table)});
          });
          records(Container, "cameras", [&](const toml::table &Table) {
            keys(Table,
                 {"id", "cell", "offset", "rotation_degrees", "projection"});
            Cameras.push_back({text(Table, "id", {}, true), position(Table),
                               rotation(Table), projection(Table)});
          });
        };
    ReadLayerContent(Root, Result.Cells, Result.EdgeOverrides, Result.Models,
                     Result.Markers, Result.Cameras);
    records(Root, "layers", [&](const toml::table &Table) {
      keys(Table, {"elevation", "wall_height", "cells", "edges", "models",
                   "markers", "cameras"});
      scene::HexMapLayer Layer;
      Layer.Elevation = number(Table, "elevation", 4.0f);
      if (Table.contains("wall_height"))
        Layer.WallHeight = number(Table, "wall_height", 3.0f);
      ReadLayerContent(Table, Layer.Cells, Layer.EdgeOverrides, Layer.Models,
                       Layer.Markers, Layer.Cameras);
      Result.Layers.push_back(std::move(Layer));
    });
    if (auto Failure = scene::validate(Result))
      fail(&Root, Failure.toString());
    return Result;
  }
};
} // namespace

Expected<HexMapSourceFile> readHexMapSource(const std::filesystem::path &Path) {
  std::ifstream Input(Path, std::ios::binary | std::ios::ate);
  if (!Input)
    return makeError("tengine: cannot open hex-map source");
  const auto Length = Input.tellg();
  if (Length < 0 ||
      static_cast<uint64_t>(Length) > std::numeric_limits<size_t>::max())
    return makeError("tengine: invalid hex-map source length");
  HexMapSourceFile Result{Path, std::string(static_cast<size_t>(Length), '\0')};
  Input.seekg(0);
  if (!Input.read(Result.TOML.data(), static_cast<std::streamsize>(Length)))
    return makeError("tengine: incomplete hex-map source read");
  return Result;
}

HexMapParseResult parseHexMap(const HexMapSourceFile &Source) {
  HexMapParseResult Result;
  try {
    auto Root = toml::parse(Source.TOML, Source.Path.string());

    // Keep authoring diagnostics tied to their source file and position.
    Result.Output = Parser{Source}.read(Root);
  } catch (const ParseFailure &Failure) {
    Result.Diagnostics.push_back(Failure.Diagnostic);
  } catch (const toml::parse_error &Failure) {
    Result.Diagnostics.push_back({HexMapDiagnosticSeverity::Error, Source.Path,
                                  Failure.source().begin.line,
                                  Failure.source().begin.column,
                                  std::string(Failure.description())});
  }
  return Result;
}
} // namespace tengine::cli

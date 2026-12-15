#include "tengine/Scene/HexMap.h"

#include <bit>
#include <cmath>
#include <cstring>
#include <limits>
#include <new>
#include <tuple>
#include <type_traits>
#include <utility>

namespace tengine::scene {

static constexpr std::string_view Magic{"TENGHEX\0", 8};
static constexpr size_t HeaderSize = 20;

static bool validText(std::string_view Text) {
  size_t ByteOffset = 0;
  while (ByteOffset < Text.size()) {
    const auto FirstByte = static_cast<unsigned char>(Text[ByteOffset++]);
    if (FirstByte == 0)
      return false;
    if (FirstByte < 0x80)
      continue;
    unsigned ContinuationBytes = 0;
    uint32_t CodePoint = 0;
    uint32_t MinimumCodePoint = 0;
    if (FirstByte >= 0xc2 && FirstByte <= 0xdf) {
      ContinuationBytes = 1;
      CodePoint = FirstByte & 0x1f;
      MinimumCodePoint = 0x80;
    } else if (FirstByte >= 0xe0 && FirstByte <= 0xef) {
      ContinuationBytes = 2;
      CodePoint = FirstByte & 0x0f;
      MinimumCodePoint = 0x800;
    } else if (FirstByte >= 0xf0 && FirstByte <= 0xf4) {
      ContinuationBytes = 3;
      CodePoint = FirstByte & 7;
      MinimumCodePoint = 0x10000;
    } else {
      return false;
    }
    if (ContinuationBytes > Text.size() - ByteOffset)
      return false;
    while (ContinuationBytes) {
      --ContinuationBytes;
      const auto ContinuationByte =
          static_cast<unsigned char>(Text[ByteOffset++]);
      if ((ContinuationByte & 0xc0) != 0x80)
        return false;
      CodePoint = (CodePoint << 6) | (ContinuationByte & 0x3f);
    }
    if (CodePoint < MinimumCodePoint || CodePoint > 0x10ffff ||
        (CodePoint >= 0xd800 && CodePoint <= 0xdfff))
      return false;
  }
  return true;
}

template <typename T>
  requires std::is_same_v<std::remove_cv_t<T>, math::Vector3>
static auto fields(T &Value) {
  return std::tie(Value.X, Value.Y, Value.Z);
}

template <typename T>
  requires std::is_same_v<std::remove_cv_t<T>, math::Quaternion>
static auto fields(T &Value) {
  return std::tie(Value.X, Value.Y, Value.Z, Value.W);
}

template <typename T>
  requires std::is_same_v<std::remove_cv_t<T>, math::Matrix4>
static auto fields(T &Value) {
  return std::tie(Value.Elements);
}

template <typename T>
  requires std::is_same_v<std::remove_cv_t<T>, HexCoordinate>
static auto fields(T &Value) {
  return std::tie(Value.Q, Value.R);
}

template <typename T>
  requires std::is_same_v<std::remove_cv_t<T>, HexEdge>
static auto fields(T &Value) {
  return std::tie(Value.Cell, Value.Side);
}

template <typename T>
  requires std::is_same_v<std::remove_cv_t<T>, HexLayout>
static auto fields(T &Value) {
  return std::tie(Value.Radius, Value.Origin);
}

template <typename T>
  requires std::is_same_v<std::remove_cv_t<T>, MapPose>
static auto fields(T &Value) {
  return std::tie(Value.Position, Value.Rotation);
}

template <typename T>
  requires std::is_same_v<std::remove_cv_t<T>, HexMapDefaults>
static auto fields(T &Value) {
  return std::tie(Value.FloorMaterial, Value.WallMaterial, Value.WallHeight,
                  Value.WallThickness);
}

template <typename T>
  requires std::is_same_v<std::remove_cv_t<T>, HexCell>
static auto fields(T &Value) {
  return std::tie(Value.Coordinate, Value.FloorMaterial, Value.Type,
                  Value.Height);
}

template <typename T>
  requires std::is_same_v<std::remove_cv_t<T>, HexBoundary>
static auto fields(T &Value) {
  return std::tie(Value.Edge, Value.Kind, Value.Material, Value.Height,
                  Value.Thickness, Value.BarrierID, Value.InitiallyOpen,
                  Value.Smoothness);
}

template <typename T>
  requires std::is_same_v<std::remove_cv_t<T>, HexMap>
static auto fields(T &Value) {
  return std::tie(Value.ID, Value.Layout, Value.Defaults, Value.Cells,
                  Value.Boundaries);
}

template <typename T>
  requires std::is_same_v<std::remove_cv_t<T>, assets::TextureOptions>
static auto fields(T &Value) {
  return std::tie(Value.Minification, Value.Magnification, Value.U, Value.V);
}

template <typename T>
  requires std::is_same_v<std::remove_cv_t<T>, assets::FontOptions>
static auto fields(T &Value) {
  return std::tie(Value.RasterSize, Value.Smooth);
}

template <typename T>
  requires(std::is_same_v<std::remove_cv_t<T>, assets::ImageRequest> ||
           std::is_same_v<std::remove_cv_t<T>, assets::SpriteRequest>)
static auto fields(T &Value) {
  return std::tie(Value.Path);
}

template <typename T>
  requires std::is_same_v<std::remove_cv_t<T>, assets::ModelRequest>
static auto fields(T &Value) {
  return std::tie(Value.Path);
}

template <typename T>
  requires std::is_same_v<std::remove_cv_t<T>, assets::TextureRequest>
static auto fields(T &Value) {
  return std::tie(Value.Path, Value.Options);
}

template <typename T>
  requires std::is_same_v<std::remove_cv_t<T>, assets::FontRequest>
static auto fields(T &Value) {
  return std::tie(Value.Path, Value.Options);
}

template <typename T>
  requires std::is_same_v<std::remove_cv_t<T>, assets::DefaultFontRequest>
static auto fields(T &Value) {
  return std::tie(Value.Face, Value.Options);
}

template <typename T>
  requires std::is_same_v<std::remove_cv_t<T>, assets::AudioRequest>
static auto fields(T &Value) {
  return std::tie(Value.Path);
}

template <typename T>
  requires std::is_same_v<std::remove_cv_t<T>, assets::ShaderRequest>
static auto fields(T &Value) {
  return std::tie(Value.Path, Value.Stage);
}

template <typename T>
  requires std::is_same_v<std::remove_cv_t<T>, assets::AssetManifest>
static auto fields(T &Value) {
  return std::tie(Value.Resources);
}

template <typename T>
  requires std::is_same_v<std::remove_cv_t<T>, HexMaterial>
static auto fields(T &Value) {
  return std::tie(Value.ID, Value.Texture, Value.Sampling, Value.Tint,
                  Value.Unlit, Value.Outlined);
}

template <typename T>
  requires std::is_same_v<std::remove_cv_t<T>, assets::Vertex>
static auto fields(T &Value) {
  return std::tie(Value.Position, Value.UV, Value.Normal);
}

template <typename T>
  requires std::is_same_v<std::remove_cv_t<T>, assets::MeshData>
static auto fields(T &Value) {
  return std::tie(Value.Vertices, Value.Indices);
}

template <typename T>
  requires std::is_same_v<std::remove_cv_t<T>, physics::Box>
static auto fields(T &Value) {
  return std::tie(Value.HalfExtents);
}

template <typename T>
  requires std::is_same_v<std::remove_cv_t<T>, physics::TriangleMesh>
static auto fields(T &Value) {
  return std::tie(Value.Positions, Value.Indices);
}

template <typename T>
  requires std::is_same_v<std::remove_cv_t<T>, HexCollider>
static auto fields(T &Value) {
  return std::tie(Value.LocalPose, Value.Shape);
}

template <typename T>
  requires std::is_same_v<std::remove_cv_t<T>, HexSurface>
static auto fields(T &Value) {
  return std::tie(Value.LocalGeometry, Value.MaterialIndex);
}

template <typename T>
  requires std::is_same_v<std::remove_cv_t<T>, HexGeometry>
static auto fields(T &Value) {
  return std::tie(Value.Surfaces, Value.Colliders);
}

template <typename T>
  requires std::is_same_v<std::remove_cv_t<T>, CompiledHexBarrier>
static auto fields(T &Value) {
  return std::tie(Value.ID, Value.Edge, Value.WorldPose, Value.LocalGeometry,
                  Value.InitiallyOpen);
}

template <typename T>
  requires std::is_same_v<std::remove_cv_t<T>, CompiledHexModel>
static auto fields(T &Value) {
  return std::tie(Value.ID, Value.Model, Value.WorldPose, Value.VisualScale,
                  Value.RootLocalCollision);
}

template <typename T>
  requires std::is_same_v<std::remove_cv_t<T>, CompiledHexMarker>
static auto fields(T &Value) {
  return std::tie(Value.ID, Value.WorldPose);
}

template <typename T>
  requires std::is_same_v<std::remove_cv_t<T>, camera::Perspective>
static auto fields(T &Value) {
  return std::tie(Value.FieldOfViewDegrees, Value.NearClip, Value.FarClip);
}

template <typename T>
  requires std::is_same_v<std::remove_cv_t<T>, camera::Orthographic>
static auto fields(T &Value) {
  return std::tie(Value.VerticalExtent, Value.NearClip, Value.FarClip);
}

template <typename T>
  requires std::is_same_v<std::remove_cv_t<T>, camera::CustomProjection>
static auto fields(T &Value) {
  return std::tie(Value.Matrix);
}

template <typename T>
  requires std::is_same_v<std::remove_cv_t<T>, CompiledHexCamera>
static auto fields(T &Value) {
  return std::tie(Value.ID, Value.WorldPose, Value.Projection);
}

template <typename T>
  requires std::is_same_v<std::remove_cv_t<T>, CompiledHexMap>
static auto fields(T &Value) {
  return std::tie(Value.Map, Value.Resources, Value.Materials,
                  Value.OriginLocalGeometry, Value.Barriers, Value.Models,
                  Value.Markers, Value.Cameras, Value.DefaultCameraID);
}

namespace {
template <typename T> struct IsVector : std::false_type {};

template <typename T, typename A>
struct IsVector<std::vector<T, A>> : std::true_type {};

template <typename T> struct IsOptional : std::false_type {};

template <typename T> struct IsOptional<std::optional<T>> : std::true_type {};

template <typename T> struct IsVariant : std::false_type {};

template <typename... T>
struct IsVariant<std::variant<T...>> : std::true_type {};

template <typename T> struct IsArray : std::false_type {};

template <typename T, size_t N>
struct IsArray<std::array<T, N>> : std::true_type {};

struct Writer {
  std::vector<std::byte> Bytes;
  Error Failure;

  void integer(uint64_t Value, size_t Count) {
    for (size_t I = 0; I < Count; ++I)
      Bytes.push_back(static_cast<std::byte>((Value >> (I * 8)) & 255));
  }

  template <typename T> void write(const T &Value) {
    if (Failure)
      return;
    if constexpr (std::is_same_v<T, bool>) {
      integer(Value, 1);
    } else if constexpr (std::is_enum_v<T>) {
      integer(static_cast<uint32_t>(Value), 4);
    } else if constexpr (std::is_integral_v<T>) {
      integer(static_cast<std::make_unsigned_t<T>>(Value), sizeof(T));
    } else if constexpr (std::is_same_v<T, float>) {
      if (!std::isfinite(Value))
        Failure = makeError("tengine: non-finite compiled map scalar");
      else
        integer(std::bit_cast<uint32_t>(Value), 4);
    } else if constexpr (std::is_same_v<T, std::string>) {
      if (!validText(Value)) {
        Failure = makeError(
            "tengine: compiled map strings require UTF-8 without NUL");
        return;
      }
      if (Value.size() > std::numeric_limits<uint32_t>::max()) {
        Failure =
            makeError("tengine: compiled map string exceeds format limits");
        return;
      }
      integer(Value.size(), 4);
      for (const unsigned char Character : Value)
        Bytes.push_back(static_cast<std::byte>(Character));
    } else if constexpr (std::is_same_v<T, assets::vfs::Path>) {
      write(Value.string());
    } else if constexpr (IsVector<T>::value) {
      if (Value.size() > std::numeric_limits<uint32_t>::max()) {
        Failure =
            makeError("tengine: compiled map array exceeds format limits");
        return;
      }
      integer(Value.size(), 4);
      for (const auto &Element : Value)
        write(Element);
    } else if constexpr (IsArray<T>::value) {
      for (const auto &Element : Value)
        write(Element);
    } else if constexpr (IsOptional<T>::value) {
      write(Value.has_value());
      if (Value)
        write(*Value);
    } else if constexpr (IsVariant<T>::value) {
      integer(Value.index(), 4);
      std::visit([&](const auto &Element) { write(Element); }, Value);
    } else {
      std::apply([&](const auto &...Member) { (write(Member), ...); },
                 fields(Value));
    }
  }
};

struct Reader {
  std::span<const std::byte> Bytes;
  size_t Cursor = 0;
  Error Failure;
  uint32_t Version = HexMapFormatVersion;

  uint64_t integer(size_t Count) {
    if (Failure)
      return 0;
    if (Count > Bytes.size() - Cursor) {
      Failure = makeError("tengine: truncated compiled map");
      return 0;
    }
    uint64_t Value = 0;
    for (size_t I = 0; I < Count; ++I)
      Value |= uint64_t(std::to_integer<uint8_t>(Bytes[Cursor++])) << (I * 8);
    return Value;
  }

  template <size_t I = 0, typename T> void alternative(T &Value, size_t Index) {
    if constexpr (I == std::variant_size_v<T>) {
      Failure = makeError("tengine: invalid compiled map variant tag");
    } else {
      if (I == Index) {
        Value.template emplace<I>();
        read(std::get<I>(Value));
      } else {
        alternative<I + 1>(Value, Index);
      }
    }
  }

  template <typename T> void read(T &Value) {
    if (Failure)
      return;
    if constexpr (std::is_same_v<T, bool>) {
      const auto Raw = integer(1);
      if (Raw > 1)
        Failure = makeError("tengine: invalid compiled map boolean");
      Value = Raw != 0;
    } else if constexpr (std::is_enum_v<T>) {
      Value = static_cast<T>(integer(4));
    } else if constexpr (std::is_integral_v<T>) {
      const auto Raw = static_cast<std::make_unsigned_t<T>>(integer(sizeof(T)));
      if constexpr (std::is_signed_v<T>)
        Value = std::bit_cast<T>(Raw);
      else
        Value = Raw;
    } else if constexpr (std::is_same_v<T, float>) {
      Value = std::bit_cast<float>(static_cast<uint32_t>(integer(4)));
      if (!std::isfinite(Value))
        Failure = makeError("tengine: non-finite compiled map scalar");
    } else if constexpr (std::is_same_v<T, std::string>) {
      const auto Count = integer(4);
      if (Failure)
        return;
      if (Count > Bytes.size() - Cursor) {
        Failure = makeError("tengine: truncated compiled map string");
        return;
      }
      Value.assign(reinterpret_cast<const char *>(Bytes.data() + Cursor),
                   static_cast<size_t>(Count));
      Cursor += static_cast<size_t>(Count);
      if (!validText(Value))
        Failure = makeError(
            "tengine: compiled map strings require UTF-8 without NUL");
    } else if constexpr (std::is_same_v<T, assets::vfs::Path>) {
      std::string Text;
      read(Text);
      if (Failure)
        return;
      auto Path = assets::vfs::Path::parse(Text);
      if (!Path || Path->string() != Text) {
        Failure = makeError("tengine: noncanonical compiled map resource path");
        return;
      }
      Value = *Path;
    } else if constexpr (IsVector<T>::value) {
      const auto Count = integer(4);
      if (Failure)
        return;
      if (Count > Bytes.size() - Cursor || Count > Value.max_size()) {
        Failure = makeError("tengine: invalid compiled map array length");
        return;
      }
      Value.resize(static_cast<size_t>(Count));
      for (auto &Element : Value) {
        read(Element);
        if (Failure)
          return;
      }
    } else if constexpr (IsArray<T>::value) {
      for (auto &Element : Value)
        read(Element);
    } else if constexpr (IsOptional<T>::value) {
      bool Present = false;
      read(Present);
      if (Present && !Failure) {
        Value.emplace();
        read(*Value);
      } else {
        Value.reset();
      }
    } else if constexpr (IsVariant<T>::value) {
      const auto Index = integer(4);
      if (!Failure)
        alternative(Value, static_cast<size_t>(Index));
    } else if constexpr (std::is_same_v<T, HexCell>) {
      read(Value.Coordinate);
      read(Value.FloorMaterial);
      if (Version >= 3) {
        read(Value.Type);
        read(Value.Height);
      }
    } else if constexpr (std::is_same_v<T, HexBoundary>) {
      std::apply([&](auto &...Member) { (read(Member), ...); },
                 std::tie(Value.Edge, Value.Kind, Value.Material, Value.Height,
                          Value.Thickness, Value.BarrierID,
                          Value.InitiallyOpen));
      if (Version >= 3)
        read(Value.Smoothness);
    } else {
      std::apply([&](auto &...Member) { (read(Member), ...); }, fields(Value));
    }
  }
};
} // namespace

Expected<std::vector<std::byte>> encodeHexMap(const CompiledHexMap &Map) {
  if (auto Failure = validate(Map))
    return Failure;
  try {
    Writer Payload;
    Payload.write(Map);
    if (Payload.Failure)
      return Payload.Failure;

    // Prefix the encoded map with its magic, format version, and payload size.
    Writer Output;
    for (const unsigned char Character : Magic)
      Output.Bytes.push_back(static_cast<std::byte>(Character));
    Output.integer(Map.FormatVersion, 4);
    Output.integer(Payload.Bytes.size(), 8);
    Output.Bytes.insert(Output.Bytes.end(), Payload.Bytes.begin(),
                        Payload.Bytes.end());
    return std::move(Output.Bytes);
  } catch (const std::bad_alloc &) {
    return makeError("tengine: compiled map exceeds available memory");
  }
}

Expected<CompiledHexMap> decodeHexMap(std::span<const std::byte> Bytes) {
  if (Bytes.size() < HeaderSize ||
      std::memcmp(Bytes.data(), Magic.data(), 8) != 0)
    return makeError("tengine: invalid compiled map header");
  try {
    Reader Input{Bytes, 8, {}};
    const auto Version = Input.integer(4);
    const auto Size = Input.integer(8);
    if ((Version < 1 || Version > HexMapFormatVersion) ||
        Size != Bytes.size() - HeaderSize)
      return makeError("tengine: unsupported map version or payload length");

    Input.Version = static_cast<uint32_t>(Version);
    CompiledHexMap Result;
    Result.FormatVersion = HexMapFormatVersion;
    Input.read(Result);
    if (Version == 1)
      for (const auto &Request : Result.Resources.Resources)
        if (std::holds_alternative<assets::SpriteRequest>(Request))
          return makeError(
              "tengine: sprite request is not valid in a version-1 map");
    if (Input.Failure)
      return Input.Failure;

    // Reject trailing data before validating the decoded map references.
    if (Input.Cursor != Bytes.size())
      return makeError("tengine: trailing bytes in compiled map");
    if (auto Failure = validate(Result))
      return Failure;
    return Result;
  } catch (const std::bad_alloc &) {
    return makeError("tengine: compiled map exceeds available memory");
  }
}

Expected<CompiledHexMap> loadHexMap(const assets::vfs::FileSystem &Content,
                                    const assets::vfs::Path &Path) {
  auto Bytes = Content.read(Path);
  if (!Bytes)
    return Bytes.takeError();
  return decodeHexMap(*Bytes);
}
} // namespace tengine::scene

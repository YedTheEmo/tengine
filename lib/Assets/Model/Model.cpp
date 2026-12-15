#include "AssetInternals.h"
#include "tengine/Math/Normals.h"
#define CGLTF_IMPLEMENTATION
#include <cgltf.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstring>
#include <limits>
#include <map>
#include <memory>
#include <string_view>
#include <tuple>
#include <unordered_map>
#include <utility>

namespace tengine::assets {
Error validate(const MeshData &Mesh) {
  const auto Count =
      Mesh.Indices.empty() ? Mesh.Vertices.size() : Mesh.Indices.size();
  if (Mesh.Vertices.empty() ||
      Mesh.Vertices.size() > std::numeric_limits<uint32_t>::max() || !Count ||
      Count % 3 || Count > std::numeric_limits<uint32_t>::max())
    return makeError("tengine: mesh requires a nonempty 32-bit triangle list");
  for (const auto &Vertex : Mesh.Vertices) {
    const math::Vector3 Position{Vertex.Position[0], Vertex.Position[1],
                                 Vertex.Position[2]};
    const math::Vector3 Normal{Vertex.Normal[0], Vertex.Normal[1],
                               Vertex.Normal[2]};
    if (!math::isFinite(Position) || !math::isFinite(Normal) ||
        Normal == math::Vector3{} || !std::isfinite(Vertex.UV[0]) ||
        !std::isfinite(Vertex.UV[1]))
      return makeError(
          "tengine: mesh contains invalid vertices or missing normals");
  }
  for (const auto Index : Mesh.Indices)
    if (Index >= Mesh.Vertices.size())
      return makeError("tengine: mesh index exceeds vertex bounds");
  return Error::success();
}

namespace detail {

static int hexDigit(char Character) {
  if (Character >= '0' && Character <= '9')
    return Character - '0';
  if (Character >= 'a' && Character <= 'f')
    return Character - 'a' + 10;
  if (Character >= 'A' && Character <= 'F')
    return Character - 'A' + 10;
  return -1;
}

static Expected<vfs::Path> resolveURI(const vfs::Path &Model, const char *URI) {
  if (!URI || !*URI)
    return makeError("tengine: model dependency requires a URI");
  std::string Decoded;
  const std::string_view Text(URI);
  for (size_t I = 0; I < Text.size(); ++I) {
    if (Text[I] == '%') {
      if (Text.size() - I < 3 || hexDigit(Text[I + 1]) < 0 ||
          hexDigit(Text[I + 2]) < 0)
        return makeError("tengine: invalid percent-encoded model URI");
      Decoded += static_cast<char>((hexDigit(Text[I + 1]) << 4) |
                                   hexDigit(Text[I + 2]));
      I += 2;
    } else {
      if (Text[I] == '?' || Text[I] == '#')
        return makeError(
            "tengine: model URI queries and fragments are unsupported");
      Decoded += Text[I];
    }
  }
  return Model.parent().resolve(Decoded);
}

static int base64Digit(char Character) {
  if (Character >= 'A' && Character <= 'Z')
    return Character - 'A';
  if (Character >= 'a' && Character <= 'z')
    return Character - 'a' + 26;
  if (Character >= '0' && Character <= '9')
    return Character - '0' + 52;
  if (Character == '+')
    return 62;
  if (Character == '/')
    return 63;
  return -1;
}

static Expected<std::vector<uint8_t>> dataURI(const char *URI) {
  const std::string_view Text(URI);
  const auto Comma = Text.find(',');
  if (!Text.starts_with("data:") || Comma == std::string_view::npos ||
      !Text.substr(0, Comma).ends_with(";base64"))
    return makeError("tengine: model data URI requires base64 encoding");
  const auto Encoded = Text.substr(Comma + 1);
  if (Encoded.empty() || Encoded.size() % 4 ||
      Encoded.size() / 4 > std::numeric_limits<size_t>::max() / 3)
    return makeError("tengine: invalid model base64 length");
  std::vector<uint8_t> Result;
  Result.reserve(Encoded.size() / 4 * 3);
  for (size_t I = 0; I < Encoded.size(); I += 4) {
    const int A = base64Digit(Encoded[I]);
    const int B = base64Digit(Encoded[I + 1]);
    const bool PadC = Encoded[I + 2] == '=';
    const bool PadD = Encoded[I + 3] == '=';
    const int C = PadC ? 0 : base64Digit(Encoded[I + 2]);
    const int D = PadD ? 0 : base64Digit(Encoded[I + 3]);
    if (A < 0 || B < 0 || C < 0 || D < 0 || (PadC && !PadD) ||
        ((PadC || PadD) && I + 4 != Encoded.size()) || (PadC && (B & 15)) ||
        (!PadC && PadD && (C & 3)))
      return makeError("tengine: invalid model base64 data");
    Result.push_back(static_cast<uint8_t>((A << 2) | (B >> 4)));
    if (!PadC)
      Result.push_back(static_cast<uint8_t>((B << 4) | (C >> 2)));
    if (!PadD)
      Result.push_back(static_cast<uint8_t>((C << 6) | D));
  }
  return Result;
}

static Expected<TextureWrap> wrapMode(int Value) {
  switch (Value) {
  case 0:
  case 10497:
    return TextureWrap::Repeat;
  case 33071:
    return TextureWrap::ClampToEdge;
  case 33648:
    return TextureWrap::MirroredRepeat;
  default:
    return makeError("tengine: unsupported model texture wrap mode");
  }
}

namespace {
struct Primitive {
  MeshHandle Mesh;
  Material Surface;
};

struct Importer {
  cgltf_data &Data;
  AssetScope &Scope;
  const vfs::FileSystem &Content;
  ModelData Result;
  std::vector<bool> Active;
  std::unordered_map<const cgltf_image *, ImageHandle> Images;
  std::unordered_map<const cgltf_material *, Material> Materials;
  std::unordered_map<const cgltf_primitive *, Primitive> PrimitiveMap;
  std::map<std::tuple<size_t, uint32_t, uint32_t, uint32_t, uint32_t>,
           TextureHandle>
      Textures;

  void warning(const std::string &Message) {
    const auto Full = Result.Source.string() + ": " + Message;
    if (std::find(Result.Warnings.begin(), Result.Warnings.end(), Full) ==
        Result.Warnings.end())
      Result.Warnings.push_back(Full);
  }

  Expected<ImageHandle> image(const cgltf_image *Source) {
    if (!Source)
      return makeError("tengine: model texture has no image");
    if (auto Found = Images.find(Source); Found != Images.end())
      return Found->second;
    ImageHandle Handle;
    if (Source->buffer_view) {
      const auto *View = Source->buffer_view;
      const auto *Bytes = cgltf_buffer_view_data(View);
      if (!Bytes)
        return makeError("tengine: model embedded image has no data");
      auto Decoded = decodeImage({Bytes, View->size});
      if (!Decoded)
        return Decoded.takeError();
      auto Created = Scope.createImage(std::move(*Decoded));
      if (!Created)
        return Created.takeError();
      Handle = *Created;
    } else if (Source->uri &&
               std::string_view(Source->uri).starts_with("data:")) {
      auto Bytes = dataURI(Source->uri);
      if (!Bytes)
        return Bytes.takeError();
      auto Decoded = decodeImage(*Bytes);
      if (!Decoded)
        return Decoded.takeError();
      auto Created = Scope.createImage(std::move(*Decoded));
      if (!Created)
        return Created.takeError();
      Handle = *Created;
    } else {
      auto Path = resolveURI(Result.Source, Source->uri);
      if (!Path)
        return Path.takeError();
      Result.Dependencies.push_back(*Path);
      auto Loaded = loadAsset(Scope, ImageRequest{*Path});
      if (!Loaded)
        return Loaded.takeError();
      Handle = std::get<ImageHandle>(*Loaded);
    }
    Images.emplace(Source, Handle);
    return Handle;
  }

  Expected<TextureHandle> texture(const cgltf_texture &Source,
                                  const TextureOptions &Sampling) {
    if (!Source.image)
      return makeError("tengine: unsupported or missing model texture source");
    const auto Key = std::tuple{static_cast<size_t>(Source.image - Data.images),
                                static_cast<uint32_t>(Sampling.Minification),
                                static_cast<uint32_t>(Sampling.Magnification),
                                static_cast<uint32_t>(Sampling.U),
                                static_cast<uint32_t>(Sampling.V)};
    if (auto Found = Textures.find(Key); Found != Textures.end())
      return Found->second;
    auto Image = image(Source.image);
    if (!Image)
      return Image.takeError();
    TextureHandle Handle;
    if (Source.image->uri &&
        !std::string_view(Source.image->uri).starts_with("data:")) {
      auto Path = resolveURI(Result.Source, Source.image->uri);
      if (!Path)
        return Path.takeError();
      auto Loaded = loadAsset(Scope, TextureRequest{*Path, Sampling});
      if (!Loaded)
        return Loaded.takeError();
      Handle = std::get<TextureHandle>(*Loaded);
    } else {
      auto Created = Scope.createTexture({*Image, Sampling});
      if (!Created)
        return Created.takeError();
      Handle = *Created;
    }
    Textures.emplace(Key, Handle);
    return Handle;
  }

  Expected<Material> material(const cgltf_material *Source) {
    if (auto Found = Materials.find(Source); Found != Materials.end())
      return Found->second;
    Material Surface;
    if (Source) {
      if (Source->alpha_mode != cgltf_alpha_mode_opaque)
        return makeError("tengine: only opaque model materials are supported");
      Surface.Unlit = Source->unlit;
      if (Source->has_pbr_metallic_roughness) {
        std::copy_n(Source->pbr_metallic_roughness.base_color_factor, 4,
                    Surface.Tint.begin());
        const auto &View = Source->pbr_metallic_roughness.base_color_texture;
        if (View.texture) {
          if (View.texcoord != 0 || View.has_transform)
            return makeError(
                "tengine: model base-color textures require untransformed UV0");
          TextureOptions Sampling;
          if (const auto *Sampler = View.texture->sampler) {
            auto HorizontalWrap = wrapMode(Sampler->wrap_s);
            auto VerticalWrap = wrapMode(Sampler->wrap_t);
            if (!HorizontalWrap)
              return HorizontalWrap.takeError();
            if (!VerticalWrap)
              return VerticalWrap.takeError();
            Sampling.U = *HorizontalWrap;
            Sampling.V = *VerticalWrap;
            if (Sampler->mag_filter != 0 && Sampler->mag_filter != 9728 &&
                Sampler->mag_filter != 9729)
              return makeError("tengine: invalid model magnification filter");
            Sampling.Magnification = Sampler->mag_filter == 9728
                                         ? TextureFilter::Nearest
                                         : TextureFilter::Linear;
            switch (Sampler->min_filter) {
            case 9728:
            case 9984:
            case 9986:
              Sampling.Minification = TextureFilter::Nearest;
              break;
            case 0:
            case 9729:
            case 9985:
            case 9987:
              Sampling.Minification = TextureFilter::Linear;
              break;
            default:
              return makeError("tengine: invalid model minification filter");
            }
            if (Sampler->min_filter >= 9984 && Sampler->min_filter <= 9987)
              warning("mipmap filtering uses the base image level");
          }
          auto Texture = texture(*View.texture, Sampling);
          if (!Texture)
            return Texture.takeError();
          Surface.Texture = *Texture;
        }
        if (Source->pbr_metallic_roughness.metallic_roughness_texture.texture ||
            Source->pbr_metallic_roughness.metallic_factor != 0 ||
            Source->pbr_metallic_roughness.roughness_factor != 1)
          warning("metallic/roughness lighting inputs are ignored");
      }
      if (Source->normal_texture.texture || Source->occlusion_texture.texture ||
          Source->emissive_texture.texture ||
          Source->has_pbr_specular_glossiness || Source->has_clearcoat ||
          Source->has_transmission || Source->has_volume || Source->has_ior ||
          Source->has_specular || Source->has_sheen ||
          Source->has_emissive_strength || Source->has_iridescence ||
          Source->has_anisotropy || Source->has_dispersion ||
          Source->emissive_factor[0] != 0 || Source->emissive_factor[1] != 0 ||
          Source->emissive_factor[2] != 0)
        warning("unsupported material lighting inputs are ignored");
      if (Source->double_sided)
        warning("double-sided material flag is ignored");
    }
    for (const auto Value : Surface.Tint)
      if (!std::isfinite(Value) || Value < 0 || Value > 1)
        return makeError("tengine: invalid model base color");
    Materials.emplace(Source, Surface);
    return Surface;
  }

  Expected<Primitive> primitive(const cgltf_primitive &Source) {
    auto Existing = PrimitiveMap.find(&Source);
    if (Existing != PrimitiveMap.end())
      return Existing->second;
    if (Source.type != cgltf_primitive_type_triangles || Source.targets_count ||
        Source.has_draco_mesh_compression)
      return makeError("tengine: model requires unsupported topology, morph "
                       "targets, or compression");
    const cgltf_accessor *Positions = nullptr;
    const cgltf_accessor *UV = nullptr;
    const cgltf_accessor *Normals = nullptr;
    for (size_t I = 0; I < Source.attributes_count; ++I) {
      const auto &Attribute = Source.attributes[I];
      if (Attribute.type == cgltf_attribute_type_position)
        Positions = Attribute.data;
      if (Attribute.type == cgltf_attribute_type_texcoord &&
          Attribute.index == 0)
        UV = Attribute.data;
      if (Attribute.type == cgltf_attribute_type_normal)
        Normals = Attribute.data;
      if (Attribute.type == cgltf_attribute_type_color)
        return makeError("tengine: vertex-colour models are not yet supported");
    }
    if (!Positions || Positions->type != cgltf_type_vec3 || !Positions->count ||
        Positions->count > std::numeric_limits<uint32_t>::max() ||
        Positions->count > std::numeric_limits<size_t>::max() / 3)
      return makeError("tengine: invalid model position accessor");
    if (UV && (UV->type != cgltf_type_vec2 || UV->count != Positions->count))
      return makeError("tengine: invalid model UV accessor");
    auto Surface = material(Source.material);
    if (!Surface)
      return Surface.takeError();
    if (!UV && Surface->Texture)
      return makeError("tengine: textured model primitive requires UV0");
    std::vector<float> PositionData(Positions->count * 3);
    if (cgltf_accessor_unpack_floats(Positions, PositionData.data(),
                                     PositionData.size()) !=
        PositionData.size())
      return makeError("tengine: cannot decode model positions");
    std::vector<float> UVData(Positions->count * 2, 0);
    if (UV && cgltf_accessor_unpack_floats(UV, UVData.data(), UVData.size()) !=
                  UVData.size())
      return makeError("tengine: cannot decode model UVs");
    std::vector<float> NormalData(Positions->count * 3, 0);
    if (Normals &&
        (Normals->type != cgltf_type_vec3 ||
         Normals->count != Positions->count ||
         cgltf_accessor_unpack_floats(Normals, NormalData.data(),
                                      NormalData.size()) != NormalData.size()))
      return makeError("tengine: invalid model normal accessor");
    MeshData Mesh;
    Mesh.Vertices.resize(Positions->count);
    for (size_t I = 0; I < Positions->count; ++I) {
      std::copy_n(PositionData.data() + I * 3, 3,
                  Mesh.Vertices[I].Position.begin());
      std::copy_n(UVData.data() + I * 2, 2, Mesh.Vertices[I].UV.begin());
      std::copy_n(NormalData.data() + I * 3, 3,
                  Mesh.Vertices[I].Normal.begin());
    }
    for (float Value : PositionData)
      if (!std::isfinite(Value))
        return makeError("tengine: non-finite model position");
    for (float Value : UVData)
      if (!std::isfinite(Value))
        return makeError("tengine: non-finite model UV");
    if (Source.indices) {
      if (Source.indices->type != cgltf_type_scalar ||
          (Source.indices->component_type != cgltf_component_type_r_8u &&
           Source.indices->component_type != cgltf_component_type_r_16u &&
           Source.indices->component_type != cgltf_component_type_r_32u) ||
          Source.indices->count > std::numeric_limits<uint32_t>::max())
        return makeError("tengine: unsupported model index accessor");
      Mesh.Indices.resize(Source.indices->count);
      if (cgltf_accessor_unpack_indices(
              Source.indices, Mesh.Indices.data(), sizeof(uint32_t),
              Mesh.Indices.size()) != Mesh.Indices.size())
        return makeError("tengine: cannot decode model indices");
      for (uint32_t Index : Mesh.Indices)
        if (Index >= Positions->count)
          return makeError("tengine: model index outside vertex data");
    }
    size_t Count = Source.indices ? Mesh.Indices.size() : Mesh.Vertices.size();
    if (!Count || Count % 3)
      return makeError("tengine: model triangle count is invalid");
    if (auto Err = math::prepareNormals(Mesh.Vertices, Mesh.Indices, !Normals))
      return Err;
    auto Handle = Scope.createMesh(std::move(Mesh));
    if (!Handle)
      return Handle.takeError();
    Primitive Imported{*Handle, *Surface};
    PrimitiveMap.emplace(&Source, Imported);
    return Imported;
  }

  Error node(const cgltf_node &Node, const math::Matrix4 &Parent,
             unsigned Depth = 0) {
    const auto Index = static_cast<size_t>(&Node - Data.nodes);
    if (Index >= Active.size() || Depth > 256 || Active[Index])
      return makeError("tengine: cyclic or excessively deep model hierarchy");
    if (Node.skin || Node.has_mesh_gpu_instancing)
      return makeError(
          "tengine: skinned or extension-instanced models are unsupported");
    Active[Index] = true;
    math::Matrix4 Local;
    cgltf_node_transform_local(&Node, Local.Elements.data());
    const auto World = Parent * Local;
    if (!math::isFinite(World))
      return makeError("tengine: non-finite model transform");
    if (Node.mesh)
      for (size_t I = 0; I < Node.mesh->primitives_count; ++I) {
        auto Imported = primitive(Node.mesh->primitives[I]);
        if (!Imported)
          return Imported.takeError();
        Result.Parts.push_back({Imported->Mesh, Imported->Surface, World});
      }
    for (size_t I = 0; I < Node.children_count; ++I)
      if (auto Failure = node(*Node.children[I], World, Depth + 1))
        return Failure;
    Active[Index] = false;
    return Error::success();
  }
};
} // namespace

Expected<ModelHandle> importModel(AssetScope &Scope, const vfs::Path &Path) {
  const auto &Name = Path.string();
  if (!Name.ends_with(".gltf") && !Name.ends_with(".glb"))
    return makeError("tengine: model must use .gltf or .glb");
  auto Content = AssetAccess::content(Scope);
  if (!Content)
    return Content.takeError();
  auto Bytes = (*Content)->read(Path);
  if (!Bytes)
    return Bytes.takeError();
  cgltf_options Options{};
  cgltf_data *Parsed = nullptr;
  if (cgltf_parse(&Options, Bytes->data(), Bytes->size(), &Parsed) !=
      cgltf_result_success)
    return makeError("tengine: cannot parse glTF model: " + Name);
  const std::unique_ptr<cgltf_data, decltype(&cgltf_free)> Owner(Parsed,
                                                                 cgltf_free);
  if (!Parsed->asset.version ||
      std::string_view(Parsed->asset.version) != "2.0")
    return makeError("tengine: only glTF 2.0 models are supported");
  for (size_t I = 0; I < Parsed->extensions_required_count; ++I)
    if (std::string_view(Parsed->extensions_required[I]) !=
        "KHR_materials_unlit")
      return makeError("tengine: unsupported required glTF extension: " +
                       std::string(Parsed->extensions_required[I]));
  for (size_t I = 0; I < Parsed->buffer_views_count; ++I)
    if (Parsed->buffer_views[I].has_meshopt_compression)
      return makeError("tengine: compressed glTF buffer views are unsupported");

  // Keep external and embedded buffers alive while cgltf reads their accessors.
  std::vector<std::vector<uint8_t>> Buffers(Parsed->buffers_count);
  Importer Loader{*Parsed,
                  Scope,
                  **Content,
                  {},
                  std::vector<bool>(Parsed->nodes_count, false),
                  {},
                  {},
                  {},
                  {}};
  Loader.Result.Source = Path;
  Loader.Result.Dependencies.push_back(Path);
  for (size_t I = 0; I < Parsed->buffers_count; ++I) {
    auto &Buffer = Parsed->buffers[I];
    if (!Buffer.uri) {
      if (I != 0 || !Parsed->bin || Parsed->bin_size < Buffer.size)
        return makeError("tengine: glTF buffer has no complete binary source");
      Buffer.data = const_cast<void *>(Parsed->bin);
    } else if (std::string_view(Buffer.uri).starts_with("data:")) {
      auto Decoded = dataURI(Buffer.uri);
      if (!Decoded)
        return Decoded.takeError();
      Buffers[I] = std::move(*Decoded);
      if (Buffers[I].size() < Buffer.size)
        return makeError("tengine: embedded glTF buffer is truncated");
      Buffer.data = Buffers[I].data();
    } else {
      auto Dependency = resolveURI(Path, Buffer.uri);
      if (!Dependency)
        return Dependency.takeError();
      auto External = (*Content)->read(*Dependency);
      if (!External)
        return External.takeError();
      if (External->size() < Buffer.size)
        return makeError("tengine: external glTF buffer is truncated");
      Buffers[I].resize(External->size());
      if (!External->empty())
        std::memcpy(Buffers[I].data(), External->data(), External->size());
      Buffer.data = Buffers[I].data();
      Loader.Result.Dependencies.push_back(*Dependency);
    }
    Buffer.data_free_method = cgltf_data_free_method_none;
  }

  if (cgltf_validate(Parsed) != cgltf_result_success)
    return makeError("tengine: invalid glTF model data: " + Name);
  if (Parsed->animations_count)
    Loader.warning("animation tracks ignored; using static authored pose");

  // Import the selected scene using its static authored node poses.
  const cgltf_scene *Scene = Parsed->scene;
  if (!Scene && Parsed->scenes_count)
    Scene = &Parsed->scenes[0];
  if (Scene) {
    for (size_t I = 0; I < Scene->nodes_count; ++I)
      if (auto Failure = Loader.node(*Scene->nodes[I], {}))
        return Failure;
  } else {
    for (size_t I = 0; I < Parsed->nodes_count; ++I)
      if (!Parsed->nodes[I].parent)
        if (auto Failure = Loader.node(Parsed->nodes[I], {}))
          return Failure;
  }
  if (Loader.Result.Parts.empty())
    return makeError("tengine: model contains no instantiated static meshes");

  auto &Dependencies = Loader.Result.Dependencies;
  std::sort(
      Dependencies.begin(), Dependencies.end(),
      [](const auto &A, const auto &B) { return A.string() < B.string(); });
  Dependencies.erase(std::unique(Dependencies.begin(), Dependencies.end()),
                     Dependencies.end());
  return Scope.createModel(std::move(Loader.Result));
}
} // namespace detail
} // namespace tengine::assets

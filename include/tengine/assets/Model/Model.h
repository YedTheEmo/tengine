//==------------------------- Model.h - Model data -------------------------==//
//
// Meshes, materials, and the parts making up a model.
//
//==------------------------------------------------------------------------==//

#ifndef TENGINE_ASSETS_MODEL_MODEL_H
#define TENGINE_ASSETS_MODEL_MODEL_H

#include "tengine/Assets/Asset.h"
#include "tengine/Assets/VFS/VirtualFileSystem.h"
#include "tengine/Math/Math.h"

#include <array>
#include <cstdint>
#include <string>
#include <vector>

namespace tengine::assets {
struct Vertex {
  std::array<float, 3> Position{};
  std::array<float, 2> UV{};
  std::array<float, 3> Normal{};
};

struct MeshData {
  std::vector<Vertex> Vertices;
  std::vector<uint32_t> Indices;
};

struct Material {
  TextureHandle Texture;
  std::array<float, 4> Tint = {1, 1, 1, 1};
  bool Unlit = false;
  bool Outlined = true;
};

struct ModelPart {
  MeshHandle Mesh;
  Material Surface;
  math::Matrix4 Placement;
};

struct ModelData {
  vfs::Path Source;
  std::vector<ModelPart> Parts;
  std::vector<vfs::Path> Dependencies;
  std::vector<std::string> Warnings;
};

Error validate(const MeshData &Mesh);
} // namespace tengine::assets

#endif // TENGINE_ASSETS_MODEL_MODEL_H

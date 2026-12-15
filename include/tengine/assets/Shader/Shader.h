//==------------------------ Shader.h - Shader data ------------------------==//
//
// Load and validate compiled SPIR-V shader data.
//
//==------------------------------------------------------------------------==//

#ifndef TENGINE_ASSETS_SHADER_SHADER_H
#define TENGINE_ASSETS_SHADER_SHADER_H

#include "tengine/Assets/VFS/VirtualFileSystem.h"
#include "tengine/Support/Error.h"

#include <cstdint>
#include <vector>

namespace tengine::assets {
enum class ShaderStage { Vertex, Fragment };

struct ShaderData {
  ShaderStage Stage = ShaderStage::Fragment;
  std::vector<uint32_t> Spirv;
};

Expected<ShaderData> loadShader(const vfs::FileSystem &Content,
                                const vfs::Path &Path, ShaderStage Stage);
Error validate(const ShaderData &Shader);
} // namespace tengine::assets

#endif // TENGINE_ASSETS_SHADER_SHADER_H

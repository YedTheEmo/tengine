//==-------------- ShaderInterface.h - Custom shader contract --------------==//
//
// Defines and validates the interface custom shaders must follow.
//
//==------------------------------------------------------------------------==//

#ifndef TENGINE_RENDERER_SHADERINTERFACE_H
#define TENGINE_RENDERER_SHADERINTERFACE_H

#include "tengine/Assets/Asset.h"
#include "tengine/Assets/Shader/Shader.h"

#include <cstdint>
#include <vector>

namespace tengine::renderer {
struct ShaderProgram {
  assets::ShaderHandle Vertex;
  assets::ShaderHandle Fragment;
};

struct VertexAttribute {
  uint32_t Location = 0;
  uint32_t OffsetBytes = 0;
  uint32_t SizeBytes = 0;
};

struct UniformBinding {
  uint32_t Set = 0;
  uint32_t Binding = 0;
  uint32_t SizeBytes = 0;
};

struct ProgramInterface {
  uint32_t VertexStrideBytes = 0;
  std::vector<VertexAttribute> Attributes;
  UniformBinding Environment;
};

ProgramInterface defaultQuadInterface();
ProgramInterface defaultSkyInterface();
ProgramInterface defaultPostInterface();
Error validateInterface(const assets::ShaderData &Vertex,
                        const assets::ShaderData &Fragment,
                        const ProgramInterface &Interface);
} // namespace tengine::renderer

#endif // TENGINE_RENDERER_SHADERINTERFACE_H

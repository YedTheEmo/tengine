//==---------------- ShaderCompiler.h - Shader compilation -----------------==//
//
// Compile shader sources into SPIR-V programs.
//
//==------------------------------------------------------------------------==//

#ifndef TENGINE_CLI_COMPILER_SHADERCOMPILER_H
#define TENGINE_CLI_COMPILER_SHADERCOMPILER_H

#include "tengine/Assets/Shader/Shader.h"
#include "tengine/CLI/Project/Project.h"
#include "tengine/Renderer/ShaderInterface.h"

#include <filesystem>
#include <string>

namespace tengine::cli {
struct ShaderCompileOptions {
  std::filesystem::path Compiler;
};

struct CompiledProgram {
  assets::ShaderData Vertex;
  assets::ShaderData Fragment;
  renderer::ProgramInterface Interface;
  std::string Diagnostics;
};

Expected<std::filesystem::path>
findShaderCompiler(const std::filesystem::path &Hint = {});
Expected<CompiledProgram> compileShader(const ShaderSource &Source,
                                        const ShaderCompileOptions &Options);
Error writeProgram(const CompiledProgram &Program,
                   const std::filesystem::path &VertexOutput,
                   const std::filesystem::path &FragmentOutput);
} // namespace tengine::cli

#endif // TENGINE_CLI_COMPILER_SHADERCOMPILER_H

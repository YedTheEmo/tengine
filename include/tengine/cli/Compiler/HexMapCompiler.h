//==---------------- HexMapCompiler.h - Hex map compilation ----------------==//
//
// Parse hex maps and bake their geometry and collision data.
//
//==------------------------------------------------------------------------==//

#ifndef TENGINE_CLI_COMPILER_HEXMAPCOMPILER_H
#define TENGINE_CLI_COMPILER_HEXMAPCOMPILER_H

#include "tengine/Scene/HexMap.h"

#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <optional>
#include <string>
#include <vector>

namespace tengine::cli {
enum class HexMapDiagnosticSeverity { Warning, Error };

struct HexMapDiagnostic {
  HexMapDiagnosticSeverity Severity = HexMapDiagnosticSeverity::Error;
  std::filesystem::path Source;
  uint32_t Line = 0;
  uint32_t Column = 0;
  std::string Message;
};

struct HexMapSourceFile {
  std::filesystem::path Path;
  std::string TOML;
};

struct HexMapParseResult {
  std::optional<scene::HexMapSource> Output;
  std::vector<HexMapDiagnostic> Diagnostics;
};

struct HexMapCompileOptions {
  std::string SceneID;
  assets::vfs::Path SceneResource;
};

struct CompiledHexMapArtifact {
  std::string SceneID;
  assets::vfs::Path SceneResource;
  scene::CompiledHexMap Map;
  std::vector<std::byte> Binary;
};

struct HexMapBuildResult {
  std::string SceneID;
  assets::vfs::Path SceneResource;
  std::filesystem::path OutputFile;
};

struct HexMapCompilation {
  std::optional<CompiledHexMapArtifact> Output;
  std::vector<HexMapDiagnostic> Diagnostics;
};

Expected<HexMapSourceFile> readHexMapSource(const std::filesystem::path &Path);
HexMapParseResult parseHexMap(const HexMapSourceFile &Source);
HexMapCompilation compileHexMap(const scene::HexMapSource &Source,
                                const assets::vfs::FileSystem &Content,
                                const HexMapCompileOptions &Options);
HexMapCompilation compileHexMap(const HexMapSourceFile &Source,
                                const assets::vfs::FileSystem &Content,
                                const HexMapCompileOptions &Options);
Error writeHexMap(const CompiledHexMapArtifact &Map,
                  const std::filesystem::path &Output);
} // namespace tengine::cli

#endif // TENGINE_CLI_COMPILER_HEXMAPCOMPILER_H

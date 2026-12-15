//==------------------- CppCompiler.h - C++ compilation --------------------==//
//
// Configure and build the game's C++ executable.
//
//==------------------------------------------------------------------------==//

#ifndef TENGINE_CLI_COMPILER_CPPCOMPILER_H
#define TENGINE_CLI_COMPILER_CPPCOMPILER_H

#include "tengine/CLI/Process/Process.h"

#include <filesystem>
#include <string>
#include <vector>

namespace tengine::cli {
struct CppCompileOptions {
  std::filesystem::path Compiler;
  std::filesystem::path WorkingDirectory;
  std::vector<std::filesystem::path> Sources;
  std::vector<std::filesystem::path> IncludeDirectories;
  std::filesystem::path EnginePackageDirectory;
  std::filesystem::path BuildDirectory;
  std::string Configuration;
  std::filesystem::path OutputFile;
  bool Release = false;
};

struct CppBuildResult {
  ProcessResult Process;
  std::vector<std::filesystem::path> RuntimeLibraries;
  std::vector<std::filesystem::path> LicenseFiles;
};

Expected<std::filesystem::path>
findCppCompiler(const std::filesystem::path &Hint = {});
Expected<CppBuildResult> compileCpp(const CppCompileOptions &Options);
} // namespace tengine::cli

#endif // TENGINE_CLI_COMPILER_CPPCOMPILER_H

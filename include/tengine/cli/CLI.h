//==------------------------ CLI.h - Game toolchain ------------------------==//
//
// Build, package, and launch a game project.
//
//==------------------------------------------------------------------------==//

#ifndef TENGINE_CLI_CLI_H
#define TENGINE_CLI_CLI_H

#include "tengine/Assets/VFS/VirtualFileSystem.h"
#include "tengine/CLI/Arguments.h"
#include "tengine/CLI/Compiler/CppCompiler.h"
#include "tengine/CLI/Compiler/HexMapCompiler.h"
#include "tengine/CLI/Compiler/ShaderCompiler.h"
#include "tengine/CLI/Compiler/StoryCompiler.h"
#include "tengine/CLI/Package/Package.h"
#include "tengine/CLI/Watch/Watch.h"

namespace tengine::cli {
struct BuildOptions {
  std::filesystem::path OutputDirectory = "output";
  std::filesystem::path CppCompiler;
  std::filesystem::path ShaderCompiler;
  bool Release = false;
};

struct BuildResult {
  std::filesystem::path Directory;
  std::filesystem::path Executable;
  std::filesystem::path GeneratedContentDirectory;
  std::vector<assets::vfs::Mount> DevelopmentMounts;
  std::vector<std::filesystem::path> ContentPackages;
  std::vector<HexMapBuildResult> Maps;
  std::filesystem::path Descriptor;
};

struct LaunchOptions {
  std::optional<bool> Fullscreen;
};

Expected<BuildResult> build(const Project &Project,
                            const BuildOptions &Options = {});
Expected<int> launch(const BuildResult &Build,
                     const LaunchOptions &Options = {});
int run(int Argc, const char *const *Argv);
} // namespace tengine::cli

#endif // TENGINE_CLI_CLI_H

#include "CLIConfig.h"
#include "CLIInternal.h"

#include <atomic>
#include <cstdlib>

namespace tengine::cli {
using namespace detail;

Expected<fs::path> findShaderCompiler(const fs::path &Hint) {
  return guard([&]() -> Expected<fs::path> {
    if (!Hint.empty()) {
      auto CompilerPath = detail::absolute(Hint);
      if (!fs::is_regular_file(CompilerPath))
        fail("Slang compiler does not exist: " + utf8(CompilerPath));
      return CompilerPath;
    }
    if (fs::is_regular_file(physical(TENGINE_SLANG_COMPILER)))
      return physical(TENGINE_SLANG_COMPILER);
    std::vector<fs::path> Directories;
    if (auto *VulkanSDKPath = std::getenv("VULKAN_SDK")) {
      Directories.push_back(physical(VulkanSDKPath) / "Bin");
      Directories.push_back(physical(VulkanSDKPath) / "bin");
    }
    if (auto *SearchPath = std::getenv("PATH")) {
#ifdef _WIN32
      constexpr char Separator = ';';
#else
      constexpr char Separator = ':';
#endif
      std::istringstream PathStream(SearchPath);
      std::string DirectoryName;
      while (std::getline(PathStream, DirectoryName, Separator))
        if (!DirectoryName.empty())
          Directories.push_back(physical(DirectoryName));
    }
    for (const auto &Directory : Directories) {
#ifdef _WIN32
      auto CompilerPath = Directory / "slangc.exe";
#else
      auto CompilerPath = Directory / "slangc";
#endif
      if (fs::is_regular_file(CompilerPath))
        return detail::absolute(CompilerPath);
    }
    fail("cannot find slangc; supply --slangc PATH");
  });
}

Expected<CompiledProgram> compileShader(const ShaderSource &Source,
                                        const ShaderCompileOptions &Options) {
  return guard([&]() -> Expected<CompiledProgram> {
    auto Compiler = take(findShaderCompiler(Options.Compiler));

    // Compile into a separate scratch directory and remove it when finished.
    static std::atomic<uint64_t> Serial{0};
    fs::path Scratch;
    for (unsigned I = 0; I < 128; ++I) {
      auto ScratchPath =
          fs::temp_directory_path() /
          ("tengine-shader-" +
           std::to_string(
               std::chrono::steady_clock::now().time_since_epoch().count()) +
           "-" + std::to_string(++Serial));
      if (fs::create_directory(ScratchPath)) {
        Scratch = ScratchPath;
        break;
      }
    }
    if (Scratch.empty())
      fail("cannot create shader scratch directory");
    struct Cleanup {
      fs::path Path;
      ~Cleanup() {
        std::error_code CleanupError;
        fs::remove_all(Path, CleanupError);
      }
    } Cleanup{Scratch};
    CompiledProgram Program;
    Program.Interface =
        Source.Kind == ShaderKind::Sky    ? renderer::defaultSkyInterface()
        : Source.Kind == ShaderKind::Post ? renderer::defaultPostInterface()
                                          : renderer::defaultQuadInterface();
    auto Compile = [&](const fs::path &Input, const char *Stage,
                       const char *Output, assets::ShaderStage Kind) {
      auto SourcePath = detail::absolute(Input);
      auto ProcessResult = take(runProcess(
          {Compiler,
           {utf8(SourcePath), "-entry", "main", "-stage", Stage, "-target",
            "spirv", "-profile", "spirv_1_5", "-matrix-layout-column-major",
            "-o", utf8(Scratch / Output)},
           SourcePath.parent_path(),
           {}}));
      Program.Diagnostics += ProcessResult.Output;
      if (ProcessResult.ExitCode)
        fail("shader compilation failed: " + ProcessResult.Output);
      assets::vfs::Options VFS;
      VFS.Mounts = {{assets::vfs::MountKind::Directory, Scratch, {}}};
      auto Content = take(assets::vfs::FileSystem::create(VFS));
      const auto ShaderPath = take(assets::vfs::Path::parse(Output));
      return take(assets::loadShader(*Content, ShaderPath, Kind));
    };
    Program.Vertex = Compile(Source.Vertex, "vertex", "vertex.spv",
                             assets::ShaderStage::Vertex);
    Program.Fragment = Compile(Source.Fragment, "fragment", "fragment.spv",
                               assets::ShaderStage::Fragment);

    // Check the shader pair against the renderer contract before returning it.
    require(renderer::validateInterface(Program.Vertex, Program.Fragment,
                                        Program.Interface));
    return Program;
  });
}

Error writeProgram(const CompiledProgram &Program, const fs::path &Vertex,
                   const fs::path &Fragment) {
  return guard([&]() -> Error {
    require(renderer::validateInterface(Program.Vertex, Program.Fragment,
                                        Program.Interface));
    auto Write = [&](const assets::ShaderData &Shader, const fs::path &Output) {
      std::vector<std::byte> Bytes;
      for (auto Word : Shader.Spirv)
        for (unsigned I = 0; I < 4; ++I)
          Bytes.push_back(static_cast<std::byte>((Word >> (8 * I)) & 255));
      require(platform::storage::replaceFileAtomically(Output, Bytes));
    };
    Write(Program.Vertex, Vertex);
    Write(Program.Fragment, Fragment);
    return Error::success();
  });
}
} // namespace tengine::cli

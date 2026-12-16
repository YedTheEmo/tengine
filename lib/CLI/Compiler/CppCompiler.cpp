#include "CLIConfig.h"
#include "CLIInternal.h"

#include <fstream>
#include <map>
#include <sstream>
#include <utility>

namespace tengine::cli {
using namespace detail;

static std::string
expandProject(const std::string &Template,
              const std::map<std::string, std::string> &Values) {
  std::string Result;
  size_t Position = 0;
  while (Position < Template.size()) {
    bool Replaced = false;
    if (Template[Position] == '@') {
      for (const auto &[Key, Value] : Values) {
        if (Template.compare(Position, Key.size(), Key) != 0)
          continue;
        Result += Value;
        Position += Key.size();
        Replaced = true;
        break;
      }
    }
    if (!Replaced)
      Result += Template[Position++];
  }
  return Result;
}

static std::vector<fs::path> readDeploymentFiles(const fs::path &Manifest) {
  std::ifstream Input(Manifest);
  if (!Input)
    fail("missing CMake deployment metadata: " + utf8(Manifest));
  std::vector<fs::path> Files;
  std::string Line;
  while (std::getline(Input, Line)) {
    if (!Line.empty() && Line.back() == '\r')
      Line.pop_back();
    if (Line.empty())
      continue;
    auto File = physical(Line);
    if (!fs::is_regular_file(File))
      fail("missing deployment dependency: " + utf8(File));
    Files.push_back(std::move(File));
  }
  if (Input.bad())
    fail("cannot read CMake deployment metadata: " + utf8(Manifest));
  std::sort(Files.begin(), Files.end());
  Files.erase(std::unique(Files.begin(), Files.end()), Files.end());
  return Files;
}

fs::path detail::enginePackage() { return physical(TENGINE_ENGINE_PACKAGE); }

Expected<fs::path> findCppCompiler(const fs::path &Hint) {
  return guard([&]() -> Expected<fs::path> {
    const auto Compiler = detail::absolute(physical(TENGINE_ENGINE_COMPILER));
    if (!fs::is_regular_file(Compiler))
      fail("engine C++ compiler is unavailable: " + utf8(Compiler));
    if (!Hint.empty() && !fs::equivalent(detail::absolute(Hint), Compiler))
      fail("C++ compiler override does not match the engine compiler");
    return Compiler;
  });
}

Expected<CppBuildResult> compileCpp(const CppCompileOptions &Options) {
  return guard([&]() -> Expected<CppBuildResult> {
    if (Options.Sources.empty() || Options.OutputFile.empty() ||
        Options.BuildDirectory.empty())
      fail("C++ build needs sources, output and a build directory");
    const auto Compiler = take(findCppCompiler(Options.Compiler));
    const auto SDK = Options.EnginePackageDirectory.empty()
                         ? enginePackage()
                         : detail::absolute(Options.EnginePackageDirectory);
    if (!fs::is_regular_file(SDK / "TEngineConfig.cmake"))
      fail("engine build-tree package is missing: " + utf8(SDK));
    const std::string Configuration =
        Options.Configuration.empty()
            ? (Options.Release ? "Release" : TENGINE_ENGINE_CONFIGURATION)
            : Options.Configuration;
    if (Configuration != "Debug" && Configuration != "Release" &&
        Configuration != "RelWithDebInfo" && Configuration != "MinSizeRel")
      fail("unsupported build configuration");
    const auto Output = detail::absolute(Options.OutputFile);
    const auto Build = detail::absolute(Options.BuildDirectory);
    const auto Source = Build / "project";
#ifdef _WIN32
    if (Output.extension() != ".exe")
      fail("Windows game output must have an .exe extension");
    const auto OutputName = Output.stem();
#else
    const auto OutputName = Output.filename();
#endif
    std::ostringstream Sources;
    std::ostringstream Includes;
    for (const auto &File : Options.Sources)
      Sources << "  "
              << cmakeQuote(detail::absolute(File, Options.WorkingDirectory))
              << '\n';
    for (const auto &Directory : Options.IncludeDirectories)
      Includes << "target_include_directories(game PRIVATE "
               << cmakeQuote(
                      detail::absolute(Directory, Options.WorkingDirectory))
               << ")\n";

    // Generate the game project against the engine build-tree package.
    const auto Template = readText(physical(TENGINE_SOURCE_ROOT) / "cmake" /
                                   "GameProject.cmake.in");
    const auto Project = expandProject(
        Template,
        {
            {"@SDK@", cmakeQuote(SDK)},
            {"@CONFIGURATION@", cmakeQuote(physical(Configuration))},
            {"@SOURCES@", Sources.str()},
            {"@INCLUDES@", Includes.str()},
            {"@OUTPUT_NAME@", cmakeQuote(OutputName)},
            {"@OUTPUT_DIRECTORY@", cmakeQuote(Output.parent_path())},
            {"@LICENSE_MANIFEST@", cmakeQuote(Build / "license-files.txt")},
            {"@RUNTIME_MANIFEST_ARGUMENT@",
             cmakeQuote(
                 physical("-DMANIFEST=" + utf8(Build / "runtime-files.txt")))},
            {"@COPY_RUNTIME_SCRIPT@",
             cmakeQuote(SDK.parent_path() / "CopyRuntime.cmake")},
        });
    const auto ProjectFile = Source / "CMakeLists.txt";
    if (!fs::is_regular_file(ProjectFile) || readText(ProjectFile) != Project)
      require(platform::storage::replaceFileAtomically(ProjectFile, Project));

    ProcessOptions Configure;
    Configure.Program = physical(TENGINE_CMAKE);
    Configure.WorkingDirectory = Options.WorkingDirectory;
    Configure.Arguments = {"-S",
                           utf8(Source),
                           "-B",
                           utf8(Build / "cache"),
                           "-DCMAKE_CXX_COMPILER=" + utf8(Compiler),
                           "-DCMAKE_BUILD_TYPE=" + Configuration,
                           "-DCMAKE_EXPORT_COMPILE_COMMANDS=ON",
                           "-G",
                           TENGINE_GENERATOR};
    if (std::string(TENGINE_GENERATOR_PLATFORM).size())
      Configure.Arguments.insert(Configure.Arguments.end(),
                                 {"-A", TENGINE_GENERATOR_PLATFORM});
    if (std::string(TENGINE_GENERATOR_TOOLSET).size())
      Configure.Arguments.insert(Configure.Arguments.end(),
                                 {"-T", TENGINE_GENERATOR_TOOLSET});

    // Build after configuration succeeds; preserve failure output.
    auto Configured = take(runProcess(Configure));
    if (Configured.ExitCode)
      return CppBuildResult{std::move(Configured), {}, {}};
    auto Built = take(runProcess(
        {physical(TENGINE_CMAKE),
         {"--build", utf8(Build / "cache"), "--config", Configuration},
         Options.WorkingDirectory,
         {}}));
    Built.Output = Configured.Output + Built.Output;

    CppBuildResult Result{std::move(Built), {}, {}};
    if (!Result.Process.ExitCode) {
      Result.RuntimeLibraries =
          readDeploymentFiles(Build / "runtime-files.txt");
      Result.LicenseFiles = readDeploymentFiles(Build / "license-files.txt");
    }
    return Result;
  });
}
} // namespace tengine::cli

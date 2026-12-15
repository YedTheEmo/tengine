#include "CLIConfig.h"
#include "CLIInternal.h"
#include "Development.h"

#include <cctype>
#include <iostream>

namespace tengine::cli {
using namespace detail;

static fs::path sourceIdentity(const fs::path &Path) {
  auto Result = fs::weakly_canonical(Path);
#ifdef _WIN32
  auto Name = Result.native();
  std::transform(Name.begin(), Name.end(), Name.begin(),
                 [](wchar_t Character) { return std::towlower(Character); });
  Result = Name;
#endif
  return Result;
}

static vfs::ResourceType resourceType(const fs::path &Path) {
  if (utf8(Path).ends_with(".sprite.toml"))
    return vfs::ResourceType::Text;
  auto Extension = utf8(Path.extension());
  std::transform(
      Extension.begin(), Extension.end(), Extension.begin(),
      [](unsigned char C) { return static_cast<char>(std::tolower(C)); });
  if (Extension == ".png" || Extension == ".jpg" || Extension == ".jpeg" ||
      Extension == ".bmp" || Extension == ".tga")
    return vfs::ResourceType::Image;
  if (Extension == ".gltf" || Extension == ".glb")
    return vfs::ResourceType::Model;
  if (Extension == ".wav")
    return vfs::ResourceType::Audio;
  if (Extension == ".ttf" || Extension == ".otf")
    return vfs::ResourceType::Font;
  if (Extension == ".spv")
    return vfs::ResourceType::Shader;
  return vfs::ResourceType::Binary;
}

static bool authoringFile(const fs::path &Path,
                          const std::set<fs::path> &Inputs) {
  if (Inputs.contains(sourceIdentity(Path)))
    return true;
  auto Extension = utf8(Path.extension());
  std::transform(
      Extension.begin(), Extension.end(), Extension.begin(),
      [](unsigned char C) { return static_cast<char>(std::tolower(C)); });
  if (Extension == ".cpp" || Extension == ".cc" || Extension == ".cxx" ||
      Extension == ".c++" || Extension == ".c" || Extension == ".h" ||
      Extension == ".hh" || Extension == ".hpp" || Extension == ".hxx" ||
      Extension == ".ipp" || Extension == ".inl" || Extension == ".slang" ||
      Extension == ".glsl" || Extension == ".hlsl" || Extension == ".vert" ||
      Extension == ".frag")
    return true;
  if (Path.filename() == "node.toml" || Path.filename() == "game.toml")
    return true;
  return false;
}

namespace {
struct BuildWorkspace {
  fs::path Root;

  ~BuildWorkspace() {
    std::error_code CleanupError;
    fs::remove_all(Root / "staging", CleanupError);
    if (CleanupError)
      std::cerr << "tengine: cannot clean staging: " << CleanupError.message()
                << '\n';
    fs::remove(Root / ".build-lock", CleanupError);
    if (CleanupError)
      std::cerr << "tengine: cannot release build lock: "
                << CleanupError.message() << '\n';
  }
};
} // namespace

static void validateWorkspace(const fs::path &Root) {
  for (const auto *Name :
       {"build", "generated", "staging", "run", "backup", ".build-lock"}) {
    const auto Path = Root / Name;
    if (fs::is_symlink(Path) || !within(Path, Root))
      fail("build workspace path escapes its output directory: " + utf8(Path));
  }
}

static BuildResult publishedPaths(BuildResult Build, const fs::path &Root) {
  const auto Staging = Root / "staging";
  auto Relocate = [&](fs::path &Path) {
    if (within(Path, Staging))
      Path = Root / Path.lexically_relative(Staging);
  };
  Relocate(Build.Directory);
  Relocate(Build.Executable);
  Relocate(Build.GeneratedContentDirectory);
  Relocate(Build.Descriptor);
  for (auto &Mount : Build.DevelopmentMounts)
    Relocate(Mount.Source);
  for (auto &Package : Build.ContentPackages)
    Relocate(Package);
  for (auto &Map : Build.Maps)
    Relocate(Map.OutputFile);
  return Build;
}

static void publishBuild(const fs::path &Root) {
  const auto Backup = Root / "backup";
  fs::create_directory(Backup);
  std::vector<fs::path> Saved;
  std::vector<fs::path> Installed;
  Saved.reserve(2);
  Installed.reserve(2);
  try {
    for (const auto *Name : {"run", "generated"}) {
      const fs::path Directory(Name);
      if (fs::exists(Root / Directory)) {
        Saved.push_back(Directory);
        fs::rename(Root / Directory, Backup / Directory);
      }
    }
    for (const auto *Name : {"generated", "run"}) {
      const fs::path Directory(Name);
      Installed.push_back(Directory);
      fs::rename(Root / "staging" / Directory, Root / Directory);
    }
  } catch (const std::exception &Exception) {
    std::string Problem = Exception.what();
    for (auto Directory = Installed.rbegin(); Directory != Installed.rend();
         ++Directory) {
      std::error_code RestoreError;
      if (fs::exists(Root / *Directory))
        fs::rename(Root / *Directory, Root / "staging" / *Directory,
                   RestoreError);
      if (RestoreError)
        Problem += "; cannot remove candidate: " + RestoreError.message();
    }
    for (auto Directory = Saved.rbegin(); Directory != Saved.rend();
         ++Directory) {
      std::error_code RestoreError;
      if (fs::exists(Backup / *Directory))
        fs::rename(Backup / *Directory, Root / *Directory, RestoreError);
      if (RestoreError)
        Problem +=
            "; cannot restore previous output: " + RestoreError.message();
    }
    std::error_code CleanupError;
    fs::remove(Backup, CleanupError);
    fail("publication failed: " + Problem);
  }
  std::error_code CleanupError;
  fs::remove_all(Backup, CleanupError);
  if (CleanupError)
    std::cerr << "tengine: cannot clean previous output: "
              << CleanupError.message() << '\n';
}

Expected<BuildResult>
detail::buildProject(const Project &Project, const BuildOptions &Options,
                     const std::function<Error()> &BeforePublish) {
  return guard([&]() -> Expected<BuildResult> {
    if (Project.CppSources.empty())
      fail("a game project needs C++ sources providing main()");
    const bool Release = Options.Release || Project.Release;
    auto Root = detail::absolute(Options.OutputDirectory, Project.Directory) /
                (Release ? "release" : "development");
    if (within(Project.Directory, Root) ||
        within(Root, Project.AssetDirectory) ||
        within(Root, Project.Directory / "src"))
      fail("output directory must be separate from project sources and assets");

    fs::create_directories(Root);
    validateWorkspace(Root);
    if (!fs::create_directory(Root / ".build-lock"))
      fail("build workspace is locked: " + utf8(Root / ".build-lock"));
    BuildWorkspace Workspace{Root};
    if (fs::exists(Root / "backup"))
      fail("previous output needs recovery or cleanup: " +
           utf8(Root / "backup"));
    fs::remove_all(Root / "staging");
    BuildResult Build;
    Build.Directory = Root / "staging" / "run";
    Build.GeneratedContentDirectory = Root / "staging" / "generated";
    fs::create_directories(Build.Directory);
    fs::create_directories(Build.GeneratedContentDirectory);
#ifdef _WIN32
    Build.Executable = Build.Directory / physical(Project.Name + ".exe");
#else
    Build.Executable = Build.Directory / physical(Project.Name);
#endif
    Build.Descriptor = Build.Directory / "tengine.runtime.toml";
    if (fs::is_directory(Project.AssetDirectory))
      Build.DevelopmentMounts.push_back(
          {vfs::MountKind::Directory, Project.AssetDirectory, {}});
    Build.DevelopmentMounts.push_back(
        {vfs::MountKind::Directory, Build.GeneratedContentDirectory, {}});
    vfs::Options ContentOptions;
    ContentOptions.Mounts = Build.DevelopmentMounts;
    auto Content = take(vfs::FileSystem::create(ContentOptions));
    std::set<std::string> Outputs;
    std::set<fs::path> AuthoringInputs;
    for (const auto &Source : Project.CppSources)
      AuthoringInputs.insert(sourceIdentity(Source));
    for (const auto &Source : Project.Shaders) {
      AuthoringInputs.insert(sourceIdentity(Source.Vertex));
      AuthoringInputs.insert(sourceIdentity(Source.Fragment));
    }
    for (const auto &Map : Project.Maps)
      AuthoringInputs.insert(sourceIdentity(Map.Source));
    std::vector<ContentEntry> Entries;
    auto Generated = [&](const vfs::Path &Path, vfs::ResourceType Type) {
      if (Path.empty() || !Outputs.insert(Path.string()).second)
        fail("duplicate generated resource: " + Path.string());
      if (fs::exists(Project.AssetDirectory / physical(Path.string())))
        fail("generated resource collides with authored asset: " +
             Path.string());
      auto File = Build.GeneratedContentDirectory / physical(Path.string());
      Entries.push_back({Path, Type, File});
      return File;
    };
    for (const auto &Story : Project.Stories)
      for (const auto &Source :
           take(discoverStorySources(Story.SourceDirectory)))
        AuthoringInputs.insert(sourceIdentity(Source.Path));
    Arguments Validation;
    Validation.ShaderCompiler = Options.ShaderCompiler;
    auto Compiled =
        validateContent(Project, Validation, Build.GeneratedContentDirectory);
    printDiagnostics(Compiled.Diagnostics, false);
    if (!Compiled.valid())
      fail("content validation failed");
    for (const auto &Shader : Project.Shaders) {
      Generated(Shader.VertexOutput, vfs::ResourceType::Shader);
      Generated(Shader.FragmentOutput, vfs::ResourceType::Shader);
    }
    for (const auto &Story : Project.Stories)
      Generated(Story.ProgramPath, vfs::ResourceType::Story);
    for (const auto &Map : Project.Maps) {
      const auto Output =
          Generated(Map.SceneResource, vfs::ResourceType::Scene);
      Build.Maps.push_back({Map.SceneID, Map.SceneResource, Output});
    }

    // Compile game code after its generated content has been produced.
    CppCompileOptions Cpp;
    Cpp.Compiler = Options.CppCompiler;
    Cpp.WorkingDirectory = Project.Directory;
    Cpp.Sources = Project.CppSources;
    Cpp.IncludeDirectories = {Project.Directory, Project.Directory / "src"};
    Cpp.OutputFile = Root / "build" / "bin" / Build.Executable.filename();
    Cpp.BuildDirectory = Root / "build";
    Cpp.Release = Release;
    auto CppResult = take(compileCpp(Cpp));
    std::cout << CppResult.Process.Output;
    if (CppResult.Process.ExitCode)
      fail("C++ compilation failed with exit code " +
           std::to_string(CppResult.Process.ExitCode));
    if (!fs::is_regular_file(Cpp.OutputFile))
      fail("compiler did not produce the expected executable");
    detail::copy(Cpp.OutputFile, Build.Executable);
    if (Release) {
      if (fs::is_directory(Project.AssetDirectory)) {
        fs::recursive_directory_iterator I(Project.AssetDirectory);
        fs::recursive_directory_iterator End;
        for (; I != End; ++I) {
          if (I->is_symlink()) {
            I.disable_recursion_pending();
            continue;
          }
          if (!I->is_regular_file() ||
              authoringFile(I->path(), AuthoringInputs))
            continue;
          auto Logical = take(vfs::Path::parse(
              utf8(fs::relative(I->path(), Project.AssetDirectory))));
          Entries.push_back({Logical, resourceType(I->path()), I->path()});
        }
      }
      PackageOptions Package;
      Package.OutputDirectory = Build.Directory;
      Package.Executable = Build.Executable;
      Package.Content = Entries;
      Package.RuntimeLibraries = std::move(CppResult.RuntimeLibraries);
      Package.LicenseFiles = std::move(CppResult.LicenseFiles);
      require(package(Project, Package));
      Build.ContentPackages.push_back(Build.Directory / "content.tpkg");
    } else {
      for (const auto &Library : CppResult.RuntimeLibraries)
        fs::copy(Library, Build.Directory / Library.filename(),
                 fs::copy_options::overwrite_existing |
                     fs::copy_options::copy_symlinks);
      const auto Mounts = publishedPaths(Build, Root).DevelopmentMounts;
      require(writeDescriptor(Project, Build.Directory, Mounts, false,
                              Root / "run"));
    }

    auto Published = publishedPaths(std::move(Build), Root);
    if (BeforePublish)
      require(BeforePublish());
    publishBuild(Root);
    return Published;
  });
}

Expected<BuildResult> build(const Project &Project,
                            const BuildOptions &Options) {
  return buildProject(Project, Options, {});
}

ProcessOptions detail::launchOptions(const BuildResult &Build,
                                     const LaunchOptions &Options) {
  ProcessOptions ProcessOptions{
      Build.Executable, {}, Build.Directory, [](const std::string &Text) {
        std::cout << Text << std::flush;
      }};
  if (!Build.Descriptor.empty())
    ProcessOptions.Arguments = {"--engine-descriptor", utf8(Build.Descriptor)};
  if (Options.Fullscreen)
    ProcessOptions.Arguments.push_back(*Options.Fullscreen ? "--fullscreen"
                                                           : "--windowed");
  return ProcessOptions;
}

Expected<int> launch(const BuildResult &Build, const LaunchOptions &Options) {
  auto ProcessResult = runProcess(launchOptions(Build, Options));
  if (!ProcessResult)
    return ProcessResult.takeError();
  return ProcessResult->ExitCode;
}

int run(int Argc, const char *const *Argv) {
  struct Interrupts {
    Interrupts() { installInterruptHandler(); }

    ~Interrupts() { removeInterruptHandler(); }
  } Interrupts;

  bool JSON = false;
  for (int I = 1; I < Argc; ++I)
    if (Argv && Argv[I] && std::string_view(Argv[I]) == "--json")
      JSON = true;
  auto Report = [&](const std::string &Message) {
    if (JSON)
      printDiagnostics(std::array{Diagnostic{"error", {}, 0, 0, Message}},
                       true);
    else
      std::cerr << Message << '\n';
  };
  try {
    auto Parsed = parseArguments(Argc, Argv);
    if (!Parsed) {
      Report(Parsed.takeError().toString());
      return 2;
    }
    return executeCommand(std::move(*Parsed));
  } catch (const Failure &Exception) {
    Report(Exception.Value.toString());
  } catch (const std::exception &Exception) {
    Report("tengine: " + std::string(Exception.what()));
  }
  return interrupted() ? 130 : 1;
}
} // namespace tengine::cli

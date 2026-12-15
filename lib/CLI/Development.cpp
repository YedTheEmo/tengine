#include "Development.h"

#include "CLIConfig.h"
#include "tengine/Assets/AssetManager.h"

#include <atomic>
#include <iostream>
#ifdef _WIN32
#include <io.h>
#else
#include <unistd.h>
#endif

namespace tengine::cli::detail {
bool terminalAttached() {
#ifdef _WIN32
  return _isatty(_fileno(stdin)) && _isatty(_fileno(stdout));
#else
  return isatty(STDIN_FILENO) && isatty(STDOUT_FILENO);
#endif
}

fs::path resolveProjectRoot(const Arguments &Args) {
  auto Directory = detail::absolute(Args.ProjectDirectory);
  if (Args.ExplicitProject) {
    if (!fs::is_regular_file(Directory / "game.toml"))
      fail("selected project has no game.toml: " + utf8(Directory));
    return Directory;
  }
  while (!Directory.empty()) {
    if (fs::is_regular_file(Directory / "game.toml"))
      return Directory;
    const auto Parent = Directory.parent_path();
    if (Parent == Directory)
      break;
    Directory = Parent;
  }
  fail("no project found; use --project DIR or project new DIRECTORY");
}

ToolSettings loadToolSettings(const Arguments &Args) {
  ToolSettings Settings;
  if (Args.ConfigurationFile.empty()) {
    auto Directory =
        platform::storage::preferencesDirectory({"TEngine", "Tools"});
    if (!Directory) {
      Settings.Warning = Directory.takeError().toString();
      return Settings;
    }
    Settings.File = *Directory / "cli.toml";
  } else {
    Settings.File = detail::absolute(Args.ConfigurationFile);
    Settings.ConfigurationOverride = Settings.File;
  }
  if (!fs::exists(Settings.File)) {
    if (!Args.ConfigurationFile.empty())
      fail("configuration file does not exist: " + utf8(Settings.File));
    return Settings;
  }
  const auto Root = toml::parse(readText(Settings.File), utf8(Settings.File));
  Parser::keys(Root, {"editor", "tools"});
  if (const auto *Editor = Parser::table(Root, "editor")) {
    Parser::keys(*Editor, {"program", "arguments"});
    Settings.Editor =
        physical(Parser::text(*Editor, "program", utf8(Settings.Editor)));
    if (Settings.Editor.has_parent_path() && !Settings.Editor.is_absolute())
      Settings.Editor =
          detail::absolute(Settings.Editor, Settings.File.parent_path());
    if (Editor->contains("arguments"))
      Settings.EditorArguments = Parser::strings(*Editor, "arguments");
    if (std::none_of(Settings.EditorArguments.begin(),
                     Settings.EditorArguments.end(), [](const auto &Argument) {
                       return Argument.find("{file}") != std::string::npos;
                     }))
      fail("editor.arguments must contain {file}");
  }
  if (const auto *Tools = Parser::table(Root, "tools")) {
    Parser::keys(*Tools, {"slangc"});
    Settings.ShaderCompiler = physical(Parser::text(*Tools, "slangc"));
    if (Settings.ShaderCompiler.has_parent_path() &&
        !Settings.ShaderCompiler.is_absolute())
      Settings.ShaderCompiler = detail::absolute(Settings.ShaderCompiler,
                                                 Settings.File.parent_path());
  }
  return Settings;
}

std::string jsonString(std::string_view Text) {
  std::string Result = "\"";
  constexpr char Hex[] = "0123456789abcdef";
  for (unsigned char Character : Text) {
    if (Character == '"' || Character == '\\') {
      Result += '\\';
      Result += static_cast<char>(Character);
    } else if (Character < 32) {
      Result += "\\u00";
      Result += Hex[Character >> 4];
      Result += Hex[Character & 15];
    } else
      Result += static_cast<char>(Character);
  }
  return Result + '"';
}

void printDiagnostics(std::span<const Diagnostic> Diagnostics, bool JSON) {
  if (JSON)
    std::cout << "[";
  bool First = true;
  for (const auto &Entry : Diagnostics) {
    if (JSON) {
      if (!First)
        std::cout << ',';
      std::cout << "{\"severity\":" << jsonString(Entry.Severity)
                << ",\"path\":" << jsonString(Entry.Path)
                << ",\"line\":" << Entry.Line << ",\"column\":" << Entry.Column
                << ",\"message\":" << jsonString(Entry.Message) << '}';
    } else {
      auto &Output = Entry.Severity == "error" ? std::cerr : std::cout;
      if (!Entry.Path.empty())
        Output << Entry.Path << ':' << Entry.Line << ':' << Entry.Column
               << ": ";
      Output << Entry.Severity << ": " << Entry.Message << '\n';
    }
    First = false;
  }
  if (JSON)
    std::cout << "]\n";
}

bool ContentBuild::valid() const {
  return std::none_of(
      Diagnostics.begin(), Diagnostics.end(),
      [](const auto &Entry) { return Entry.Severity == "error"; });
}

ContentBuild validateContent(const Project &Project, const Arguments &Args,
                             const fs::path &Generated) {
  ContentBuild Result;

  struct Scratch {
    fs::path Directory;

    ~Scratch() {
      if (!Directory.empty()) {
        std::error_code CleanupError;
        fs::remove_all(Directory, CleanupError);
      }
    }
  } Scratch;

  auto Operation = guard([&]() -> Error {
    fs::path Output = Generated;
    if (Output.empty()) {
      static std::atomic<uint64_t> Serial{0};
      for (unsigned I = 0; I < 128; ++I) {
        const auto Candidate =
            fs::temp_directory_path() /
            ("tengine-validation-" +
             std::to_string(
                 std::chrono::steady_clock::now().time_since_epoch().count()) +
             "-" + std::to_string(++Serial));
        if (fs::create_directory(Candidate)) {
          Scratch.Directory = Candidate;
          Output = Candidate;
          break;
        }
      }
      if (Output.empty())
        fail("cannot allocate validation workspace");
    }
    fs::create_directories(Output);
    vfs::Options Mounts;
    Mounts.Mounts.clear();
    if (fs::is_directory(Project.AssetDirectory))
      Mounts.Mounts.push_back(
          {vfs::MountKind::Directory, Project.AssetDirectory, {}});
    Mounts.Mounts.push_back({vfs::MountKind::Directory, Output, {}});
    auto Content = take(vfs::FileSystem::create(Mounts));
    auto Assets = take(assets::AssetManager::create(*Content));
    for (const auto &Source : Project.Shaders) {
      auto Compiled = compileShader(Source, {Args.ShaderCompiler});
      if (!Compiled) {
        Result.Diagnostics.push_back({"error", utf8(Source.Vertex), 0, 0,
                                      Compiled.takeError().toString()});
        continue;
      }
      require(writeProgram(*Compiled,
                           Output / physical(Source.VertexOutput.string()),
                           Output / physical(Source.FragmentOutput.string())));
      if (!Compiled->Diagnostics.empty())
        Result.Diagnostics.push_back(
            {"info", utf8(Source.Vertex), 0, 0, Compiled->Diagnostics});
    }
    for (const auto &Story : Project.Stories) {
      if (!Args.MapID.empty() ||
          (!Args.StoryID.empty() && Args.StoryID != Story.StoryID))
        continue;
      auto Sources = discoverStorySources(Story.SourceDirectory);
      if (!Sources) {
        Result.Diagnostics.push_back({"error", utf8(Story.SourceDirectory), 0,
                                      0, Sources.takeError().toString()});
        continue;
      }
      auto Compiled =
          compileStory(*Sources, take(makeStoryCompileOptions(Project, Story)));
      for (const auto &Entry : Compiled.Diagnostics)
        Result.Diagnostics.push_back(
            {Entry.Severity == DiagnosticSeverity::Error ? "error" : "warning",
             Entry.Source.Path, Entry.Source.Line, Entry.Source.Column,
             Entry.Message});
      if (!Compiled.Output)
        continue;
      require(writeStory(*Compiled.Output,
                         Output / physical(Story.ProgramPath.string())));
      for (const auto &Node : Compiled.Output->Program.Nodes) {
        auto Scope = take(Assets->createScope());
        auto Loaded = guard([&]() -> Error {
          require(Scope.enqueue(Node.Resources));
          while (!Scope.ready())
            take(Scope.preloadNext());
          return Error::success();
        });
        if (Loaded)
          Result.Diagnostics.push_back({"error", Story.StoryID + "/" + Node.ID,
                                        0, 0, Loaded.toString()});
      }
      if (!Args.StoryID.empty())
        Result.Stories.push_back(std::move(*Compiled.Output));
    }
    for (const auto &Map : Project.Maps) {
      if (!Args.StoryID.empty() ||
          (!Args.MapID.empty() && Args.MapID != Map.SceneID))
        continue;
      auto Source = readHexMapSource(Map.Source);
      if (!Source) {
        Result.Diagnostics.push_back(
            {"error", utf8(Map.Source), 0, 0, Source.takeError().toString()});
        continue;
      }
      auto Compiled =
          compileHexMap(*Source, *Content, {Map.SceneID, Map.SceneResource});
      for (const auto &Entry : Compiled.Diagnostics)
        Result.Diagnostics.push_back(
            {Entry.Severity == HexMapDiagnosticSeverity::Error ? "error"
                                                               : "warning",
             utf8(Entry.Source), Entry.Line, Entry.Column, Entry.Message});
      if (Compiled.Output) {
        require(writeHexMap(*Compiled.Output,
                            Output / physical(Map.SceneResource.string())));
      }
    }
    if (!Args.MapID.empty())
      findMap(Project, Args.MapID);
    if (!Args.StoryID.empty())
      findStory(Project, Args.StoryID);
    return Error::success();
  });
  if (Operation)
    Result.Diagnostics.push_back({"error", {}, 0, 0, Operation.toString()});
  return Result;
}

const MapProject &findMap(const Project &Project, const std::string &ID) {
  for (const auto &Map : Project.Maps)
    if (Map.SceneID == ID)
      return Map;
  fail("unknown map: " + ID);
}

const StoryProject &findStory(const Project &Project, const std::string &ID) {
  for (const auto &Story : Project.Stories)
    if (Story.StoryID == ID)
      return Story;
  fail("unknown story: " + ID);
}

Error openEditor(const ToolSettings &Settings, const fs::path &File) {
  return guard([&]() -> Error {
    const auto Configuration =
        Settings.File.empty()
            ? std::string("a TOML file selected with --config FILE")
            : utf8(Settings.File);
    const auto Guidance =
        "Install the editor or set [editor] program in " + Configuration + ".";
    if (Settings.Editor.empty())
      fail("No editor configured. " + Guidance);
    ProcessOptions Editor;
    Editor.Program = Settings.Editor;
    Editor.WorkingDirectory = File.parent_path();
    Editor.IO = ProcessIO::Inherit;
    for (auto Argument : Settings.EditorArguments) {
      size_t Position = 0;
      while (true) {
        Position = Argument.find("{file}", Position);
        if (Position == std::string::npos)
          break;
        const auto Filename = utf8(detail::absolute(File));
        Argument.replace(Position, 6, Filename);
        Position += Filename.size();
      }
      Editor.Arguments.push_back(std::move(Argument));
    }
    auto Result = runProcess(Editor);
    if (!Result)
      return makeError("Cannot start editor '" + utf8(Settings.Editor) + "'. " +
                       Guidance + " " + Result.takeError().toString());
    if (Result->ExitCode)
      fail("Editor '" + utf8(Settings.Editor) + "' exited with code " +
           std::to_string(Result->ExitCode) + ". " + Guidance);
    return Error::success();
  });
}

static int doctor(const Arguments &Args, const ToolSettings &Settings) {
  std::vector<Diagnostic> Diagnostics{
      {Settings.Warning.empty() ? "info" : "warning", utf8(Settings.File), 0, 0,
       !Settings.Warning.empty()   ? Settings.Warning
       : fs::exists(Settings.File) ? "tool configuration"
                                   : "tool configuration not created"}};
  auto Compiler = findCppCompiler(Args.CppCompiler);
  Diagnostics.push_back({Compiler ? "info" : "error",
                         {},
                         0,
                         0,
                         Compiler ? "C++ compiler: " + utf8(*Compiler)
                                  : Compiler.takeError().toString()});
  Diagnostics.push_back(
      {fs::is_regular_file(enginePackage() / "TEngineConfig.cmake") ? "info"
                                                                    : "error",
       utf8(enginePackage()), 0, 0, "engine SDK"});
  Diagnostics.push_back(
      {fs::is_regular_file(physical(TENGINE_CMAKE)) ? "info" : "error",
       TENGINE_CMAKE, 0, 0, "CMake"});
  auto ShaderCompiler = findShaderCompiler(Args.ShaderCompiler);
  Diagnostics.push_back({ShaderCompiler ? "info" : "warning",
                         {},
                         0,
                         0,
                         ShaderCompiler
                             ? "Slang compiler: " + utf8(*ShaderCompiler)
                             : ShaderCompiler.takeError().toString()});
  auto ProjectRoot =
      guard([&]() -> Expected<fs::path> { return resolveProjectRoot(Args); });
  if (ProjectRoot) {
    auto Project = discoverProject(*ProjectRoot);
    Diagnostics.push_back({Project ? "info" : "error", utf8(*ProjectRoot), 0, 0,
                           Project ? "project configuration valid"
                                   : Project.takeError().toString()});
  } else
    Diagnostics.push_back({Args.ExplicitProject ? "error" : "info",
                           {},
                           0,
                           0,
                           Args.ExplicitProject
                               ? ProjectRoot.takeError().toString()
                               : "no project selected"});
  printDiagnostics(Diagnostics, Args.JSON);
  return std::any_of(
             Diagnostics.begin(), Diagnostics.end(),
             [](const auto &Entry) { return Entry.Severity == "error"; })
             ? 1
             : 0;
}

int executeCommand(Arguments Args) {
  if (Args.Action == Command::Help) {
    std::cout << usage(Args.Subject);
    return 0;
  }
  if (Args.Action == Command::Dashboard && !terminalAttached()) {
    std::cout << usage();
    return 0;
  }
  const auto Settings = loadToolSettings(Args);
  if (Args.ShaderCompiler.empty())
    Args.ShaderCompiler = Settings.ShaderCompiler;
  if (Args.Action == Command::Doctor)
    return doctor(Args, Settings);
  if (Args.Action == Command::ProjectNew) {
    require(createProject(physical(Args.Subject)));
    return 0;
  }
  if (Args.Action == Command::PackageInspect)
    return inspectPackage(Args);
  if (Args.Action == Command::SaveInspect)
    return inspectSave(Args);
  if (Args.Action == Command::Dashboard)
    return dashboard(Args, Settings);

  Args.ProjectDirectory = resolveProjectRoot(Args);
  Args.ExplicitProject = true;
  const auto Project = take(discoverProject(Args.ProjectDirectory));
  switch (Args.Action) {
  case Command::Build:
  case Command::Run: {
    auto Build = take(build(Project, {Args.OutputDirectory, Args.CppCompiler,
                                      Args.ShaderCompiler, Args.Release}));
    std::cout << "tengine: built " << utf8(Build.Executable) << '\n';
    if (Args.Action == Command::Build)
      return 0;
    if (Args.Watch)
      return watchProject(Args, Project, std::move(Build));
    return take(launch(Build, {Args.Fullscreen}));
  }
  case Command::ProjectInspect:
    return inspectProject(Project, Args);
  case Command::Validate: {
    const auto Content = validateContent(Project, Args);
    printDiagnostics(Content.Diagnostics, Args.JSON);
    if (!Args.JSON && Content.valid())
      std::cout
          << "tengine: content valid; C++ action implementations were not checked\n";
    return Content.valid() ? 0 : 1;
  }
  case Command::MapNew:
    require(createMap(Project, Args.Subject));
    return 0;
  case Command::MapEdit:
    return editMap(Project, Args.Subject, Settings);
  case Command::StoryEdit:
    return editStory(Project, Args.Subject, Settings);
  case Command::StoryPreview:
    return previewStory(Project, Args.Subject, Settings);
  case Command::MapPreview:
  case Command::AssetPreview:
    return previewGraphics(Project, Args);
  case Command::AssetInspect:
    return inspectAsset(Project, Args);
  case Command::Clean: {
    const auto Output =
        detail::absolute(Args.OutputDirectory, Project.Directory);
    const auto Root =
        Output /
        ((Args.Release || Project.Release) ? "release" : "development");
    if (within(Project.Directory, Output) ||
        within(Output, Project.AssetDirectory) ||
        within(Output, Project.Directory / "src"))
      fail("clean output overlaps project sources");
    if (fs::exists(Root / ".build-lock"))
      fail("build workspace is locked");
    std::vector<fs::path> Targets;
    for (const auto *Name : {"build", "staging", "generated", "run"}) {
      if (!Args.All && std::string_view(Name) != "build" &&
          std::string_view(Name) != "staging")
        continue;
      const auto Target = Root / Name;
      if (fs::is_symlink(Target) || !within(Target, Root))
        fail("clean target escapes output workspace");
      if (fs::is_directory(Target)) {
        const fs::recursive_directory_iterator End;
        for (fs::recursive_directory_iterator Iterator(Target); Iterator != End;
             ++Iterator) {
          if (Iterator->is_symlink()) {
            Iterator.disable_recursion_pending();
            continue;
          }
          if (Iterator->is_regular_file() &&
              Iterator->path().extension() == ".sav")
            fail("output contains save files; move them before cleaning: " +
                 utf8(Iterator->path()));
        }
      }
      Targets.push_back(Target);
    }
    for (const auto &Target : Targets)
      fs::remove_all(Target);
    std::cout << "tengine: cleaned " << utf8(Root) << '\n';
    return 0;
  }
  default:
    fail("unsupported command");
  }
}
} // namespace tengine::cli::detail

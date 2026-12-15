#include "tengine/CLI/Arguments.h"

#include <map>
#include <vector>

namespace tengine::cli {
std::string usage(const std::string &Topic) {
  const std::string Global =
      "Global options: --project DIR, --config FILE, --json, --help/-h\n";
  if (Topic == "map")
    return "usage: tengine map new|preview ID [global options]\n       tengine map edit [ID] [global options]\n" +
           Global;
  if (Topic == "story")
    return "usage: tengine story edit [ID] [global options]\n"
           "       tengine story preview ID [global options]\n" +
           Global;
  if (Topic == "project")
    return "usage: tengine project new DIRECTORY\n"
           "       tengine project inspect [global options]\n" +
           Global;
  if (Topic == "asset" || Topic == "package" || Topic == "save")
    return "usage: tengine " + Topic + " inspect PATH [global options]\n" +
           (Topic == "asset"
                ? "       tengine asset preview PATH [global options]\n"
                : "") +
           Global;
  if (Topic == "validate")
    return "usage: tengine validate [--map ID | --story ID] [--slangc PATH]\n" +
           Global;
  if (Topic == "clean")
    return "usage: tengine clean [--all] [--release] [--output DIR]\n" + Global;
  if (Topic == "doctor")
    return "usage: tengine doctor [global options]\n" + Global;
  if (Topic == "build" || Topic == "run")
    return "usage: tengine " + Topic +
           " [project] [options]\n"
           "  --output DIR               output root (default: output)\n"
           "  --release                  optimized packaged build\n"
           "  --cpp-compiler PATH        engine-compatible C++ compiler\n"
           "  --slangc PATH              Slang compiler\n"
           "  --fullscreen, --windowed   startup display override\n"
           "  --watch                    run: rebuild and restart after success\n" +
           Global;
  return "usage: tengine [command] [options]\n"
         "  project new|inspect        create or inspect a project\n"
         "  map new|edit|preview       create, edit, or preview a map\n"
         "  story edit|preview         edit or preview a story\n"
         "  asset inspect|preview     inspect or preview an asset\n"
         "  package inspect           inspect a content package\n"
         "  save inspect              inspect a save checkpoint\n"
         "  validate                  validate content without compiling game C++\n"
         "  doctor                    diagnose the toolchain\n"
         "  clean                     remove intermediates (--all: all output)\n"
         "  build, run                build or build and launch the game\n"
         "  help [command]            command-specific help\n"
         "No command: project dashboard in a terminal, help otherwise.\n" +
         Global;
}

Expected<Arguments> parseArguments(int Argc, const char *const *Argv) {
  Arguments Result;
  std::vector<std::string> Words;
  bool Help = false;
  bool PositionalOnly = false;
  for (int I = 1; I < Argc; ++I) {
    if (!Argv || !Argv[I])
      return makeError("tengine: invalid argument array");
    std::string Word = Argv[I];
    if (Word == "--" && !PositionalOnly) {
      PositionalOnly = true;
      continue;
    }
    if (PositionalOnly || !Word.starts_with('-')) {
      Words.push_back(Word);
      continue;
    }
    if (Word == "--help" || Word == "-h")
      Help = true;
    else if (Word == "--build")
      Words.emplace_back("build");
    else if (Word == "--run")
      Words.emplace_back("run");
    else if (Word == "--release")
      Result.Release = true;
    else if (Word == "--watch")
      Result.Watch = true;
    else if (Word == "--all")
      Result.All = true;
    else if (Word == "--json")
      Result.JSON = true;
    else if (Word == "--fullscreen" || Word == "--windowed") {
      const bool Fullscreen = Word == "--fullscreen";
      if (Result.Fullscreen && *Result.Fullscreen != Fullscreen)
        return makeError("tengine: contradictory display options");
      Result.Fullscreen = Fullscreen;
    } else if (Word == "--project" || Word == "--config" ||
               Word == "--output" || Word == "--cpp-compiler" ||
               Word == "--slangc" || Word == "--map" || Word == "--story") {
      ++I;
      if (I >= Argc || !Argv[I] || !*Argv[I])
        return makeError("tengine: missing value for " + Word);
      const std::string Value = Argv[I];
      const auto Path = std::filesystem::path(std::u8string(
          reinterpret_cast<const char8_t *>(Value.data()), Value.size()));
      if (Word == "--project") {
        if (Result.ExplicitProject)
          return makeError("tengine: duplicate project selector");
        Result.ProjectDirectory = Path;
        Result.ExplicitProject = true;
      } else if (Word == "--config")
        Result.ConfigurationFile = Path;
      else if (Word == "--output")
        Result.OutputDirectory = Path;
      else if (Word == "--cpp-compiler")
        Result.CppCompiler = Path;
      else if (Word == "--slangc")
        Result.ShaderCompiler = Path;
      else if (Word == "--map")
        Result.MapID = Value;
      else if (Word == "--story")
        Result.StoryID = Value;
    } else
      return makeError("tengine: unknown option: " + Word);
  }
  if (Help || (!Words.empty() && Words.front() == "help")) {
    Result.Action = Command::Help;
    if (!Words.empty())
      Result.Subject = Words.front() == "help"
                           ? (Words.size() > 1 ? Words[1] : "")
                           : Words.front();
    return Result;
  }
  if (Words.empty() && Result.Watch)
    Result.Action = Command::Run;
  if (Words.empty()) {
    if (Result.All || Result.JSON || !Result.MapID.empty() ||
        !Result.StoryID.empty())
      return makeError("tengine: option requires a command; use --help");
    return Result;
  }

  static const std::map<std::string, Command> Commands{
      {"build", Command::Build},
      {"run", Command::Run},
      {"doctor", Command::Doctor},
      {"validate", Command::Validate},
      {"clean", Command::Clean},
      {"project new", Command::ProjectNew},
      {"project inspect", Command::ProjectInspect},
      {"map new", Command::MapNew},
      {"map edit", Command::MapEdit},
      {"map preview", Command::MapPreview},
      {"story edit", Command::StoryEdit},
      {"story preview", Command::StoryPreview},
      {"asset inspect", Command::AssetInspect},
      {"asset preview", Command::AssetPreview},
      {"package inspect", Command::PackageInspect},
      {"save inspect", Command::SaveInspect}};
  size_t Consumed = 0;
  for (size_t Count = std::min<size_t>(3, Words.size()); Count > 0; --Count) {
    std::string Name;
    for (size_t I = 0; I < Count; ++I) {
      if (I)
        Name += ' ';
      Name += Words[I];
    }
    const auto Found = Commands.find(Name);
    if (Found != Commands.end()) {
      Result.Action = Found->second;
      Consumed = Count;
      break;
    }
  }
  if (!Consumed) {
    if (Words.size() == 1 &&
        (Words.front() == "project" || Words.front() == "map" ||
         Words.front() == "story" || Words.front() == "asset" ||
         Words.front() == "package" || Words.front() == "save")) {
      Result.Action = Command::Help;
      Result.Subject = Words.front();
      return Result;
    }
    if (Words.size() != 1)
      return makeError("tengine: unknown command: " + Words.front());
    if (!std::filesystem::is_directory(std::filesystem::u8path(Words.front())))
      return makeError("tengine: unknown command: " + Words.front());
    Result.Action = Command::Run;
  }
  const auto Remaining = Words.size() - Consumed;
  if (Result.Action == Command::Build || Result.Action == Command::Run) {
    if (Remaining > 1 || (Remaining && Result.ExplicitProject))
      return makeError("tengine: conflicting project selectors");
    if (Remaining) {
      Result.ProjectDirectory = std::filesystem::u8path(Words[Consumed]);
      Result.ExplicitProject = true;
    }
  } else {
    const bool SubjectRequired = Result.Action == Command::ProjectNew ||
                                 Result.Action == Command::MapNew ||
                                 Result.Action == Command::MapPreview ||
                                 Result.Action == Command::StoryPreview ||
                                 Result.Action == Command::AssetInspect ||
                                 Result.Action == Command::AssetPreview ||
                                 Result.Action == Command::PackageInspect ||
                                 Result.Action == Command::SaveInspect;
    const size_t Expected = SubjectRequired ? 1 : 0;
    if (Remaining != Expected && !((Result.Action == Command::MapEdit ||
                                    Result.Action == Command::StoryEdit) &&
                                   Remaining == 1))
      return makeError(
          "tengine: wrong number of arguments; use command --help");
    if (Remaining)
      Result.Subject = Words[Consumed];
  }
  if (Result.Watch && Result.Action != Command::Run)
    return makeError("tengine: --watch requires run");
  if (Result.All && Result.Action != Command::Clean)
    return makeError("tengine: --all requires clean");
  if (!Result.MapID.empty() && !Result.StoryID.empty())
    return makeError("tengine: select either --map or --story");
  if ((!Result.MapID.empty() || !Result.StoryID.empty()) &&
      Result.Action != Command::Validate)
    return makeError("tengine: --map and --story require validate");
  if (Result.JSON && Result.Action != Command::Validate &&
      Result.Action != Command::Doctor &&
      Result.Action != Command::ProjectInspect &&
      Result.Action != Command::AssetInspect &&
      Result.Action != Command::PackageInspect &&
      Result.Action != Command::SaveInspect)
    return makeError(
        "tengine: --json is supported by validation, inspection, and doctor");
  return Result;
}
} // namespace tengine::cli

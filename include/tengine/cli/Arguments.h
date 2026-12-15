//==----------------- Arguments.h - Command-line arguments -----------------==//
//
// Parse command-line arguments and provide usage text.
//
//==------------------------------------------------------------------------==//

#ifndef TENGINE_CLI_ARGUMENTS_H
#define TENGINE_CLI_ARGUMENTS_H

#include "tengine/Support/Error.h"

#include <filesystem>
#include <optional>
#include <string>

namespace tengine::cli {
enum class Command {
  Dashboard,
  Build,
  Run,
  Help,
  ProjectNew,
  ProjectInspect,
  Validate,
  Doctor,
  Clean,
  MapNew,
  MapEdit,
  MapPreview,
  StoryEdit,
  StoryPreview,
  AssetInspect,
  AssetPreview,
  PackageInspect,
  SaveInspect
};

struct Arguments {
  Command Action = Command::Dashboard;
  std::filesystem::path ProjectDirectory = ".";
  std::filesystem::path ConfigurationFile;
  std::string Subject;
  bool ExplicitProject = false;
  bool All = false;
  bool JSON = false;
  std::string MapID;
  std::string StoryID;
  std::filesystem::path OutputDirectory = "output";
  std::filesystem::path ShaderCompiler;
  std::filesystem::path CppCompiler;
  bool Release = false;
  std::optional<bool> Fullscreen;
  bool Watch = false;
};

Expected<Arguments> parseArguments(int Argc, const char *const *Argv);
std::string usage(const std::string &Topic = {});
} // namespace tengine::cli

#endif // TENGINE_CLI_ARGUMENTS_H

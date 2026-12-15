#ifndef TENGINE_LIB_CLI_DEVELOPMENT_H
#define TENGINE_LIB_CLI_DEVELOPMENT_H

#include "CLIInternal.h"

namespace tengine::cli::detail {
struct ToolSettings {
  fs::path File;
  fs::path ConfigurationOverride;
  fs::path Editor = "nvim";
  std::vector<std::string> EditorArguments{"{file}"};
  fs::path ShaderCompiler;
  std::string Warning;
};

struct Diagnostic {
  std::string Severity;
  std::string Path;
  uint32_t Line = 0;
  uint32_t Column = 0;
  std::string Message;
};

struct ContentBuild {
  std::vector<Diagnostic> Diagnostics;
  std::vector<CompiledStory> Stories;
  bool valid() const;
};

bool terminalAttached();
fs::path resolveProjectRoot(const Arguments &Args);
ToolSettings loadToolSettings(const Arguments &Args);
ContentBuild validateContent(const Project &Project, const Arguments &Args,
                             const fs::path &Generated = {});
void printDiagnostics(std::span<const Diagnostic> Diagnostics, bool JSON);
std::string jsonString(std::string_view Text);
std::string tomlText(const toml::table &Table);
Error saveSource(const fs::path &Path, const toml::table &Table);
Error createProject(const fs::path &Destination);
Error createMap(const Project &Project, const std::string &ID);
Error createStory(const Project &Project, const std::string &ID,
                  const std::string &SceneID = {});
const MapProject &findMap(const Project &Project, const std::string &ID);
const StoryProject &findStory(const Project &Project, const std::string &ID);
int executeCommand(Arguments Args);
int dashboard(Arguments Args, const ToolSettings &Settings);
int editMap(const Project &Project, const std::string &ID,
            const ToolSettings &Settings);
int editStory(const Project &Project, const std::string &ID,
              const ToolSettings &Settings);
int previewStory(const Project &Project, const std::string &ID,
                 const ToolSettings &Settings);
int previewGraphics(const Project &Project, const Arguments &Args);
int inspectAsset(const Project &Project, const Arguments &Args);
int inspectProject(const Project &Project, const Arguments &Args);
int inspectPackage(const Arguments &Args);
int inspectSave(const Arguments &Args);
Error openEditor(const ToolSettings &Settings, const fs::path &File);
Expected<std::unique_ptr<Process>> startPreview(const Arguments &Args);
} // namespace tengine::cli::detail

#endif // TENGINE_LIB_CLI_DEVELOPMENT_H

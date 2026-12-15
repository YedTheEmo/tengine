//==----------------- StoryCompiler.h - Story compilation ------------------==//
//
// Compile authored story nodes into a validated story program.
//
//==------------------------------------------------------------------------==//

#ifndef TENGINE_CLI_COMPILER_STORYCOMPILER_H
#define TENGINE_CLI_COMPILER_STORYCOMPILER_H

#include "tengine/CLI/Project/Project.h"
#include "tengine/Story/StoryRuntime.h"

#include <cstddef>
#include <filesystem>
#include <optional>
#include <span>
#include <string>
#include <vector>

namespace tengine::cli {
enum class DiagnosticSeverity { Warning, Error };

struct StoryDiagnostic {
  DiagnosticSeverity Severity = DiagnosticSeverity::Error;
  story::SourceLocation Source;
  std::string Message;
};

struct StorySource {
  std::filesystem::path Path;
  std::string Text;
};

struct StoryCompileOptions {
  std::string StoryID;
  std::string StartNodeID;
  persistence::ContentIdentity Content;
  std::vector<std::string> SceneIDs;
  std::vector<std::string> ActionIDs;
  std::vector<story::Chapter> Chapters;
};

Expected<std::vector<story::Chapter>>
parseStoryChapters(const StorySource &Source);

Expected<StoryCompileOptions>
makeStoryCompileOptions(const Project &Project, const StoryProject &Story);

struct CompiledStory {
  story::Program Program;
  std::vector<std::byte> Binary;
};

struct StoryCompilation {
  std::optional<CompiledStory> Output;
  std::vector<StoryDiagnostic> Diagnostics;
};

Expected<std::vector<StorySource>>
discoverStorySources(const std::filesystem::path &Directory);
StoryCompilation compileStory(std::span<const StorySource> Sources,
                              const StoryCompileOptions &Options);
Error writeStory(const CompiledStory &Story,
                 const std::filesystem::path &Output);
} // namespace tengine::cli

#endif // TENGINE_CLI_COMPILER_STORYCOMPILER_H

//==-------------------- Project.h - Project discovery ---------------------==//
//
// Discover game.toml and describe the project's build inputs.
//
//==------------------------------------------------------------------------==//

#ifndef TENGINE_CLI_PROJECT_PROJECT_H
#define TENGINE_CLI_PROJECT_PROJECT_H

#include "tengine/Assets/VFS/VirtualFileSystem.h"
#include "tengine/Persistence/Persistence.h"
#include "tengine/Support/Error.h"

#include <filesystem>
#include <string>
#include <vector>

namespace tengine::cli {
enum class ShaderKind { Quad, Sky, Post };

struct ShaderSource {
  std::filesystem::path Vertex;
  std::filesystem::path Fragment;
  assets::vfs::Path VertexOutput;
  assets::vfs::Path FragmentOutput;
  ShaderKind Kind = ShaderKind::Quad;
};

struct StoryProject {
  std::string StoryID;
  std::string StartNodeID;
  std::filesystem::path SourceDirectory;
  assets::vfs::Path ProgramPath;
  std::vector<std::string> SceneIDs;
  std::vector<std::string> ActionIDs;
};

struct MapProject {
  std::string SceneID;
  std::filesystem::path Source;
  assets::vfs::Path SceneResource;
};

struct Project {
  std::string Name;
  std::filesystem::path Directory;
  std::filesystem::path AssetDirectory;
  std::vector<std::filesystem::path> CppSources;
  std::vector<ShaderSource> Shaders;
  persistence::ContentIdentity Content;
  std::vector<StoryProject> Stories;
  std::vector<MapProject> Maps;
  bool Release = false;
  std::string DefaultStory;
};

Expected<Project> discoverProject(const std::filesystem::path &Directory);
} // namespace tengine::cli

#endif // TENGINE_CLI_PROJECT_PROJECT_H

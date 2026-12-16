#include "CLIInternal.h"

namespace tengine::cli {
namespace fs = std::filesystem;
using namespace detail;

Error detail::validateProjectName(const std::string &Name) {
  if (Name.empty() || Name == "." || Name == ".." || Name.back() == '.' ||
      Name.back() == ' ' ||
      Name.find_first_of("/\\:*?\"<>|") != std::string::npos ||
      std::any_of(Name.begin(), Name.end(), [](unsigned char Character) {
        return Character < 32 || Character == 127;
      }))
    return makeError(
        "tengine: project name must be a valid executable filename");
  return Error::success();
}

Expected<Project> discoverProject(const fs::path &Directory) {
  return guard([&]() -> Expected<Project> {
    Project Project;
    Project.Directory = detail::absolute(Directory);
    if (!fs::is_directory(Project.Directory))
      fail("project directory does not exist");
    Project.Name = utf8(Project.Directory.filename());
    Project.AssetDirectory = Project.Directory / "assets";

    const auto Manifest = Project.Directory / "game.toml";
    toml::table Root;
    if (fs::exists(Manifest))
      Root = toml::parse(readText(Manifest), utf8(Manifest));
    Parser::keys(Root, {"project", "content", "maps", "stories", "shaders"});

    // Use project defaults unless game.toml explicitly supplies source files.
    bool ExplicitSources = false;
    if (auto *ConfigurationTable = Parser::table(Root, "project")) {
      Parser::keys(*ConfigurationTable,
                   {"name", "assets", "sources", "release"});
      Project.Name = Parser::text(*ConfigurationTable, "name", Project.Name);
      Project.AssetDirectory = detail::absolute(
          physical(Parser::text(*ConfigurationTable, "assets", "assets")),
          Project.Directory);
      Project.Release = Parser::boolean(*ConfigurationTable, "release");
      ExplicitSources = ConfigurationTable->contains("sources");
      for (const auto &SourcePath :
           Parser::strings(*ConfigurationTable, "sources"))
        Project.CppSources.push_back(
            detail::absolute(physical(SourcePath), Project.Directory));
    }
    require(validateProjectName(Project.Name));
    if (auto *ConfigurationTable = Parser::table(Root, "content")) {
      Parser::keys(*ConfigurationTable,
                   {"game_id", "version", "default_story"});
      Project.Content = {Parser::text(*ConfigurationTable, "game_id"),
                         Parser::text(*ConfigurationTable, "version")};
      Project.DefaultStory = Parser::text(*ConfigurationTable, "default_story");
    }
    if (!ExplicitSources) {
      auto Add = [&](const fs::path &Path) {
        auto Extension = Path.extension();
        if (Extension == ".cpp" || Extension == ".cc" || Extension == ".cxx")
          Project.CppSources.push_back(Path);
      };
      if (fs::is_directory(Project.Directory / "src")) {
        fs::recursive_directory_iterator I(Project.Directory / "src");
        fs::recursive_directory_iterator End;
        for (; I != End; ++I) {
          if (I->is_directory() &&
              (I->path().filename() == "output" ||
               I->path().filename() == "CMakeFiles" ||
               utf8(I->path().filename()).starts_with('.'))) {
            I.disable_recursion_pending();
            continue;
          }
          if (I->is_symlink()) {
            I.disable_recursion_pending();
            continue;
          }
          if (I->is_regular_file())
            Add(I->path());
        }
      }
      if (Project.CppSources.empty())
        for (const auto &DirectoryEntry :
             fs::directory_iterator(Project.Directory))
          if (DirectoryEntry.is_regular_file())
            Add(DirectoryEntry.path());
    }
    std::sort(Project.CppSources.begin(), Project.CppSources.end());
    if (std::adjacent_find(Project.CppSources.begin(),
                           Project.CppSources.end()) !=
        Project.CppSources.end())
      fail("duplicate C++ source");
    for (const auto &SourcePath : Project.CppSources)
      if (!fs::is_regular_file(SourcePath))
        fail("missing C++ source: " + utf8(SourcePath));
    std::set<std::string> SceneIDs;
    std::set<std::string> StoryIDs;
    std::set<std::string> Outputs;
    auto Output = [&](const assets::vfs::Path &Path) {
      if (Path.empty() || !Outputs.insert(Path.string()).second)
        fail("duplicate or empty generated output: " + Path.string());
      if (fs::exists(Project.AssetDirectory / physical(Path.string())))
        fail("generated resource collides with authored asset: " +
             Path.string());
    };
    Parser::records(Root, "maps", [&](const toml::table &Table) {
      Parser::keys(Table, {"scene_id", "source", "resource"});
      MapProject MapDefinition{
          Parser::text(Table, "scene_id", {}, true),
          detail::absolute(physical(Parser::text(Table, "source", {}, true)),
                           Project.Directory),
          Parser::path(Table, "resource")};
      if (!SceneIDs.insert(MapDefinition.SceneID).second)
        Parser::error(Table, "duplicate scene ID");
      Output(MapDefinition.SceneResource);
      Project.Maps.push_back(std::move(MapDefinition));
    });
    Parser::records(Root, "stories", [&](const toml::table &Table) {
      Parser::keys(Table, {"id", "source_directory", "start_node", "program",
                           "scene_ids", "action_ids"});
      StoryProject StoryDefinition{
          Parser::text(Table, "id", {}, true),
          Parser::text(Table, "start_node", {}, true),
          detail::absolute(
              physical(Parser::text(Table, "source_directory", {}, true)),
              Project.Directory),
          Parser::path(Table, "program"),
          Parser::strings(Table, "scene_ids"),
          Parser::strings(Table, "action_ids")};
      if (!StoryIDs.insert(StoryDefinition.StoryID).second)
        Parser::error(Table, "duplicate story ID");
      Output(StoryDefinition.ProgramPath);
      Project.Stories.push_back(std::move(StoryDefinition));
    });
    if (!Project.Stories.empty() && (Project.Content.GameID.empty() ||
                                     Project.Content.ContentVersion.empty()))
      fail("stories require content.game_id and content.version");
    if (!Project.DefaultStory.empty() &&
        !StoryIDs.contains(Project.DefaultStory))
      fail("default_story is not registered");
    auto AddShader = [&](ShaderSource ShaderDefinition) {
      auto DefaultOutput = [&](const fs::path &Source) {
        if (!within(Source, Project.AssetDirectory))
          fail("shader outside assets requires an explicit output path");
        auto RelativePath = fs::relative(Source, Project.AssetDirectory);
        RelativePath.replace_extension(".spv");
        return take(assets::vfs::Path::parse(utf8(RelativePath)));
      };
      if (ShaderDefinition.VertexOutput.empty())
        ShaderDefinition.VertexOutput = DefaultOutput(ShaderDefinition.Vertex);
      if (ShaderDefinition.FragmentOutput.empty())
        ShaderDefinition.FragmentOutput =
            DefaultOutput(ShaderDefinition.Fragment);
      Output(ShaderDefinition.VertexOutput);
      Output(ShaderDefinition.FragmentOutput);
      Project.Shaders.push_back(std::move(ShaderDefinition));
    };
    Parser::records(Root, "shaders", [&](const toml::table &Table) {
      Parser::keys(Table, {"vertex", "fragment", "vertex_output",
                           "fragment_output", "kind"});
      ShaderSource ShaderDefinition;
      ShaderDefinition.Vertex = detail::absolute(
          physical(Parser::text(Table, "vertex", {}, true)), Project.Directory);
      ShaderDefinition.Fragment =
          detail::absolute(physical(Parser::text(Table, "fragment", {}, true)),
                           Project.Directory);
      if (Table.contains("vertex_output"))
        ShaderDefinition.VertexOutput = Parser::path(Table, "vertex_output");
      if (Table.contains("fragment_output"))
        ShaderDefinition.FragmentOutput =
            Parser::path(Table, "fragment_output");
      const auto Kind = Parser::text(Table, "kind", "quad");
      if (Kind == "quad")
        ShaderDefinition.Kind = ShaderKind::Quad;
      else if (Kind == "sky")
        ShaderDefinition.Kind = ShaderKind::Sky;
      else if (Kind == "post")
        ShaderDefinition.Kind = ShaderKind::Post;
      else
        fail("unsupported shader kind: " + Kind);
      AddShader(std::move(ShaderDefinition));
    });
    if (!Root.contains("shaders") &&
        fs::is_directory(Project.AssetDirectory / "shaders")) {
      std::set<fs::path> Directories;
      for (fs::recursive_directory_iterator
               I(Project.AssetDirectory / "shaders"),
           End;
           I != End; ++I) {
        if (I->is_symlink()) {
          I.disable_recursion_pending();
          continue;
        }
        if (I->is_regular_file() && (I->path().filename() == "vertex.slang" ||
                                     I->path().filename() == "fragment.slang"))
          Directories.insert(I->path().parent_path());
      }
      for (const auto &ShaderDirectory : Directories) {
        if (!fs::is_regular_file(ShaderDirectory / "vertex.slang") ||
            !fs::is_regular_file(ShaderDirectory / "fragment.slang"))
          fail("incomplete shader pair in " + utf8(ShaderDirectory));
        AddShader({ShaderDirectory / "vertex.slang",
                   ShaderDirectory / "fragment.slang",
                   {},
                   {}});
      }
    }
    return Project;
  });
}
} // namespace tengine::cli

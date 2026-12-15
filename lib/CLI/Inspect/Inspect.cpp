#include "Development.h"
#include "tengine/Assets/AssetManager.h"

#include <spirv_reflect.h>

#include <iostream>

namespace tengine::cli::detail {
static void report(const std::map<std::string, std::string> &Properties,
                   bool JSON) {
  bool First = true;
  if (JSON)
    std::cout << '{';
  for (const auto &[Name, Value] : Properties) {
    if (JSON) {
      if (!First)
        std::cout << ',';
      std::cout << jsonString(Name) << ':' << jsonString(Value);
    } else
      std::cout << Name << ": " << Value << '\n';
    First = false;
  }
  if (JSON)
    std::cout << "}\n";
}

int inspectProject(const Project &Project, const Arguments &Args) {
  struct Entry {
    std::string Kind;
    std::string ID;
    std::string Source;
    std::string Output;
    std::set<std::string> Dependencies;
  };

  std::vector<Entry> Entries;
  std::vector<std::string> Problems;
  for (const auto &Map : Project.Maps) {
    Entry Entry{
        "map", Map.SceneID, utf8(Map.Source), Map.SceneResource.string(), {}};
    auto Source = readHexMapSource(Map.Source);
    if (!Source)
      Problems.push_back(Source.takeError().toString());
    else {
      auto Parsed = parseHexMap(*Source);
      for (const auto &Diagnostic : Parsed.Diagnostics)
        Problems.push_back(utf8(Diagnostic.Source) + ":" +
                           std::to_string(Diagnostic.Line) + ": " +
                           Diagnostic.Message);
      if (Parsed.Output) {
        for (const auto &Material : Parsed.Output->Materials)
          if (Material.Texture)
            Entry.Dependencies.insert("asset:" + Material.Texture->string());
        for (const auto &Model : Parsed.Output->Models)
          Entry.Dependencies.insert("asset:" + Model.Model.string());
      }
    }
    Entries.push_back(std::move(Entry));
  }
  for (const auto &Story : Project.Stories) {
    Entries.push_back({"story",
                       Story.StoryID,
                       utf8(Story.SourceDirectory),
                       Story.ProgramPath.string(),
                       {"node:" + Story.StoryID + "/" + Story.StartNodeID}});
    auto Result = guard([&]() -> Error {
      const auto Metadata = Story.SourceDirectory / "story.toml";
      if (fs::exists(Metadata))
        Entries.push_back({"story-metadata",
                           Story.StoryID,
                           utf8(Metadata),
                           Story.ProgramPath.string(),
                           {}});
      const auto Options = take(makeStoryCompileOptions(Project, Story));
      for (const auto &Chapter : Options.Chapters)
        Entries.push_back({"chapter",
                           Story.StoryID + "/" + Chapter.ID,
                           utf8(Metadata),
                           Story.ProgramPath.string(),
                           {}});
      for (const auto &Source :
           take(discoverStorySources(Story.SourceDirectory))) {
        const auto Table = toml::parse(Source.Text, utf8(Source.Path));
        Entry Node{"node",
                   Story.StoryID + "/" +
                       Table["id"].value<std::string>().value_or(""),
                   utf8(Source.Path),
                   Story.ProgramPath.string(),
                   {}};
        Node.Dependencies.insert(
            "scene:" + Table["scene"].value<std::string>().value_or(""));
        const auto ChapterID =
            Table["chapter"].value<std::string>().value_or("");
        if (!ChapterID.empty())
          Node.Dependencies.insert("chapter:" + Story.StoryID + "/" +
                                   ChapterID);
        if (const auto *Resources = Table["resources"].as_array())
          for (const auto &Resource : *Resources)
            if (const auto Path = Resource.at_path("path").value<std::string>())
              Node.Dependencies.insert("asset:" + *Path);
        if (const auto *Instructions = Table["instructions"].as_array())
          for (const auto &Instruction : *Instructions) {
            if (const auto Target =
                    Instruction.at_path("node_id").value<std::string>())
              Node.Dependencies.insert("node:" + Story.StoryID + "/" + *Target);
            if (const auto Action =
                    Instruction.at_path("action_id").value<std::string>())
              Node.Dependencies.insert("action:" + *Action);
            if (const auto *Options = Instruction.at_path("options").as_array())
              for (const auto &Option : *Options)
                Node.Dependencies.insert("node:" + Story.StoryID + "/" +
                                         Option.at_path("target_node")
                                             .value<std::string>()
                                             .value_or(""));
          }
        Entries.push_back(std::move(Node));
      }
      return Error::success();
    });
    if (Result)
      Problems.push_back(Result.toString());
  }
  for (const auto &Source : Project.CppSources)
    Entries.push_back({"C++", {}, utf8(Source), "game executable", {}});
  for (const auto &Shader : Project.Shaders) {
    Entries.push_back(
        {"shader", {}, utf8(Shader.Vertex), Shader.VertexOutput.string(), {}});
    Entries.push_back({"shader",
                       {},
                       utf8(Shader.Fragment),
                       Shader.FragmentOutput.string(),
                       {}});
  }
  if (fs::is_directory(Project.AssetDirectory)) {
    const fs::recursive_directory_iterator End;
    for (fs::recursive_directory_iterator Iterator(Project.AssetDirectory);
         Iterator != End; ++Iterator) {
      if (Iterator->is_symlink()) {
        Iterator.disable_recursion_pending();
        continue;
      }
      if (Iterator->is_regular_file())
        Entries.push_back(
            {"asset",
             {},
             utf8(fs::relative(Iterator->path(), Project.AssetDirectory)),
             "content VFS",
             {}});
    }
  }
  if (Args.JSON)
    std::cout << "{\"name\":" << jsonString(Project.Name)
              << ",\"directory\":" << jsonString(utf8(Project.Directory))
              << ",\"resources\":[";
  else
    std::cout << Project.Name << "\n  " << utf8(Project.Directory) << '\n';
  bool First = true;
  for (const auto &Entry : Entries) {
    if (Args.JSON) {
      if (!First)
        std::cout << ',';
      std::cout << "{\"kind\":" << jsonString(Entry.Kind)
                << ",\"id\":" << jsonString(Entry.ID)
                << ",\"source\":" << jsonString(Entry.Source)
                << ",\"output\":" << jsonString(Entry.Output)
                << ",\"dependencies\":[";
      bool FirstDependency = true;
      for (const auto &Dependency : Entry.Dependencies) {
        if (!FirstDependency)
          std::cout << ',';
        std::cout << jsonString(Dependency);
        FirstDependency = false;
      }
      std::cout << "]}";
    } else {
      std::cout << Entry.Kind << ' ' << Entry.ID << ": " << Entry.Source
                << " -> " << Entry.Output << '\n';
      for (const auto &Dependency : Entry.Dependencies)
        std::cout << "  uses " << Dependency << '\n';
    }
    First = false;
  }
  if (Args.JSON) {
    std::cout << "],\"diagnostics\":[";
    for (size_t I = 0; I < Problems.size(); ++I) {
      if (I)
        std::cout << ',';
      std::cout << jsonString(Problems[I]);
    }
    std::cout << "]}\n";
  } else
    for (const auto &Problem : Problems)
      std::cerr << Problem << '\n';
  return Problems.empty() ? 0 : 1;
}

int inspectAsset(const Project &Project, const Arguments &Args) {
  const auto Path = take(vfs::Path::parse(Args.Subject));
  vfs::Options Mounts;
  Mounts.Mounts = {{vfs::MountKind::Directory, Project.AssetDirectory, {}}};
  const auto Generated =
      detail::absolute(Args.OutputDirectory, Project.Directory) /
      ((Args.Release || Project.Release) ? "release" : "development") /
      "generated";
  if (fs::is_directory(Generated))
    Mounts.Mounts.push_back({vfs::MountKind::Directory, Generated, {}});
  auto Content = take(vfs::FileSystem::create(Mounts));
  auto Assets = take(assets::AssetManager::create(*Content));
  auto Scope = take(Assets->createScope());
  auto Extension = physical(Path.string()).extension().string();
  std::transform(
      Extension.begin(), Extension.end(), Extension.begin(),
      [](unsigned char Character) { return std::tolower(Character); });
  std::map<std::string, std::string> Properties{{"path", Path.string()}};
  assets::AssetManifest Manifest;
  auto Load = [&](assets::AssetRequest Request) {
    Manifest.Resources.push_back(std::move(Request));
    require(Scope.enqueue(Manifest));
    while (!Scope.ready())
      take(Scope.preloadNext());
  };
  if (Path.string().ends_with(".sprite.toml")) {
    Load(assets::SpriteRequest{Path});
    const auto Sprite = take(Assets->sprite(take(Scope.sprite(Path))));
    Properties["type"] = "sprite";
    Properties["frames"] = std::to_string(Sprite->Frames.size());
    Properties["views_per_frame"] =
        std::to_string(Sprite->Frames.front().Views.size());
    std::string Clips;
    for (const auto &Clip : Sprite->Clips)
      Clips += (Clips.empty() ? "" : ", ") + Clip.Name;
    Properties["clips"] = Clips;
    const auto Bytes = take(Content->read(Path));
    const auto Table = toml::parse(
        std::string_view(reinterpret_cast<const char *>(Bytes.data()),
                         Bytes.size()),
        Path.string());
    std::set<std::string> Dependencies;
    if (const auto *Frames = Table["frames"].as_array())
      for (const auto &Frame : *Frames)
        if (const auto *Views = Frame.at_path("views").as_array())
          for (const auto &View : *Views)
            if (const auto Texture =
                    View.at_path("texture").value<std::string>())
              Dependencies.insert(*Texture);
    for (const auto &Dependency : Dependencies)
      Properties["dependency:" + Dependency] = "texture";
  } else if (Extension == ".gltf" || Extension == ".glb") {
    Load(assets::ModelRequest{Path});
    const auto Model = take(Assets->model(take(Scope.model(Path))));
    Properties["type"] = "model";
    Properties["parts"] = std::to_string(Model->Parts.size());
    size_t Vertices = 0;
    size_t Triangles = 0;
    for (const auto &Part : Model->Parts) {
      const auto Mesh = take(Assets->mesh(Part.Mesh));
      Vertices += Mesh->Vertices.size();
      Triangles += Mesh->Indices.size() / 3;
    }
    Properties["vertices"] = std::to_string(Vertices);
    Properties["triangles"] = std::to_string(Triangles);
    Properties["collision"] =
        "mesh geometry available; collider selection belongs to scene authoring";
    for (const auto &Dependency : Model->Dependencies)
      Properties["dependency:" + Dependency.string()] = "model resource";
    for (size_t I = 0; I < Model->Warnings.size(); ++I)
      Properties["warning:" + std::to_string(I)] = Model->Warnings[I];
  } else if (Extension == ".wav") {
    Load(assets::AudioRequest{Path});
    const auto Audio = take(Assets->audio(take(Scope.audio(Path))));
    Properties["type"] = "audio";
    Properties["sample_rate"] = std::to_string(Audio->SampleRate);
    Properties["channels"] = std::to_string(Audio->Channels);
    Properties["duration_seconds"] =
        std::to_string(static_cast<double>(Audio->InterleavedSamples.size()) /
                       Audio->Channels / Audio->SampleRate);
  } else if (Extension == ".ttf" || Extension == ".otf") {
    Load(assets::FontRequest{Path, {}});
    const auto Font = take(Assets->font(take(Scope.font(Path))));
    Properties["type"] = "font";
    Properties["glyphs"] = std::to_string(Font->Glyphs.size());
    Properties["line_height"] = std::to_string(Font->LineHeight);
    std::string Coverage;
    std::vector<uint32_t> Glyphs;
    for (const auto &[CodePoint, Glyph] : Font->Glyphs)
      Glyphs.push_back(CodePoint);
    std::sort(Glyphs.begin(), Glyphs.end());
    for (const auto CodePoint : Glyphs)
      Coverage += (Coverage.empty() ? "" : ",") + std::to_string(CodePoint);
    Properties["coverage_codepoints"] = std::move(Coverage);
  } else if (Extension == ".thex") {
    const auto Map = take(scene::loadHexMap(*Content, Path));
    Properties["type"] = "compiled map";
    Properties["id"] = Map.Map.ID;
    Properties["cells"] = std::to_string(Map.Map.Cells.size());
    size_t WaterTiles = 0;
    float MinimumHeight = Map.Map.Cells.front().Height;
    float MaximumHeight = MinimumHeight;
    for (const auto &Cell : Map.Map.Cells) {
      WaterTiles += Cell.Type == scene::HexTileType::Water;
      MinimumHeight = std::min(MinimumHeight, Cell.Height);
      MaximumHeight = std::max(MaximumHeight, Cell.Height);
    }
    Properties["ground_tiles"] =
        std::to_string(Map.Map.Cells.size() - WaterTiles);
    Properties["water_tiles"] = std::to_string(WaterTiles);
    Properties["minimum_height"] = std::to_string(MinimumHeight);
    Properties["maximum_height"] = std::to_string(MaximumHeight);
    Properties["barriers"] = std::to_string(Map.Barriers.size());
    Properties["models"] = std::to_string(Map.Models.size());
  } else if (Extension == ".tstory") {
    const auto Program = take(story::loadProgram(*Content, Path));
    Properties["type"] = "compiled story";
    Properties["id"] = Program.StoryID;
    Properties["nodes"] = std::to_string(Program.Nodes.size());
    Properties["start"] = Program.StartNodeID;
    for (const auto &Node : Program.Nodes)
      Properties["node:" + Node.ID] =
          "chapter=" + Node.ChapterID + ", scene=" + Node.SceneID;
  } else if (Extension == ".spv") {
    const auto Bytes = take(Content->read(Path));
    SpvReflectShaderModule Module{};
    if (spvReflectCreateShaderModule(Bytes.size(), Bytes.data(), &Module) !=
        SPV_REFLECT_RESULT_SUCCESS)
      fail("invalid SPIR-V module");

    struct Reflection {
      SpvReflectShaderModule &Module;

      ~Reflection() { spvReflectDestroyShaderModule(&Module); }
    } Reflection{Module};

    Properties["type"] = "SPIR-V";
    Properties["bytes"] = std::to_string(Bytes.size());
    Properties["entry_point"] =
        Module.entry_point_name ? Module.entry_point_name : "";
    Properties["stage"] =
        Module.shader_stage == SPV_REFLECT_SHADER_STAGE_VERTEX_BIT ? "vertex"
        : Module.shader_stage == SPV_REFLECT_SHADER_STAGE_FRAGMENT_BIT
            ? "fragment"
            : "other";
    Properties["descriptor_bindings"] =
        std::to_string(Module.descriptor_binding_count);
    Properties["input_variables"] = std::to_string(Module.input_variable_count);
    Properties["output_variables"] =
        std::to_string(Module.output_variable_count);
  } else {
    Load(assets::ImageRequest{Path});
    const auto Image = take(Assets->image(take(Scope.image(Path))));
    Properties["type"] = "image";
    Properties["width"] = std::to_string(Image->Width);
    Properties["height"] = std::to_string(Image->Height);
    Properties["decoded_bytes"] = std::to_string(Image->RGBA.size());
  }
  report(Properties, Args.JSON);
  return 0;
}

int inspectPackage(const Arguments &Args) {
  auto Package =
      take(vfs::Package::open(detail::absolute(physical(Args.Subject))));
  const std::array<std::string_view, 10> Names{
      "binary", "text",   "image", "model", "font",
      "audio",  "shader", "story", "scene", "unknown"};
  if (Args.JSON)
    std::cout << "{\"structurally_valid\":true,\"entries\":[";
  bool First = true;
  for (const auto &Entry : Package->index().Entries) {
    const auto Type =
        Names[std::min(static_cast<size_t>(Entry.Type), Names.size() - 1)];
    if (Args.JSON) {
      if (!First)
        std::cout << ',';
      std::cout << "{\"path\":" << jsonString(Entry.LogicalPath.string())
                << ",\"type\":" << jsonString(Type)
                << ",\"offset\":" << Entry.Offset << ",\"size\":" << Entry.Size
                << '}';
    } else
      std::cout << Entry.LogicalPath.string() << "  " << Type << "  "
                << Entry.Size << " bytes @" << Entry.Offset << '\n';
    First = false;
  }
  if (Args.JSON)
    std::cout << "]}\n";
  return 0;
}

int inspectSave(const Arguments &Args) {
  const auto File = detail::absolute(physical(Args.Subject));
  const auto Text = readText(File, 64ULL * 1024 * 1024);
  const auto Bytes = std::as_bytes(std::span(Text.data(), Text.size()));
  const auto Metadata = take(persistence::readSaveMetadata(Bytes));
  const auto Checkpoint =
      take(persistence::decodeCheckpoint(Bytes, Metadata.Content));
  std::map<std::string, std::string> Properties{
      {"path", utf8(File)},
      {"game_id", Metadata.Content.GameID},
      {"content_version", Metadata.Content.ContentVersion},
      {"story", Metadata.Position.StoryID},
      {"chapter", Metadata.ChapterName},
      {"node", Metadata.Position.NodeID},
      {"name", Metadata.Name},
      {"saved_at", std::to_string(Metadata.SavedAtUnixSeconds)},
      {"bank", "node-entry checkpoint; not live world state"},
      {"compatibility",
       "file validated; not compared against a selected game"}};
  for (const auto &[Key, Value] : Checkpoint.entryBank().values()) {
    std::ostringstream Output;
    std::visit([&](const auto &Scalar) { Output << std::boolalpha << Scalar; },
               Value);
    Properties["bank:" + Key] = Output.str();
  }
  report(Properties, Args.JSON);
  return 0;
}
} // namespace tengine::cli::detail

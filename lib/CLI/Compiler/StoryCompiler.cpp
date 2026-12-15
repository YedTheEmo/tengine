#include "CLIInternal.h"

#include <cmath>
#include <limits>

namespace tengine::cli {
using namespace detail;

static const toml::node &required(const toml::table &Table,
                                  std::string_view Key) {
  const auto *Node = Table.get(Key);
  if (!Node)
    Parser::error(Table, "missing value: " + std::string(Key));
  return *Node;
}

static story::Operand operand(const toml::node &Node) {
  if (Node.is_boolean())
    return persistence::Value{*Node.value<bool>()};
  if (Node.is_integer())
    return persistence::Value{*Node.value<int64_t>()};
  if (Node.is_floating_point()) {
    auto Number = *Node.value<double>();
    if (!std::isfinite(Number))
      Parser::error(Node, "non-finite number");
    return persistence::Value{Number};
  }
  if (Node.is_string())
    return persistence::Value{*Node.value<std::string>()};
  if (auto *ReferenceTable = Node.as_table()) {
    Parser::keys(*ReferenceTable, {"bank"});
    return story::BankReference{
        Parser::text(*ReferenceTable, "bank", {}, true)};
  }
  Parser::error(Node, "expected scalar literal or bank reference");
}

static story::Condition condition(const toml::table &Table) {
  Parser::keys(Table, {"left", "operator", "right"});
  const auto OperationName = Parser::text(Table, "operator", {}, true);
  const std::map<std::string, story::Comparison> Operators{
      {"eq", story::Comparison::Equal},
      {"ne", story::Comparison::NotEqual},
      {"lt", story::Comparison::Less},
      {"le", story::Comparison::LessEqual},
      {"gt", story::Comparison::Greater},
      {"ge", story::Comparison::GreaterEqual}};
  if (!Operators.contains(OperationName))
    Parser::error(Table, "unknown comparison: " + OperationName);
  return {operand(required(Table, "left")), Operators.at(OperationName),
          operand(required(Table, "right"))};
}

static float scalar(const toml::table &Table, std::string_view Key,
                    float Default) {
  auto *Node = Table.get(Key);
  if (!Node)
    return Default;
  auto Number = Node->value<double>();
  if (!Node->is_number() || !Number || !std::isfinite(*Number) ||
      std::abs(*Number) > std::numeric_limits<float>::max())
    Parser::error(*Node, "expected finite float");
  return static_cast<float>(*Number);
}

static assets::AssetRequest resource(const toml::table &Table) {
  auto Kind = Parser::text(Table, "kind", {}, true);
  if (Kind == "image" || Kind == "model" || Kind == "audio" ||
      Kind == "sprite") {
    Parser::keys(Table, {"kind", "path"});
    auto ResourcePath = Parser::path(Table, "path");
    if (Kind == "image")
      return assets::ImageRequest{ResourcePath};
    if (Kind == "model")
      return assets::ModelRequest{ResourcePath};
    if (Kind == "sprite")
      return assets::SpriteRequest{ResourcePath};
    return assets::AudioRequest{ResourcePath};
  }
  if (Kind == "font" || Kind == "default_font") {
    Parser::keys(
        Table,
        Kind == "font"
            ? std::initializer_list<std::string_view>{"kind", "path",
                                                      "raster_size", "smooth"}
            : std::initializer_list<std::string_view>{"kind", "face",
                                                      "raster_size", "smooth"});
    assets::FontOptions FontOptions{scalar(Table, "raster_size", 64),
                                    Parser::boolean(Table, "smooth", true)};
    require(assets::validate(FontOptions));
    if (Kind == "font")
      return assets::FontRequest{Parser::path(Table, "path"), FontOptions};
    const auto Face = Parser::text(Table, "face", "lexend_regular");
    if (Face != "lexend_regular" && Face != "lexend_semibold")
      Parser::error(Table, "unknown built-in font");
    return assets::DefaultFontRequest{
        Face == "lexend_regular" ? assets::BuiltinFontFace::LexendRegular
                                 : assets::BuiltinFontFace::LexendSemibold,
        FontOptions};
  }
  if (Kind == "shader") {
    Parser::keys(Table, {"kind", "path", "stage"});
    auto Stage = Parser::text(Table, "stage", {}, true);
    if (Stage != "vertex" && Stage != "fragment")
      Parser::error(Table, "unknown shader stage");
    return assets::ShaderRequest{Parser::path(Table, "path"),
                                 Stage == "vertex"
                                     ? assets::ShaderStage::Vertex
                                     : assets::ShaderStage::Fragment};
  }
  if (Kind == "texture") {
    Parser::keys(Table,
                 {"kind", "path", "minification", "magnification", "u", "v"});
    auto Filter = [&](std::string_view Key) {
      auto Setting = Parser::text(Table, Key, "linear");
      if (Setting != "linear" && Setting != "nearest")
        Parser::error(Table, "unknown texture filter");
      return Setting == "linear" ? assets::TextureFilter::Linear
                                 : assets::TextureFilter::Nearest;
    };
    auto Wrap = [&](std::string_view Key) {
      auto Setting = Parser::text(Table, Key, "repeat");
      if (Setting == "repeat")
        return assets::TextureWrap::Repeat;
      if (Setting == "clamp_to_edge")
        return assets::TextureWrap::ClampToEdge;
      if (Setting == "mirrored_repeat")
        return assets::TextureWrap::MirroredRepeat;
      Parser::error(Table, "unknown texture wrap");
    };
    return assets::TextureRequest{Parser::path(Table, "path"),
                                  {Filter("minification"),
                                   Filter("magnification"), Wrap("u"),
                                   Wrap("v")}};
  }
  Parser::error(Table, "unknown resource kind: " + Kind);
}

namespace {
struct NodeParser {
  const StoryCompileOptions &Options;
  std::map<std::string, uint32_t> Labels;

  struct Fixup {
    size_t InstructionIndex;
    std::string TargetLabel;
    std::string FalseTargetLabel;
    bool IsBranch;
  };

  std::vector<Fixup> Fixups;

  story::Node parse(const toml::table &Table) {
    Parser::keys(
        Table, {"id", "name", "chapter", "scene", "resources", "instructions"});
    story::Node StoryNode;
    StoryNode.ID = Parser::text(Table, "id", {}, true);
    StoryNode.DisplayName = Parser::text(Table, "name", StoryNode.ID);
    StoryNode.ChapterID = Parser::text(Table, "chapter");
    StoryNode.SceneID = Parser::text(Table, "scene", {}, true);
    if (std::find(Options.SceneIDs.begin(), Options.SceneIDs.end(),
                  StoryNode.SceneID) == Options.SceneIDs.end())
      Parser::error(Table, "undeclared scene: " + StoryNode.SceneID);
    Parser::records(Table, "resources", [&](const toml::table &ResourceTable) {
      StoryNode.Resources.Resources.push_back(resource(ResourceTable));
    });
    Parser::records(
        Table, "instructions", [&](const toml::table &InstructionTable) {
          const auto OperationName =
              Parser::text(InstructionTable, "op", {}, true);
          const auto Label = Parser::text(InstructionTable, "label");
          if (StoryNode.Instructions.size() >=
              std::numeric_limits<uint32_t>::max())
            Parser::error(InstructionTable, "too many instructions");
          if (!Label.empty() &&
              !Labels
                   .emplace(Label, static_cast<uint32_t>(
                                       StoryNode.Instructions.size()))
                   .second)
            Parser::error(InstructionTable, "duplicate label");
          story::Operation Value;
          if (OperationName == "say") {
            Parser::keys(InstructionTable, {"op", "label", "speaker", "text"});
            Value =
                story::Say{Parser::text(InstructionTable, "speaker"),
                           Parser::text(InstructionTable, "text", {}, true)};
          } else if (OperationName == "choose") {
            Parser::keys(InstructionTable,
                         {"op", "label", "speaker", "text", "options"});
            story::Choose ChoiceInstruction{
                Parser::text(InstructionTable, "speaker"),
                Parser::text(InstructionTable, "text", {}, true),
                {}};
            Parser::records(
                InstructionTable, "options",
                [&](const toml::table &OptionTable) {
                  Parser::keys(OptionTable,
                               {"id", "text", "target_node", "available_when"});
                  story::ChoiceOption Choice{
                      Parser::text(OptionTable, "id", {}, true),
                      Parser::text(OptionTable, "text", {}, true),
                      Parser::text(OptionTable, "target_node", {}, true),
                      {}};
                  if (auto *When = Parser::table(OptionTable, "available_when"))
                    Choice.AvailableWhen = condition(*When);
                  ChoiceInstruction.Options.push_back(std::move(Choice));
                });
            Value = std::move(ChoiceInstruction);
          } else if (OperationName == "set") {
            Parser::keys(InstructionTable, {"op", "label", "key", "value"});
            Value = story::Set{Parser::text(InstructionTable, "key", {}, true),
                               operand(required(InstructionTable, "value"))};
          } else if (OperationName == "add") {
            Parser::keys(InstructionTable, {"op", "label", "key", "amount"});
            Value = story::Add{Parser::text(InstructionTable, "key", {}, true),
                               operand(required(InstructionTable, "amount"))};
          } else if (OperationName == "branch") {
            Parser::keys(InstructionTable,
                         {"op", "label", "test", "if_true", "if_false"});
            auto *Test = Parser::table(InstructionTable, "test");
            if (!Test)
              Parser::error(InstructionTable, "branch requires test table");
            Value = story::Branch{condition(*Test), 0, 0};
            Fixups.push_back(
                {StoryNode.Instructions.size(),
                 Parser::text(InstructionTable, "if_true", {}, true),
                 Parser::text(InstructionTable, "if_false", {}, true), true});
          } else if (OperationName == "jump") {
            Parser::keys(InstructionTable, {"op", "label", "target"});
            Value = story::Jump{};
            Fixups.push_back(
                {StoryNode.Instructions.size(),
                 Parser::text(InstructionTable, "target", {}, true),
                 {},
                 false});
          } else if (OperationName == "wait_event") {
            Parser::keys(InstructionTable, {"op", "label", "event_id"});
            Value = story::WaitEvent{
                Parser::text(InstructionTable, "event_id", {}, true)};
          } else if (OperationName == "emit") {
            Parser::keys(InstructionTable,
                         {"op", "label", "action_id", "arguments"});
            story::Emit ActionInstruction{
                Parser::text(InstructionTable, "action_id", {}, true), {}};
            if (std::find(Options.ActionIDs.begin(), Options.ActionIDs.end(),
                          ActionInstruction.ActionID) ==
                Options.ActionIDs.end())
              Parser::error(InstructionTable,
                            "undeclared action: " + ActionInstruction.ActionID);
            if (auto *ArgumentsTable =
                    Parser::table(InstructionTable, "arguments"))
              for (const auto &[ArgumentName, ArgumentValue] : *ArgumentsTable)
                ActionInstruction.Arguments.emplace(
                    std::string(ArgumentName.str()), operand(ArgumentValue));
            Value = std::move(ActionInstruction);
          } else if (OperationName == "go_to") {
            Parser::keys(InstructionTable, {"op", "label", "node_id"});
            Value = story::GoTo{
                Parser::text(InstructionTable, "node_id", {}, true)};
          } else if (OperationName == "complete") {
            Parser::keys(InstructionTable, {"op", "label"});
            Value = story::Complete{};
          } else
            Parser::error(InstructionTable,
                          "unknown operation: " + OperationName);
          const auto &SourceLocation = InstructionTable.source();
          StoryNode.Instructions.push_back(
              {std::move(Value),
               {SourceLocation.path ? *SourceLocation.path : std::string{},
                SourceLocation.begin.line, SourceLocation.begin.column}});
        });
    for (const auto &Fixup : Fixups) {
      if (!Labels.contains(Fixup.TargetLabel) ||
          (Fixup.IsBranch && !Labels.contains(Fixup.FalseTargetLabel)))
        Parser::error(Table, "unknown instruction label");
      if (Fixup.IsBranch) {
        auto &BranchInstruction = std::get<story::Branch>(
            StoryNode.Instructions[Fixup.InstructionIndex].Operation);
        BranchInstruction.IfTrue = Labels.at(Fixup.TargetLabel);
        BranchInstruction.IfFalse = Labels.at(Fixup.FalseTargetLabel);
      } else {
        auto &JumpInstruction = std::get<story::Jump>(
            StoryNode.Instructions[Fixup.InstructionIndex].Operation);
        JumpInstruction.Instruction = Labels.at(Fixup.TargetLabel);
      }
    }
    return StoryNode;
  }
};
} // namespace

Expected<std::vector<story::Chapter>>
parseStoryChapters(const StorySource &Source) {
  return guard([&]() -> Expected<std::vector<story::Chapter>> {
    const auto Metadata = toml::parse(Source.Text, utf8(Source.Path));
    Parser::keys(Metadata, {"chapters"});
    std::vector<story::Chapter> Chapters;
    std::set<std::string> IDs;
    Parser::records(Metadata, "chapters", [&](const toml::table &Record) {
      Parser::keys(Record, {"id", "title"});
      auto ID = Parser::text(Record, "id", {}, true);
      auto Title = Parser::text(Record, "title", {}, true);
      if (!IDs.insert(ID).second)
        Parser::error(Record, "duplicate chapter ID: " + ID);
      Chapters.push_back({std::move(ID), std::move(Title), {}});
    });
    return Chapters;
  });
}

Expected<StoryCompileOptions>
makeStoryCompileOptions(const Project &Project,
                        const StoryProject &StoryProject) {
  return guard([&]() -> Expected<StoryCompileOptions> {
    StoryCompileOptions CompileOptions;
    CompileOptions.StoryID = StoryProject.StoryID;
    CompileOptions.StartNodeID = StoryProject.StartNodeID;
    CompileOptions.Content = Project.Content;
    CompileOptions.SceneIDs = StoryProject.SceneIDs;
    CompileOptions.ActionIDs = StoryProject.ActionIDs;
    const auto Metadata = StoryProject.SourceDirectory / "story.toml";
    if (fs::exists(Metadata))
      CompileOptions.Chapters =
          take(parseStoryChapters({Metadata, readText(Metadata)}));
    for (const auto &MapDefinition : Project.Maps)
      CompileOptions.SceneIDs.push_back(MapDefinition.SceneID);
    std::sort(CompileOptions.SceneIDs.begin(), CompileOptions.SceneIDs.end());
    CompileOptions.SceneIDs.erase(std::unique(CompileOptions.SceneIDs.begin(),
                                              CompileOptions.SceneIDs.end()),
                                  CompileOptions.SceneIDs.end());
    return CompileOptions;
  });
}

Expected<std::vector<StorySource>>
discoverStorySources(const fs::path &Directory) {
  return guard([&]() -> Expected<std::vector<StorySource>> {
    if (!fs::is_directory(Directory))
      fail("story directory is missing: " + utf8(Directory));
    std::vector<fs::path> Paths;
    fs::recursive_directory_iterator I(Directory);
    fs::recursive_directory_iterator End;
    for (; I != End; ++I) {
      if (I->is_symlink()) {
        I.disable_recursion_pending();
        continue;
      }
      if (I->is_regular_file() && I->path().filename() == "node.toml")
        Paths.push_back(I->path());
    }
    std::sort(Paths.begin(), Paths.end());
    std::vector<StorySource> Sources;
    for (const auto &SourcePath : Paths)
      Sources.push_back({SourcePath, readText(SourcePath)});
    return Sources;
  });
}

StoryCompilation compileStory(std::span<const StorySource> Sources,
                              const StoryCompileOptions &Options) {
  StoryCompilation Compilation;
  story::Program Program;
  Program.StoryID = Options.StoryID;
  Program.StartNodeID = Options.StartNodeID;
  Program.Content = Options.Content;
  Program.Chapters = Options.Chapters;
  std::map<std::string, size_t> Chapters;
  for (size_t I = 0; I < Program.Chapters.size(); ++I) {
    Program.Chapters[I].NodeIDs.clear();
    if (!Chapters.emplace(Program.Chapters[I].ID, I).second) {
      Compilation.Diagnostics.push_back(
          {DiagnosticSeverity::Error,
           {},
           "duplicate chapter ID: " + Program.Chapters[I].ID});
      return Compilation;
    }
  }
  for (const auto &Source : Sources) {
    try {
      auto NodeTable = toml::parse(Source.Text, utf8(Source.Path));
      auto StoryNode = NodeParser{Options, {}, {}}.parse(NodeTable);
      if (!StoryNode.ChapterID.empty()) {
        const auto Chapter = Chapters.find(StoryNode.ChapterID);
        if (Chapter == Chapters.end())
          Parser::error(NodeTable, "unknown chapter: " + StoryNode.ChapterID);
        Program.Chapters[Chapter->second].NodeIDs.push_back(StoryNode.ID);
      }
      Program.Nodes.push_back(std::move(StoryNode));
    } catch (const toml::parse_error &Exception) {
      Compilation.Diagnostics.push_back(
          {DiagnosticSeverity::Error,
           {utf8(Source.Path), Exception.source().begin.line,
            Exception.source().begin.column},
           std::string(Exception.description())});
    } catch (const LocatedFailure &Exception) {
      Compilation.Diagnostics.push_back(
          {DiagnosticSeverity::Error, Exception.Source, Exception.Message});
    } catch (const Failure &Exception) {
      Compilation.Diagnostics.push_back({DiagnosticSeverity::Error,
                                         {utf8(Source.Path), 0, 0},
                                         Exception.Value.toString()});
    } catch (const std::exception &Exception) {
      Compilation.Diagnostics.push_back({DiagnosticSeverity::Error,
                                         {utf8(Source.Path), 0, 0},
                                         Exception.what()});
    }
  }

  if (!Compilation.Diagnostics.empty())
    return Compilation;
  if (auto ValidationFailure = story::validate(Program)) {
    Compilation.Diagnostics.push_back(
        {DiagnosticSeverity::Error, {}, ValidationFailure.toString()});
    return Compilation;
  }

  // Follow node transitions from the start node to report unreachable content.
  std::set<std::string> Reachable;
  std::vector<std::string> Pending{Program.StartNodeID};
  while (!Pending.empty()) {
    auto NodeID = std::move(Pending.back());
    Pending.pop_back();
    if (!Reachable.insert(NodeID).second)
      continue;
    auto StoryNode = story::findNode(Program, NodeID);
    if (!StoryNode)
      continue;
    for (const auto &Instruction : (*StoryNode)->Instructions) {
      if (const auto *Transition =
              std::get_if<story::GoTo>(&Instruction.Operation))
        Pending.push_back(Transition->NodeID);
      if (const auto *ChoiceInstruction =
              std::get_if<story::Choose>(&Instruction.Operation))
        for (const auto &ChoiceOption : ChoiceInstruction->Options)
          Pending.push_back(ChoiceOption.TargetNodeID);
    }
  }
  for (const auto &StoryNode : Program.Nodes)
    if (!Reachable.contains(StoryNode.ID))
      Compilation.Diagnostics.push_back(
          {DiagnosticSeverity::Warning,
           StoryNode.Instructions.empty()
               ? story::SourceLocation{}
               : StoryNode.Instructions.front().Source,
           "unreachable node: " + StoryNode.ID});

  auto Binary = story::encodeProgram(Program);
  if (!Binary)
    Compilation.Diagnostics.push_back(
        {DiagnosticSeverity::Error, {}, Binary.takeError().toString()});
  else
    Compilation.Output = CompiledStory{std::move(Program), std::move(*Binary)};
  return Compilation;
}

Error writeStory(const CompiledStory &Story, const fs::path &Output) {
  auto Bytes = story::encodeProgram(Story.Program);
  if (!Bytes)
    return Bytes.takeError();
  return platform::storage::replaceFileAtomically(Output, *Bytes);
}
} // namespace tengine::cli

#include "Development.h"

// FTXUI component, DOM canvas, and UTF-8 width primitives power all terminal editors.
#include <ftxui/component/component.hpp>
#include <ftxui/component/event.hpp>
#include <ftxui/component/screen_interactive.hpp>
#include <ftxui/dom/canvas.hpp>
#include <ftxui/dom/elements.hpp>
#include <ftxui/screen/string.hpp>

#include <cctype>
#include <cmath>
#include <iostream>
#include <limits>
#include <tuple>

namespace tengine::cli::detail {
namespace {

struct Document {
  fs::path Path;
  toml::table Table;
  std::string StoryID;
  std::string DiskText;
  std::string SavedText;
  bool Active = true;
  bool SavedActive = true;
  bool Exists = true;
  fs::path DiskPath;
  bool Catalog = false;
};

struct Snapshot {
  std::vector<toml::table> Tables;
  std::vector<bool> Active;
  std::vector<fs::path> Paths;
};

/// Holds all project TOML documents with undo/redo snapshots and dirty tracking.
class Session {
public:
  Project ProjectData;
  std::vector<Document> Documents;
  std::vector<Snapshot> Undo;
  std::vector<Snapshot> Redo;
  std::string Status;
  bool RewriteAccepted = false;

  explicit Session(const Project &Project) : ProjectData(Project) {
    add(Project.Directory / "game.toml");
    for (const auto &Map : Project.Maps)
      add(Map.Source);
    for (const auto &Story : Project.Stories) {
      const auto Metadata = Story.SourceDirectory / "story.toml";
      if (fs::exists(Metadata))
        add(Metadata, Story.StoryID, true);
      else {
        Document File;
        File.Path = Metadata;
        File.DiskPath = Metadata;
        File.StoryID = Story.StoryID;
        File.Catalog = true;
        File.Active = false;
        File.SavedActive = false;
        File.Exists = false;
        File.SavedText = tomlText(File.Table);
        Documents.push_back(std::move(File));
      }
      for (const auto &Source :
           take(discoverStorySources(Story.SourceDirectory)))
        add(Source.Path, Story.StoryID);
    }
  }

  void add(const fs::path &Path, const std::string &StoryID = {},
           bool Catalog = false) {
    const auto Text = readText(Path);
    auto Table = toml::parse(Text, utf8(Path));
    const auto Saved = tomlText(Table);
    Document File;
    File.Path = Path;
    File.Table = std::move(Table);
    File.StoryID = StoryID;
    File.DiskText = Text;
    File.SavedText = Saved;
    File.DiskPath = Path;
    File.Catalog = Catalog;
    Documents.push_back(std::move(File));
  }

  Snapshot snapshot() const {
    Snapshot Result;
    for (const auto &File : Documents) {
      Result.Tables.push_back(File.Table);
      Result.Active.push_back(File.Active);
      Result.Paths.push_back(File.Path);
    }
    return Result;
  }

  void checkpoint(Snapshot State) {
    Undo.push_back(std::move(State));
    if (Undo.size() > 64)
      Undo.erase(Undo.begin());
    Redo.clear();
  }

  void checkpoint() { checkpoint(snapshot()); }

  void restore(const Snapshot &State) {
    for (size_t I = 0; I < Documents.size(); ++I) {
      Documents[I].Active = I < State.Active.size() && State.Active[I];
      if (I < State.Tables.size())
        Documents[I].Table = State.Tables[I];
      if (I < State.Paths.size())
        Documents[I].Path = State.Paths[I];
    }
  }

  void undo() {
    if (Undo.empty())
      return;
    Redo.push_back(snapshot());
    restore(Undo.back());
    Undo.pop_back();
  }

  void redo() {
    if (Redo.empty())
      return;
    Undo.push_back(snapshot());
    restore(Redo.back());
    Redo.pop_back();
  }

  static bool changed(const Document &File) {
    return File.Active != File.SavedActive ||
           (File.Active &&
            (tomlText(File.Table) != File.SavedText ||
             (!File.DiskPath.empty() && File.Path != File.DiskPath)));
  }

  bool dirty() const {
    return std::any_of(Documents.begin(), Documents.end(),
                       [&](const auto &File) { return changed(File); });
  }

  void save() {
    for (const auto &File : Documents) {
      if (!changed(File))
        continue;
      const auto &DiskPath = File.DiskPath.empty() ? File.Path : File.DiskPath;
      if (fs::exists(DiskPath) != File.Exists ||
          (File.Exists && readText(DiskPath) != File.DiskText))
        fail("file changed externally; reload before saving: " +
             utf8(DiskPath));
      if (!File.Active || File.Path == DiskPath)
        continue;
      if (File.StoryID.empty())
        fail("only story nodes can change source paths");
      const auto &StoryRoot =
          findStory(ProjectData, File.StoryID).SourceDirectory;
      const auto SourceDirectory = detail::absolute(DiskPath.parent_path());
      const auto DestinationDirectory =
          detail::absolute(File.Path.parent_path());
      if (!within(SourceDirectory, StoryRoot) ||
          !within(DestinationDirectory, StoryRoot) ||
          SourceDirectory == detail::absolute(StoryRoot))
        fail("node folder rename must stay inside its story directory");
      if (fs::exists(DestinationDirectory))
        fail("destination folder already exists: " +
             utf8(DestinationDirectory));
      for (const auto &Other : Documents) {
        if (&Other == &File)
          continue;
        const auto &OtherDiskPath =
            Other.DiskPath.empty() ? Other.Path : Other.DiskPath;
        if (Other.Exists && within(OtherDiskPath, SourceDirectory))
          fail(
              "node folder contains another source; give this node its own folder before renaming");
        if (Other.Active && Other.Path == File.Path)
          fail("another source uses the destination path: " + utf8(File.Path));
      }
    }
    std::vector<std::pair<size_t, fs::path>> Moved;
    try {
      for (size_t I = 0; I < Documents.size(); ++I) {
        auto &File = Documents[I];
        const auto DiskPath = File.DiskPath.empty() ? File.Path : File.DiskPath;
        if (!File.Active || !File.Exists || File.Path == DiskPath)
          continue;
        Moved.emplace_back(I, DiskPath);
        fs::rename(DiskPath.parent_path(), File.Path.parent_path());
        File.DiskPath = File.Path;
      }
    } catch (...) {
      for (auto Move = Moved.rbegin(); Move != Moved.rend(); ++Move) {
        auto &File = Documents[Move->first];
        if (File.DiskPath == Move->second)
          continue;
        std::error_code RollbackError;
        fs::rename(File.DiskPath.parent_path(), Move->second.parent_path(),
                   RollbackError);
        if (!RollbackError)
          File.DiskPath = Move->second;
      }
      throw;
    }
    for (auto &File : Documents) {
      if (!changed(File))
        continue;
      if (File.Active) {
        const auto Text = tomlText(File.Table);
        require(platform::storage::replaceFileAtomically(File.Path, Text));
        File.DiskText = Text;
        File.SavedText = Text;
      } else {
        const auto &DiskPath =
            File.DiskPath.empty() ? File.Path : File.DiskPath;
        fs::remove(DiskPath);
        File.DiskText.clear();
        File.SavedText.clear();
      }
      File.DiskPath = File.Path;
      File.Exists = File.Active;
      File.SavedActive = File.Active;
    }
    Status = "Saved. Incomplete drafts still require validation.";
  }

  Document &storyMetadata(const std::string &StoryID) {
    for (auto &File : Documents)
      if (File.Catalog && File.StoryID == StoryID)
        return File;
    fail("story metadata missing: " + StoryID);
  }

  std::vector<story::Chapter> chapters(const std::string &StoryID) const {
    for (const auto &File : Documents)
      if (File.Catalog && File.StoryID == StoryID)
        return take(parseStoryChapters(
            {File.Path, File.Active ? tomlText(File.Table) : std::string{}}));
    fail("story metadata missing: " + StoryID);
  }

  std::vector<std::string> nodeIDs(const std::string &StoryID) const {
    std::vector<std::string> Result;
    for (const auto &File : Documents)
      if (File.Active && !File.Catalog && File.StoryID == StoryID)
        Result.push_back(File.Table["id"].value<std::string>().value_or(""));
    return Result;
  }

  std::vector<std::string> sceneIDs() const {
    std::vector<std::string> Result;
    if (const auto *Maps = Documents.front().Table["maps"].as_array())
      for (const auto &Map : *Maps)
        Result.push_back(
            Map.at_path("scene_id").value<std::string>().value_or(""));
    return Result;
  }

  toml::table &storyRecord(const std::string &ID) {
    auto *Stories = Documents.front().Table["stories"].as_array();
    if (Stories)
      for (auto &Story : *Stories)
        if (Story.at_path("id").value<std::string>() == ID)
          return *Story.as_table();
    fail("story registration missing: " + ID);
  }

  const toml::table &storyRecord(const std::string &ID) const {
    const auto *Stories = Documents.front().Table["stories"].as_array();
    if (Stories)
      for (const auto &Story : *Stories)
        if (Story.at_path("id").value<std::string>() == ID)
          return *Story.as_table();
    fail("story registration missing: " + ID);
  }

  void renameNode(const std::string &StoryID, const std::string &Old,
                  const std::string &ID) {
    if (Old == ID)
      return;
    size_t Matches = 0;
    for (const auto &Node : nodeIDs(StoryID))
      Matches += Node == ID;
    if (ID.empty() || Matches > 1)
      fail("node ID must be nonempty and unique");
    auto &Record = storyRecord(StoryID);
    if (Record["start_node"].value<std::string>() == Old)
      Record.insert_or_assign("start_node", ID);
    for (auto &File : Documents) {
      if (!File.Active || File.Catalog || File.StoryID != StoryID)
        continue;
      if (auto *Instructions = File.Table["instructions"].as_array())
        for (auto &Instruction : *Instructions) {
          if (Instruction.at_path("op").value<std::string>() == "go_to" &&
              Instruction.at_path("node_id").value<std::string>() == Old)
            Instruction.as_table()->insert_or_assign("node_id", ID);
          if (auto *Options = Instruction.at_path("options").as_array())
            for (auto &Option : *Options)
              if (Option.at_path("target_node").value<std::string>() == Old)
                Option.as_table()->insert_or_assign("target_node", ID);
        }
    }
    Status = "Authored references updated. Review C++ references manually.";
  }

  void renameScene(const std::string &Old, const std::string &ID) {
    if (Old == ID)
      return;
    const auto IDs = sceneIDs();
    if (ID.empty() || std::find(IDs.begin(), IDs.end(), ID) != IDs.end())
      fail("scene ID must be nonempty and unique");
    auto *Maps = Documents.front().Table["maps"].as_array();
    for (auto &Map : *Maps)
      if (Map.at_path("scene_id").value<std::string>() == Old)
        Map.as_table()->insert_or_assign("scene_id", ID);
    if (auto *Stories = Documents.front().Table["stories"].as_array())
      for (auto &Story : *Stories)
        if (auto *Scenes = Story.at_path("scene_ids").as_array())
          for (auto &Scene : *Scenes)
            if (Scene.value<std::string>() == Old)
              Scene.as_string()->get() = ID;
    for (auto &File : Documents)
      if (File.Active && !File.StoryID.empty() &&
          File.Table["scene"].value<std::string>() == Old)
        File.Table.insert_or_assign("scene", ID);
    Status =
        "Authored scene references updated. Review C++ references manually.";
  }
};
} // namespace

static std::string scalarText(const toml::node &Value) {
  if (const auto Text = Value.value<std::string>(); Value.is_string() && Text)
    return *Text;
  std::ostringstream Output;
  Output << toml::toml_formatter(Value);
  return Output.str();
}

/// Prompts Yes/No using a fit-content FTXUI button loop.
static bool confirm(const std::string &Message) {
  // ScreenInteractive::FitComponent sizes the dialog to its content; CatchEvent handles Esc/Ctrl+C.
  auto Screen = ftxui::ScreenInteractive::FitComponent();
  Screen.TrackMouse(false);
  Screen.ForceHandleCtrlC(false);
  bool Accepted = false;
  auto Yes = ftxui::Button("Yes", [&] {
    Accepted = true;
    Screen.Exit();
  });
  auto No = ftxui::Button("No", Screen.ExitLoopClosure());
  auto Buttons = ftxui::Container::Horizontal({No, Yes});
  auto View = ftxui::Renderer(Buttons, [&] {
    return ftxui::vbox({ftxui::paragraph(Message), ftxui::separator(),
                        Buttons->Render()}) |
           ftxui::border | ftxui::size(ftxui::WIDTH, ftxui::LESS_THAN, 78);
  });
  Screen.Loop(ftxui::CatchEvent(View, [&](ftxui::Event Event) {
    if (Event == ftxui::Event::Escape || Event == ftxui::Event::CtrlC) {
      Screen.Exit();
      return true;
    }
    return false;
  }));
  return Accepted;
}

/// Reads a single-line or multiline string via ftxui::Input; returns nullopt on Esc.
static std::optional<std::string> prompt(const std::string &Title,
                                         std::string Value = {},
                                         bool ForceMultiline = false) {
  auto Screen = ftxui::ScreenInteractive::FitComponent();
  Screen.TrackMouse(false);
  Screen.ForceHandleCtrlC(false);
  bool Accepted = false;
  ftxui::InputOption Options;
  const bool Multiline = ForceMultiline ||
                         Value.find('\n') != std::string::npos ||
                         Title.find("TOML") != std::string::npos;
  Options.multiline = Multiline;
  // Input::on_enter submits single-line prompts by exiting the ScreenInteractive loop.
  Options.on_enter = [&] {
    if (!Multiline) {
      Accepted = true;
      Screen.Exit();
    }
  };
  auto Input = ftxui::Input(&Value, Title, Options);
  auto Done = ftxui::Button("Apply", [&] {
    Accepted = true;
    Screen.Exit();
  });
  auto Cancel = ftxui::Button("Cancel", Screen.ExitLoopClosure());
  auto Controls = ftxui::Container::Vertical(
      {Input, ftxui::Container::Horizontal({Done, Cancel})});
  auto View = ftxui::Renderer(Controls, [&] {
    return ftxui::vbox({ftxui::paragraph(Title),
                        Input->Render() | ftxui::border |
                            ftxui::size(ftxui::HEIGHT, ftxui::LESS_THAN, 12),
                        ftxui::hbox({Done->Render(), Cancel->Render()})}) |
           ftxui::border | ftxui::size(ftxui::WIDTH, ftxui::LESS_THAN, 90);
  });
  Screen.Loop(ftxui::CatchEvent(View, [&](ftxui::Event Event) {
    if (Event == ftxui::Event::Escape || Event == ftxui::Event::CtrlC) {
      Screen.Exit();
      return true;
    }
    return false;
  }));
  return Accepted ? std::optional<std::string>(std::move(Value)) : std::nullopt;
}

/// Presents a scrollable ftxui::Menu list and returns the chosen index or -1.
static int select(const std::string &Title,
                  const std::vector<std::string> &Choices, bool Wrap = false,
                  int InitialSelection = 0) {
  if (Choices.empty())
    return -1;
  auto Screen = ftxui::ScreenInteractive::FitComponent();
  Screen.TrackMouse(false);
  Screen.ForceHandleCtrlC(false);
  int Selected =
      std::clamp(InitialSelection, 0, static_cast<int>(Choices.size()) - 1);
  int Result = -1;
  ftxui::MenuOption Options;
  if (Wrap)
    Options.entries_option.transform = [](const ftxui::EntryState &State) {
      auto Row = ftxui::paragraph(State.label);
      if (State.focused)
        Row |= ftxui::inverted;
      return Row;
    };
  // Menu + CatchEvent commits Selection on Enter and cancels on Esc.
  auto Menu = ftxui::Menu(&Choices, &Selected, Options);
  auto Controls = ftxui::CatchEvent(Menu, [&](ftxui::Event Event) {
    if (Event == ftxui::Event::Return) {
      Result = Selected;
      Screen.Exit();
      return true;
    }
    if (Event == ftxui::Event::Escape || Event == ftxui::Event::CtrlC) {
      Screen.Exit();
      return true;
    }
    return false;
  });
  auto View = ftxui::Renderer(Controls, [&] {
    auto View =
        ftxui::vbox({Wrap ? ftxui::paragraph(Title) : ftxui::text(Title),
                     Menu->Render() | ftxui::vscroll_indicator | ftxui::frame |
                         ftxui::size(ftxui::HEIGHT, ftxui::LESS_THAN, 22),
                     ftxui::text("Enter: Select   Esc: Cancel")}) |
        ftxui::border;
    if (Wrap)
      View |= ftxui::size(ftxui::WIDTH, ftxui::LESS_THAN, 90);
    return View;
  });
  Screen.Loop(View);
  return Result;
}

/// Displays read-only text in a modal select dialog.
static void showText(const std::string &Title, const std::string &Text) {
  std::vector<std::string> Lines;
  std::istringstream Input(Text);
  std::string Line;
  while (std::getline(Input, Line))
    Lines.push_back(Line);
  if (Lines.empty())
    Lines.emplace_back("(empty)");
  select(Title, Lines);
}

static toml::table instructionTemplate(const std::string &Operation) {
  toml::table Result{{"op", Operation}, {"label", ""}};
  if (Operation == "say" || Operation == "choose") {
    Result.insert("speaker", "");
    Result.insert("text", "Dialogue");
    if (Operation == "choose")
      Result.insert("options", toml::array{});
  } else if (Operation == "go_to")
    Result.insert("node_id", "");
  else if (Operation == "set") {
    Result.insert("key", "flag");
    Result.insert("value", false);
  } else if (Operation == "add") {
    Result.insert("key", "counter");
    Result.insert("amount", int64_t{1});
  } else if (Operation == "wait_event")
    Result.insert("event_id", "");
  else if (Operation == "emit") {
    Result.insert("action_id", "");
    Result.insert("arguments", toml::table{});
  } else if (Operation == "jump")
    Result.insert("target", "");
  else if (Operation == "branch") {
    Result.insert("test", toml::table{{"left", toml::table{{"bank", "flag"}}},
                                      {"operator", "eq"},
                                      {"right", true}});
    Result.insert("if_true", "");
    Result.insert("if_false", "");
  }
  return Result;
}

static const std::vector<std::string> Operations{
    "say",  "choose",     "set",  "add",   "branch",
    "jump", "wait_event", "emit", "go_to", "complete"};

static std::string unusedRecordID(const std::string &BaseID,
                                  const toml::array &ExistingRecords,
                                  const toml::table *Map) {
  std::set<std::string> ExistingIDs;
  for (const auto &Record : ExistingRecords)
    if (const auto ID = Record.at_path("id").value<std::string>())
      ExistingIDs.insert(*ID);
  if (BaseID == "model" && Map)
    if (const auto *Edges = (*Map)["edges"].as_array())
      for (const auto &Edge : *Edges)
        if (Edge.at_path("kind").value<std::string>() == "barrier")
          if (const auto ID = Edge.at_path("barrier_id").value<std::string>())
            ExistingIDs.insert(*ID);

  std::string Candidate = BaseID;
  for (size_t Suffix = 2; ExistingIDs.contains(Candidate); ++Suffix)
    Candidate = BaseID + "-" + std::to_string(Suffix);
  return Candidate;
}

static toml::table recordTemplate(const std::string &Category,
                                  const toml::array &ExistingRecords = {},
                                  const toml::table *Map = nullptr) {
  if (Category == "instructions") {
    const int Selected = select("Instruction", Operations);
    return Selected < 0 ? toml::table{}
                        : instructionTemplate(Operations[Selected]);
  }
  if (Category == "options")
    return toml::table{
        {"id", "choice"}, {"text", "Answer"}, {"target_node", ""}};
  if (Category == "resources")
    return toml::table{{"kind", "model"}, {"path", ""}};
  if (Category == "cells")
    return toml::table{{"q", 0}, {"r", 0}};
  if (Category == "edges")
    return toml::table{
        {"cell", toml::array{0, 0}}, {"side", "east"}, {"kind", "solid"}};
  if (Category == "materials")
    return toml::table{{"id", "material"},
                       {"tint", toml::array{1.0, 1.0, 1.0, 1.0}}};
  if (Category == "models")
    return toml::table{{"id", unusedRecordID("model", ExistingRecords, Map)},
                       {"model", ""},
                       {"cell", toml::array{0, 0}},
                       {"offset", toml::array{0.0, 0.0, 0.0}}};
  if (Category == "markers" || Category == "cameras")
    return toml::table{
        {"id", unusedRecordID(Category == "markers" ? "marker" : "camera",
                              ExistingRecords, Map)},
        {"cell", toml::array{0, 0}},
        {"offset", toml::array{0.0, 0.0, 0.0}}};
  return {};
}

static bool recordArray(const toml::node &Value, std::string_view Name) {
  const auto *Array = Value.as_array();
  if (!Array)
    return false;
  if (Array->is_array_of_tables())
    return true;
  const std::array<std::string_view, 9> Names{
      "instructions", "options", "resources", "cells",  "edges",
      "materials",    "models",  "markers",   "cameras"};
  return Array->empty() &&
         std::find(Names.begin(), Names.end(), Name) != Names.end();
}

static bool editRecord(toml::table &Table, const std::string &Title,
                       const Session &Session, const std::string &StoryID);

/// Edits a TOML array of tables using a fullscreen FTXUI Menu loop.
static void editArray(toml::array &Array, const std::string &Title,
                      const Session &Session, const std::string &StoryID,
                      const toml::table *Map = nullptr) {
  // Uses ScreenInteractive::Fullscreen, ftxui::Menu, Renderer, and CatchEvent (e/a/d/u/r/Esc).
  auto Screen = ftxui::ScreenInteractive::Fullscreen();
  Screen.TrackMouse(false);
  Screen.ForceHandleCtrlC(false);
  int Selected = 0;
  std::vector<std::string> Labels;
  auto Refresh = [&] {
    Labels.clear();
    for (const auto &Entry : Array) {
      const auto ID = Entry.at_path("op").value<std::string>().value_or(
          Entry.at_path("id").value<std::string>().value_or(
              Entry.at_path("kind").value<std::string>().value_or("record")));
      Labels.push_back(ID + "  " +
                       Entry.at_path("text").value<std::string>().value_or(""));
    }
    Selected = std::clamp(Selected, 0,
                          std::max(0, static_cast<int>(Array.size()) - 1));
  };
  Refresh();
  auto Menu = ftxui::Menu(&Labels, &Selected);
  auto Edit = [&] {
    if (Selected < 0 || static_cast<size_t>(Selected) >= Array.size())
      return;
    Screen.WithRestoredIO([&] {
      if (auto *Table = Array.get(Selected)->as_table())
        editRecord(*Table, Title, Session, StoryID);
    })();
    Refresh();
  };
  auto Add = [&] {
    Screen.WithRestoredIO([&] {
      auto Value = recordTemplate(Title, Array, Map);
      if (!Value.empty() && editRecord(Value, Title, Session, StoryID))
        Array.push_back(std::move(Value));
    })();
    Refresh();
  };
  auto Remove = [&] {
    if (static_cast<size_t>(Selected) < Array.size())
      Array.erase(Array.begin() + Selected);
    Refresh();
  };
  auto Controls = ftxui::Container::Vertical(
      {Menu, ftxui::Container::Horizontal(
                 {ftxui::Button("Add", Add), ftxui::Button("Edit", Edit),
                  ftxui::Button("Remove", Remove),
                  ftxui::Button("Done", Screen.ExitLoopClosure())})});
  auto View = ftxui::Renderer(Controls, [&] {
    return ftxui::vbox(
               {ftxui::text(Title) | ftxui::bold, ftxui::separator(),
                Menu->Render() | ftxui::vscroll_indicator | ftxui::frame |
                    ftxui::flex,
                Controls->ChildAt(1)->Render(),
                ftxui::text(
                    "Enter: Edit   A: Add   Del: Remove   Esc: Done")}) |
           ftxui::border;
  });
  auto Root = ftxui::CatchEvent(View, [&](ftxui::Event Event) {
    if (Event == ftxui::Event::Escape || Event == ftxui::Event::CtrlC) {
      Screen.Exit();
      return true;
    }
    if (Event == ftxui::Event::Return && Menu->Focused()) {
      Edit();
      return true;
    }
    if (Event == ftxui::Event::Character('a') && Menu->Focused()) {
      Add();
      return true;
    }
    if (Event == ftxui::Event::Delete && Menu->Focused()) {
      Remove();
      return true;
    }
    if ((Event == ftxui::Event::Character('[') ||
         Event == ftxui::Event::Character(']')) &&
        static_cast<size_t>(Selected) < Array.size()) {
      const int Destination =
          Selected + (Event == ftxui::Event::Character('[') ? -1 : 1);
      if (Destination >= 0 && static_cast<size_t>(Destination) < Array.size()) {
        auto Copy = *Array.get(Selected)->as_table();
        Array.erase(Array.begin() + Selected);
        Array.insert(Array.begin() + Destination, std::move(Copy));
        Selected = Destination;
        Refresh();
      }
      return true;
    }
    return false;
  });
  Screen.Loop(Root);
}

/// Edits a TOML table's scalar, choice, and nested-array fields in a fullscreen FTXUI form.
static bool editRecord(toml::table &Table, const std::string &Title,
                       const Session &Session, const std::string &StoryID) {
  // Builds ftxui::Input controls inside Container::Vertical; Renderer highlights the active row.
  auto Screen = ftxui::ScreenInteractive::Fullscreen();
  Screen.TrackMouse(false);
  Screen.ForceHandleCtrlC(false);
  auto Draft = Table;

  struct Field {
    std::string Name;
    std::string Value;
    bool String = false;
    std::vector<std::string> Choices;
    int Selected = 0;
    ftxui::Component Control;
  };

  std::vector<Field> Fields;
  Fields.reserve(Draft.size());
  for (const auto &[Key, Value] : Draft) {
    if (Value.is_table() || recordArray(Value, Key.str()))
      continue;
    Field Entry;
    Entry.Name = std::string(Key.str());
    Entry.Value = scalarText(Value);
    Entry.String = Value.is_string();
    Fields.push_back(std::move(Entry));
  }
  ftxui::Components Controls;
  for (auto &Field : Fields) {
    if (Field.Name == "target_node" || Field.Name == "node_id")
      Field.Choices = Session.nodeIDs(StoryID);
    else if (Field.Name == "scene")
      Field.Choices = Session.sceneIDs();
    else if (Field.Name == "op")
      Field.Choices = Operations;
    else if (Field.Name == "type" && Title == "Tile")
      Field.Choices = {"ground", "water", "open"};
    else if (Field.Name == "kind" && Title == "Edge")
      Field.Choices = {"open", "solid", "barrier"};
    else if (Field.Name == "smoothness")
      Field.Choices = {"straight", "curved"};
    else if (Field.Name == "operator")
      Field.Choices = {"eq", "ne", "lt", "le", "gt", "ge"};
    else if (Field.Name == "kind" && Title == "resources")
      Field.Choices = {"image",        "model", "texture", "font",
                       "default_font", "audio", "shader",  "sprite"};
    else if (Field.Name == "model") {
      const fs::recursive_directory_iterator End;
      for (fs::recursive_directory_iterator Iterator(
               Session.ProjectData.AssetDirectory);
           Iterator != End; ++Iterator) {
        if (Iterator->is_symlink()) {
          Iterator.disable_recursion_pending();
          continue;
        }
        const auto Extension = Iterator->path().extension();
        if (Iterator->is_regular_file() &&
            (Extension == ".gltf" || Extension == ".glb"))
          Field.Choices.push_back(utf8(fs::relative(
              Iterator->path(), Session.ProjectData.AssetDirectory)));
      }
      if (Field.Value.empty() && !Field.Choices.empty())
        Field.Value = Field.Choices.front();
    }
    if (Field.Name == "scene" && !StoryID.empty()) {
      for (const auto &Scene :
           Parser::strings(Session.storyRecord(StoryID), "scene_ids"))
        if (std::find(Field.Choices.begin(), Field.Choices.end(), Scene) ==
            Field.Choices.end())
          Field.Choices.push_back(Scene);
    }
    if (!Field.Choices.empty()) {
      const auto Found =
          std::find(Field.Choices.begin(), Field.Choices.end(), Field.Value);
      if (Found == Field.Choices.end())
        Field.Choices.insert(Field.Choices.begin(), Field.Value);
      else
        Field.Selected = static_cast<int>(Found - Field.Choices.begin());
      Field.Control = ftxui::Dropdown(&Field.Choices, &Field.Selected);
    } else
      Field.Control = ftxui::Input(&Field.Value, Field.Name);
    Controls.push_back(Field.Control);
  }
  for (auto &[Key, Value] : Draft) {
    if (auto *Nested = Value.as_table()) {
      Controls.push_back(
          ftxui::Button("Edit " + std::string(Key.str()),
                        [&, Nested, Name = std::string(Key.str())] {
                          Screen.WithRestoredIO([&] {
                            editRecord(*Nested, Name, Session, StoryID);
                          })();
                        }));
    } else if (auto *Array = Value.as_array();
               Array && recordArray(Value, Key.str())) {
      Controls.push_back(
          ftxui::Button("Edit " + std::string(Key.str()),
                        [&, Array, Name = std::string(Key.str())] {
                          Screen.WithRestoredIO([&] {
                            editArray(*Array, Name, Session, StoryID);
                          })();
                        }));
    }
  }
  std::string Problem;
  bool Accepted = false;
  auto StoreFields = [&] {
    for (const auto &Field : Fields) {
      const auto Value =
          Field.Choices.empty() ? Field.Value : Field.Choices[Field.Selected];
      if (Field.String)
        Draft.insert_or_assign(Field.Name, Value);
      else if (Value.empty())
        Draft.erase(Field.Name);
      else {
        const auto Parsed = toml::parse("value = " + Value);
        Draft.insert_or_assign(Field.Name, *Parsed.get("value"));
      }
    }
  };
  auto Apply = ftxui::Button("Apply", [&] {
    const auto Result = guard([&]() -> Error {
      StoreFields();
      const auto OldOperation = Table["op"].value<std::string>();
      const auto NewOperation = Draft["op"].value<std::string>();
      if (OldOperation && NewOperation && OldOperation != NewOperation) {
        const auto Label = Draft["label"].value<std::string>();
        auto Replacement = instructionTemplate(*NewOperation);
        for (const auto &[Key, Value] : Draft)
          if (Replacement.contains(Key.str()))
            Replacement.insert_or_assign(Key, Value);
        Draft = std::move(Replacement);
        if (Label)
          Draft.insert_or_assign("label", *Label);
      }
      if (Title == "resources" && Draft["kind"].value<std::string>() !=
                                      Table["kind"].value<std::string>()) {
        const auto Kind = Draft["kind"].value<std::string>().value_or("");
        const auto Path = Draft["path"].value<std::string>().value_or("");
        Draft = toml::table{{"kind", Kind}};
        if (Kind == "default_font")
          Draft.insert("face", "lexend_regular");
        else
          Draft.insert("path", Path);
        if (Kind == "shader")
          Draft.insert("stage", "fragment");
      }
      Table = Draft;
      Accepted = true;
      Screen.Exit();
      return Error::success();
    });
    if (Result)
      Problem = Result.toString();
  });
  auto Raw = ftxui::Button("Edit record as TOML / add optional fields", [&] {
    Screen.WithRestoredIO([&] {
      auto Stored = guard([&]() -> Error {
        StoreFields();
        return Error::success();
      });
      if (Stored) {
        Problem = Stored.toString();
        return;
      }
      const auto Value = prompt("Record TOML", tomlText(Draft));
      if (!Value)
        return;
      // Serialize all modified TOML documents atomically; Session::save restores on failure.
      auto Result = guard([&]() -> Error {
        Table = toml::parse(*Value);
        Accepted = true;
        Screen.Exit();
        return Error::success();
      });
      if (Result)
        Problem = Result.toString();
    })();
  });
  Controls.push_back(Raw);
  if (Title == "options" && !Draft.contains("available_when"))
    Controls.push_back(ftxui::Button("Add availability condition", [&] {
      Screen.WithRestoredIO([&] {
        auto Condition = toml::table{{"left", toml::table{{"bank", "flag"}}},
                                     {"operator", "eq"},
                                     {"right", true}};
        if (editRecord(Condition, "available_when", Session, StoryID))
          Draft.insert_or_assign("available_when", std::move(Condition));
      })();
    }));
  Controls.push_back(Apply);
  Controls.push_back(ftxui::Button("Cancel", Screen.ExitLoopClosure()));
  auto Container = ftxui::Container::Vertical(Controls);
  auto View = ftxui::Renderer(Container, [&] {
    ftxui::Elements Rows{ftxui::text(Title) | ftxui::bold, ftxui::separator()};
    for (const auto &Field : Fields)
      Rows.push_back(
          ftxui::hbox({ftxui::text(Field.Name + ": ") |
                           ftxui::size(ftxui::WIDTH, ftxui::EQUAL, 20),
                       Field.Control->Render() | ftxui::flex}) |
          ftxui::border);
    for (size_t I = Fields.size(); I < Controls.size(); ++I)
      Rows.push_back(Controls[I]->Render());
    Rows.push_back(ftxui::paragraph(Problem));
    return ftxui::vbox(std::move(Rows)) | ftxui::vscroll_indicator |
           ftxui::frame | ftxui::border;
  });
  Screen.Loop(ftxui::CatchEvent(View, [&](ftxui::Event Event) {
    if (Event == ftxui::Event::Escape || Event == ftxui::Event::CtrlC) {
      Screen.Exit();
      return true;
    }
    return false;
  }));
  return Accepted;
}

static bool saveSession(Session &Session) {
  if (!Session.dirty())
    return true;
  if (!Session.RewriteAccepted) {
    if (!confirm(
            "Saving normalizes edited TOML and may remove its comments. Continue?"))
      return false;
    Session.RewriteAccepted = true;
  }
  // Serialize all modified TOML documents atomically; Session::save restores on failure.
  auto Result = guard([&]() -> Error {
    Session.save();
    return Error::success();
  });
  if (Result) {
    Session.Status = "Save incomplete: " + Result.toString();
    return false;
  }
  return true;
}

static std::string validateDraft(Session &Session, size_t MapIndex,
                                 const std::string &StoryID) {
  std::ostringstream Output;
  if (!StoryID.empty()) {
    const auto &Record = Session.storyRecord(StoryID);
    auto Options = take(makeStoryCompileOptions(
        Session.ProjectData, findStory(Session.ProjectData, StoryID)));
    Options.StartNodeID =
        Record["start_node"].value<std::string>().value_or("");
    Options.SceneIDs = Parser::strings(Record, "scene_ids");
    for (const auto &SceneID : Session.sceneIDs())
      Options.SceneIDs.push_back(SceneID);
    Options.ActionIDs = Parser::strings(Record, "action_ids");
    Options.Chapters = Session.chapters(StoryID);
    std::vector<StorySource> Sources;
    for (const auto &File : Session.Documents)
      if (File.Active && !File.Catalog && File.StoryID == StoryID)
        Sources.push_back({File.Path, tomlText(File.Table)});
    const auto Compiled = compileStory(Sources, Options);
    for (const auto &Entry : Compiled.Diagnostics)
      Output << Entry.Source.Path << ':' << Entry.Source.Line << ": "
             << Entry.Message << '\n';
    if (Compiled.Output)
      Output
          << "Story structurally valid. C++ action behavior was not checked.\n";
  } else {
    auto Content =
        take(vfs::FileSystem::create({{{vfs::MountKind::Directory,
                                        Session.ProjectData.AssetDirectory,
                                        {}}}}));
    const auto &File = Session.Documents[MapIndex];
    const auto ID = File.Table["id"].value<std::string>().value_or("");
    const auto Compiled =
        compileHexMap({File.Path, tomlText(File.Table)}, *Content,
                      {ID, take(vfs::Path::parse("maps/preview.thex"))});
    for (const auto &Entry : Compiled.Diagnostics)
      Output << utf8(Entry.Source) << ':' << Entry.Line << ": " << Entry.Message
             << '\n';
    if (Compiled.Output)
      Output << "Map valid.\n";
  }
  return Output.str();
}

static toml::array &records(toml::table &Table, const std::string &Name) {
  if (!Table.contains(Name))
    Table.insert(Name, toml::array{});
  auto *Array = Table[Name].as_array();
  if (!Array)
    fail(Name + " must be an array");
  return *Array;
}

static toml::table *findTile(toml::table &Map, int Q, int R) {
  if (auto *Cells = Map.at_path("cells").as_array())
    for (auto &Cell : *Cells)
      if (Cell.at_path("q").value<int64_t>() == Q &&
          Cell.at_path("r").value<int64_t>() == R)
        return Cell.as_table();
  return nullptr;
}

static bool validName(const std::string &Name) {
  return !Name.empty() &&
         std::all_of(Name.begin(), Name.end(), [](unsigned char Character) {
           return std::isalnum(Character) || Character == '_' ||
                  Character == '-';
         });
}

namespace {
using MapEdgeKey = std::tuple<int32_t, int32_t, scene::HexSide>;
using MapVertex = std::pair<int64_t, int64_t>;

constexpr std::array<scene::HexCoordinate, 19> MapPlacementSubtiles{{{0, -2},
                                                                     {1, -2},
                                                                     {2, -2},
                                                                     {-1, -1},
                                                                     {0, -1},
                                                                     {1, -1},
                                                                     {2, -1},
                                                                     {-2, 0},
                                                                     {-1, 0},
                                                                     {0, 0},
                                                                     {1, 0},
                                                                     {2, 0},
                                                                     {-2, 1},
                                                                     {-1, 1},
                                                                     {0, 1},
                                                                     {1, 1},
                                                                     {-2, 2},
                                                                     {-1, 2},
                                                                     {0, 2}}};

struct MapLine {
  scene::HexEdge Edge;
  MapVertex A;
  MapVertex B;
  scene::HexBoundaryKind Kind = scene::HexBoundaryKind::Open;
  scene::HexSmoothness Smoothness = scene::HexSmoothness::Straight;
  bool Interior = false;
};

enum class MapEditorResult { Close, SelectScene };

/// Tracks pan offset in integer hex-canvas units and keeps the cursor in view.
struct MapViewport {
  int64_t X = 0;
  int64_t Y = 0;
  int Width = 0;
  int Height = 0;

  void keepVisible(MapVertex Minimum, MapVertex Maximum) {
    auto Adjust = [](int64_t &Center, int Size, int64_t Low, int64_t High) {
      const int Margin = Size >= 10 ? 1 : 0;
      if (High - Low + 2LL * Margin >= Size) {
        Center = (Low + High) / 2;
        return;
      }
      const auto Start = Center - Size / 2;
      if (Low < Start + Margin)
        Center -= Start + Margin - Low;
      else if (High >= Start + Size - Margin)
        Center += High - (Start + Size - Margin - 1);
    };
    Adjust(X, Width, Minimum.first, Maximum.first);
    Adjust(Y, Height, Minimum.second, Maximum.second);
  }

  std::pair<int, int> screenPoint(MapVertex Point) const {
    return {static_cast<int>(
                std::clamp<int64_t>(Point.first - X, -1000000, 1000000)) +
                Width / 2,
            static_cast<int>(
                std::clamp<int64_t>(Point.second - Y, -1000000, 1000000)) +
                Height / 2};
  }
};
} // namespace

// Integer lattice (6q + 3r, 3r) maps axial hexes and vertices onto Canvas cells without drift.
static MapEdgeKey mapEdgeKey(scene::HexEdge Edge) {
  return {Edge.Cell.Q, Edge.Cell.R, Edge.Side};
}

static MapVertex mapVertex(scene::HexCoordinate Cell, unsigned Corner) {
  constexpr int X[6] = {1, 0, -1, -1, 0, 1};
  constexpr int Y[6] = {1, 2, 1, -1, -2, -1};
  return {3 * (2LL * Cell.Q + Cell.R + X[Corner]), 3LL * Cell.R + Y[Corner]};
}

static std::optional<scene::HexCoordinate> mapTileAt(MapVertex Point) {
  const double R = static_cast<double>(Point.second) / 3;
  const double Q = static_cast<double>(Point.first) / 6 - R / 2;
  const double S = -Q - R;
  auto RoundedQ = static_cast<int64_t>(std::round(Q));
  auto RoundedR = static_cast<int64_t>(std::round(R));
  const auto RoundedS = static_cast<int64_t>(std::round(S));
  const double QError = std::abs(static_cast<double>(RoundedQ) - Q);
  const double RError = std::abs(static_cast<double>(RoundedR) - R);
  const double SError = std::abs(static_cast<double>(RoundedS) - S);
  if (QError > RError && QError > SError)
    RoundedQ = -RoundedR - RoundedS;
  else if (RError > SError)
    RoundedR = -RoundedQ - RoundedS;
  if (RoundedQ < std::numeric_limits<int32_t>::min() ||
      RoundedQ > std::numeric_limits<int32_t>::max() ||
      RoundedR < std::numeric_limits<int32_t>::min() ||
      RoundedR > std::numeric_limits<int32_t>::max())
    return {};
  return scene::HexCoordinate{static_cast<int32_t>(RoundedQ),
                              static_cast<int32_t>(RoundedR)};
}

static math::Vector3 mapSubtileOffset(const scene::HexLayout &Layout,
                                      scene::HexCoordinate Subtile) {
  const double Radius = double(Layout.Radius) / 5;
  return {static_cast<float>(std::sqrt(3.0) * Radius *
                             (double(Subtile.Q) + double(Subtile.R) / 2)),
          0, static_cast<float>(1.5 * Radius * Subtile.R)};
}

/// Draws the 19-subtile placement picker inside an FTXUI Canvas.
static void drawMapPlacementGrid(
    ftxui::Canvas &Surface, size_t SelectedSubtile,
    const std::array<std::vector<std::string>, 19> &Placements) {
  // Canvas pixels map 2x4 cell coordinates for Braille/block drawing.
  const int ScaleX = std::min(2, (Surface.width() - 1) / 30);
  const int ScaleY = std::min(4, (Surface.height() - 1) / 16);
  if (ScaleX < 1 || ScaleY < 1) {
    Surface.DrawText(0, 0, "Enlarge terminal to view subtiles.");
    return;
  }
  auto ScreenPoint = [&](MapVertex Point) {
    return std::pair{
        Surface.width() / 2 + static_cast<int>(Point.first) * ScaleX,
        Surface.height() / 2 + static_cast<int>(Point.second) * ScaleY};
  };
  for (int Y = 0; Y < Surface.height(); Y += 4)
    for (int X = 0; X < Surface.width(); X += 2) {
      const MapVertex Point{static_cast<int64_t>(std::round(
                                double(X - Surface.width() / 2) / ScaleX)),
                            static_cast<int64_t>(std::round(
                                double(Y - Surface.height() / 2) / ScaleY))};
      const auto Subtile = mapTileAt(Point);
      if (!Subtile)
        continue;
      const auto Found = std::find(MapPlacementSubtiles.begin(),
                                   MapPlacementSubtiles.end(), *Subtile);
      if (Found == MapPlacementSubtiles.end())
        continue;
      const auto Index =
          static_cast<size_t>(Found - MapPlacementSubtiles.begin());
      auto Background = ftxui::Color::RGB(65, 25, 25);
      if (Index == SelectedSubtile)
        Background = ftxui::Color::RGB(20, 75, 90);
      else if (!Placements[Index].empty())
        Background = ftxui::Color::RGB(20, 75, 35);
      Surface.DrawText(X, Y, " ", [&](ftxui::Cell &Pixel) {
        Pixel.background_color = Background;
      });
    }
  auto DrawHex = [&](size_t Index, ftxui::Color Foreground, bool Selected) {
    for (unsigned Corner = 0; Corner < 6; ++Corner) {
      const auto A =
          ScreenPoint(mapVertex(MapPlacementSubtiles[Index], Corner));
      const auto B =
          ScreenPoint(mapVertex(MapPlacementSubtiles[Index], (Corner + 1) % 6));
      Surface.DrawPointLine(A.first, A.second, B.first, B.second,
                            [&](ftxui::Cell &Pixel) {
                              Pixel.foreground_color = Foreground;
                              Pixel.bold = Selected;
                            });
    }
  };
  for (size_t Index = 0; Index < MapPlacementSubtiles.size(); ++Index)
    DrawHex(Index, ftxui::Color::RGB(110, 120, 135), false);
  DrawHex(SelectedSubtile, ftxui::Color::RGB(110, 235, 250), true);
  for (size_t Index = 0; Index < MapPlacementSubtiles.size(); ++Index) {
    const auto Subtile = MapPlacementSubtiles[Index];
    const auto Center =
        ScreenPoint({6LL * Subtile.Q + 3LL * Subtile.R, 3LL * Subtile.R});
    const auto Label = Placements[Index].empty()
                           ? std::string(".")
                           : std::to_string(Placements[Index].size());
    Surface.DrawText(
        Center.first, Center.second, Label, [&](ftxui::Cell &Pixel) {
          Pixel.foreground_color = ftxui::Color::White;
          Pixel.bold = Index == SelectedSubtile || !Placements[Index].empty();
        });
  }
}

static scene::HexEdge mapRecordEdge(const toml::table &Record) {
  const auto *Cell = Record["cell"].as_array();
  if (!Cell || Cell->size() != 2)
    fail("invalid edge coordinate");
  const std::array<std::string_view, 6> Names{
      "east", "north_east", "north_west", "west", "south_west", "south_east"};
  const auto Name = Record["side"].value<std::string>().value_or("");
  const auto *Side = std::find(Names.begin(), Names.end(), Name);
  if (Side == Names.end())
    fail("invalid edge side");
  return take(scene::canonicalEdge(
      {{Cell->get(0)->value<int32_t>().value_or(0),
        Cell->get(1)->value<int32_t>().value_or(0)},
       static_cast<scene::HexSide>(Side - Names.begin())}));
}

static std::vector<size_t> mapPerimeterOpenings(const toml::table &Map) {
  std::set<std::pair<int32_t, int32_t>> Occupied;
  if (const auto *Tiles = Map["cells"].as_array())
    for (const auto &Tile : *Tiles)
      Occupied.emplace(Tile.at_path("q").value<int32_t>().value_or(0),
                       Tile.at_path("r").value<int32_t>().value_or(0));
  std::vector<size_t> Openings;
  if (const auto *Edges = Map["edges"].as_array())
    for (size_t I = 0; I < Edges->size(); ++I) {
      const auto &Record = *Edges->get(I)->as_table();
      if (Record["kind"].value<std::string>().value_or("solid") == "solid")
        continue;
      const auto Edge = mapRecordEdge(Record);
      const auto Other = take(scene::neighbour(Edge.Cell, Edge.Side));
      if (Occupied.contains({Edge.Cell.Q, Edge.Cell.R}) !=
          Occupied.contains({Other.Q, Other.R}))
        Openings.push_back(I);
    }
  return Openings;
}

static void closeMapPerimeter(toml::table &Map,
                              std::span<const size_t> Openings) {
  auto &Edges = *Map["edges"].as_array();
  for (const auto I : Openings) {
    auto &Record = *Edges.get(I)->as_table();
    Record.insert_or_assign("kind", "solid");
    Record.erase("barrier_id");
    Record.erase("initially_open");
  }
}

/// Renders the active HexMap layer, lower-layer ghosting, edges, and cursor on an FTXUI Canvas.
static void
drawMapGrid(ftxui::Canvas &Surface, MapViewport &Viewport,
            scene::HexCoordinate SelectedTile, const MapEdgeKey &SelectedLine,
            bool LineMode,
            const std::set<std::pair<int32_t, int32_t>> &Occupied,
            const std::set<std::pair<int32_t, int32_t>> &WaterTiles,
            const std::set<std::pair<int32_t, int32_t>> &OpenTiles,
            const std::set<std::pair<int32_t, int32_t>> &LowerOccupied,
            const std::map<MapEdgeKey, MapLine> &Lines) {
  Viewport.Width = Surface.width() / 2;
  Viewport.Height = Surface.height() / 4;
  if (Viewport.Width <= 0 || Viewport.Height <= 0)
    return;
  MapVertex Minimum{6LL * SelectedTile.Q + 3LL * SelectedTile.R - 3,
                    3LL * SelectedTile.R - 2};
  MapVertex Maximum{Minimum.first + 6, Minimum.second + 4};
  if (LineMode) {
    const auto &Line = Lines.at(SelectedLine);
    Minimum = {std::min(Line.A.first, Line.B.first),
               std::min(Line.A.second, Line.B.second)};
    Maximum = {std::max(Line.A.first, Line.B.first),
               std::max(Line.A.second, Line.B.second)};
  }
  Viewport.keepVisible(Minimum, Maximum);
  const auto Left = Viewport.X - Viewport.Width / 2;
  const auto Top = Viewport.Y - Viewport.Height / 2;
  for (int Y = 0; Y < Viewport.Height; ++Y)
    for (int X = 0; X < Viewport.Width; ++X) {
      const auto Tile = mapTileAt({Left + X, Top + Y});
      const bool Present = Tile && Occupied.contains({Tile->Q, Tile->R});
      const bool Water = Tile && WaterTiles.contains({Tile->Q, Tile->R});
      const bool Open = Tile && OpenTiles.contains({Tile->Q, Tile->R});
      const bool Lower = Tile && LowerOccupied.contains({Tile->Q, Tile->R});
      const auto Background = Water     ? ftxui::Color::RGB(20, 45, 90)
                              : Open    ? ftxui::Color::RGB(25, 80, 90)
                              : Present ? ftxui::Color::RGB(20, 75, 35)
                              : Lower   ? ftxui::Color::RGB(45, 50, 40)
                                        : ftxui::Color::RGB(75, 20, 20);
      Surface.DrawText(X * 2, Y * 4, " ", [&](ftxui::Cell &Pixel) {
        Pixel.background_color = Background;
      });
    }
  for (const auto &[Q, R] : OpenTiles) {
    const auto Center = Viewport.screenPoint({6LL * Q + 3LL * R, 3LL * R});
    if (Center.first >= 0 && Center.first < Viewport.Width &&
        Center.second >= 0 && Center.second < Viewport.Height)
      Surface.DrawText(Center.first * 2, Center.second * 4, "O",
                       [&](ftxui::Cell &Pixel) {
                         Pixel.foreground_color = ftxui::Color::White;
                         Pixel.bold = true;
                       });
  }
  std::set<MapEdgeKey> VisibleEdges;
  const auto FirstR =
      static_cast<int64_t>(std::floor(static_cast<double>(Top - 2) / 3));
  const auto LastR = static_cast<int64_t>(
      std::ceil(static_cast<double>(Top + Viewport.Height + 2) / 3));
  for (int64_t R = FirstR; R <= LastR; ++R) {
    if (R < std::numeric_limits<int32_t>::min() ||
        R > std::numeric_limits<int32_t>::max())
      continue;
    const auto FirstQ = static_cast<int64_t>(
        std::floor(static_cast<double>(Left - 3 * R - 3) / 6));
    const auto LastQ = static_cast<int64_t>(
        std::ceil(static_cast<double>(Left + Viewport.Width - 3 * R + 3) / 6));
    for (int64_t Q = FirstQ; Q <= LastQ; ++Q) {
      if (Q < std::numeric_limits<int32_t>::min() ||
          Q > std::numeric_limits<int32_t>::max())
        continue;
      const scene::HexCoordinate Tile{static_cast<int32_t>(Q),
                                      static_cast<int32_t>(R)};
      for (unsigned I = 0; I < 6; ++I) {
        auto Edge =
            scene::canonicalEdge({Tile, static_cast<scene::HexSide>(I)});
        if (Edge)
          VisibleEdges.insert(mapEdgeKey(*Edge));
      }
    }
  }
  auto DrawEdge = [&](const MapEdgeKey &Key, ftxui::Color Foreground, bool Bold,
                      bool Dashed) {
    const scene::HexEdge Edge{{std::get<0>(Key), std::get<1>(Key)},
                              std::get<2>(Key)};
    const auto Index = static_cast<unsigned>(Edge.Side);
    const auto A = Viewport.screenPoint(mapVertex(Edge.Cell, (11 - Index) % 6));
    const auto B = Viewport.screenPoint(mapVertex(Edge.Cell, (12 - Index) % 6));
    auto Style = [&](ftxui::Cell &Pixel) {
      Pixel.foreground_color = Foreground;
      Pixel.bold = Bold;
    };
    if (!Dashed) {
      Surface.DrawPointLine(A.first * 2, A.second * 4, B.first * 2,
                            B.second * 4, Style);
      return;
    }
    const int DX = (B.first - A.first) * 2;
    const int DY = (B.second - A.second) * 4;
    const int Samples = std::max(std::abs(DX), std::abs(DY));
    for (int I = 0; I <= Samples; I += 3) {
      const int X =
          A.first * 2 + static_cast<int>(std::round(double(DX) * I / Samples));
      const int Y =
          A.second * 4 + static_cast<int>(std::round(double(DY) * I / Samples));
      Surface.DrawPoint(X, Y, true, Style);
    }
  };
  for (const auto &Key : VisibleEdges) {
    const auto Found = Lines.find(Key);
    const bool Solid = Found != Lines.end() &&
                       Found->second.Kind != scene::HexBoundaryKind::Open;
    DrawEdge(Key,
             Solid ? ftxui::Color::GrayLight : ftxui::Color::RGB(115, 100, 100),
             Solid, Found != Lines.end() && !Solid);
  }
  if (LineMode)
    DrawEdge(SelectedLine, ftxui::Color::White, true,
             Lines.at(SelectedLine).Kind == scene::HexBoundaryKind::Open);
  else
    for (unsigned I = 0; I < 6; ++I) {
      const auto Edge =
          scene::canonicalEdge({SelectedTile, static_cast<scene::HexSide>(I)});
      if (Edge)
        DrawEdge(mapEdgeKey(*Edge), ftxui::Color::White, true, false);
    }
}

static MapEdgeKey mapLineInDirection(
    const MapEdgeKey &Selected, const std::map<MapEdgeKey, MapLine> &Lines,
    const std::map<MapVertex, std::vector<MapEdgeKey>> &Junctions, int X,
    int Y) {
  const auto &Current = Lines.at(Selected);
  std::set<MapEdgeKey> Candidates;
  for (const auto Vertex : {Current.A, Current.B}) {
    const auto Found = Junctions.find(Vertex);
    if (Found != Junctions.end())
      Candidates.insert(Found->second.begin(), Found->second.end());
  }
  auto Next = Selected;
  double Best = -1;
  for (const auto &Key : Candidates) {
    if (Key == Selected)
      continue;
    const auto &Candidate = Lines.at(Key);
    const double DX =
        static_cast<double>(Candidate.A.first + Candidate.B.first -
                            Current.A.first - Current.B.first) *
        .5;
    const double DY =
        static_cast<double>(Candidate.A.second + Candidate.B.second -
                            Current.A.second - Current.B.second) *
        .5;
    const double Score = (DX * X + DY * Y) / std::hypot(DX, DY);
    if (Score > 0 && Score > Best) {
      Best = Score;
      Next = Key;
    }
  }
  if (Next != Selected)
    return Next;
  double Nearest = std::numeric_limits<double>::infinity();
  for (const auto &[Key, Candidate] : Lines) {
    if (Key == Selected || !Candidate.Interior)
      continue;
    const double DX =
        static_cast<double>(Candidate.A.first + Candidate.B.first -
                            Current.A.first - Current.B.first) *
        .5;
    const double DY =
        static_cast<double>(Candidate.A.second + Candidate.B.second -
                            Current.A.second - Current.B.second) *
        .5;
    const double Distance = DX * DX + DY * DY;
    if (DX * X + DY * Y > 0 && Distance < Nearest) {
      Nearest = Distance;
      Next = Key;
    }
  }
  return Next;
}

/// Runs the interactive fullscreen HexMap editor for a scene, supporting stacked [[layers]].
static MapEditorResult editMapScene(const Project &Project,
                                    const std::string &ID,
                                    const ToolSettings &Settings) {
  Session Session(Project);
  const auto SourcePath = findMap(Project, ID).Source;
  size_t DocumentIndex = 0;
  while (DocumentIndex < Session.Documents.size() &&
         Session.Documents[DocumentIndex].Path != SourcePath)
    ++DocumentIndex;
  if (DocumentIndex == Session.Documents.size())
    fail("map document missing");
  auto Map = [&]() -> toml::table & {
    return Session.Documents[DocumentIndex].Table;
  };
  int ActiveLayer = 0;
  auto ActiveMap = [&]() -> toml::table & {
    if (ActiveLayer <= 0)
      return Map();
    auto *Layers = Map()["layers"].as_array();
    if (!Layers || static_cast<size_t>(ActiveLayer - 1) >= Layers->size())
      return Map();
    return *Layers->get(static_cast<size_t>(ActiveLayer - 1))->as_table();
  };
  size_t RegistrationIndex = 0;
  const auto *Registrations =
      Session.Documents.front().Table["maps"].as_array();
  while (RegistrationIndex < Registrations->size() &&
         Registrations->get(RegistrationIndex)
                 ->at_path("scene_id")
                 .value<std::string>() != ID)
    ++RegistrationIndex;
  auto SceneID = [&] {
    return Session.Documents.front()
        .Table["maps"]
        .as_array()
        ->get(RegistrationIndex)
        ->at_path("scene_id")
        .value<std::string>()
        .value_or(ID);
  };
  auto Screen = ftxui::ScreenInteractive::Fullscreen();
  Screen.TrackMouse(false);
  Screen.ForceHandleCtrlC(false);
  scene::HexMapSource Source;
  std::map<MapEdgeKey, MapLine> Lines;
  std::map<MapVertex, std::vector<MapEdgeKey>> Junctions;
  std::set<std::pair<int32_t, int32_t>> Occupied;
  std::set<std::pair<int32_t, int32_t>> WaterTiles;
  std::set<std::pair<int32_t, int32_t>> OpenTiles;
  std::set<std::pair<int32_t, int32_t>> LowerOccupied;
  scene::HexCoordinate SelectedTile;
  MapEdgeKey SelectedLine;
  bool LineMode = false;
  MapViewport Viewport;
  MapEditorResult Result = MapEditorResult::Close;
  bool Initialized = false;
  std::unique_ptr<Process> Preview;
  const std::array<std::string, 6> SideNames{
      "east", "north_east", "north_west", "west", "south_west", "south_east"};

  auto Refresh = [&] {
    auto Parsed = parseHexMap({SourcePath, tomlText(Map())});
    if (!Parsed.Output)
      fail(Parsed.Diagnostics.front().Message);
    require(scene::validate(*Parsed.Output));
    Source = std::move(*Parsed.Output);
    Lines.clear();
    Junctions.clear();
    Occupied.clear();
    WaterTiles.clear();
    OpenTiles.clear();
    LowerOccupied.clear();
    if (ActiveLayer > static_cast<int>(Source.Layers.size()))
      ActiveLayer = static_cast<int>(Source.Layers.size());
    const auto &LayerCells =
        ActiveLayer == 0 ? Source.Cells : Source.Layers[ActiveLayer - 1].Cells;
    const auto &LayerEdges = ActiveLayer == 0
                                 ? Source.EdgeOverrides
                                 : Source.Layers[ActiveLayer - 1].EdgeOverrides;
    if (ActiveLayer > 0) {
      const auto &PrevCells = ActiveLayer == 1
                                  ? Source.Cells
                                  : Source.Layers[ActiveLayer - 2].Cells;
      for (const auto &Cell : PrevCells)
        LowerOccupied.emplace(Cell.Coordinate.Q, Cell.Coordinate.R);
    }
    for (const auto &Cell : LayerCells) {
      Occupied.emplace(Cell.Coordinate.Q, Cell.Coordinate.R);
      if (Cell.Type == scene::HexTileType::Water)
        WaterTiles.emplace(Cell.Coordinate.Q, Cell.Coordinate.R);
      else if (Cell.Type == scene::HexTileType::Open)
        OpenTiles.emplace(Cell.Coordinate.Q, Cell.Coordinate.R);
    }
    for (const auto &Cell : LayerCells)
      for (unsigned I = 0; I < 6; ++I) {
        const auto Side = static_cast<scene::HexSide>(I);
        const auto Edge = take(scene::canonicalEdge({Cell.Coordinate, Side}));
        const auto Other = take(scene::neighbour(Cell.Coordinate, Side));
        const unsigned Index = static_cast<unsigned>(Edge.Side);
        MapLine Line{Edge, mapVertex(Edge.Cell, (11 - Index) % 6),
                     mapVertex(Edge.Cell, (12 - Index) % 6)};
        Line.Kind = Occupied.contains({Other.Q, Other.R})
                        ? scene::HexBoundaryKind::Open
                        : scene::HexBoundaryKind::Solid;
        Line.Interior = Occupied.contains({Edge.Cell.Q, Edge.Cell.R}) &&
                        Occupied.contains({Other.Q, Other.R});
        Lines.insert_or_assign(mapEdgeKey(Edge), Line);
      }
    for (const auto &Override : LayerEdges) {
      const auto Edge = take(scene::canonicalEdge(Override.Edge));
      auto &Line = Lines.at(mapEdgeKey(Edge));
      Line.Kind = Override.Kind;
      Line.Smoothness = Override.Smoothness;
    }
    for (const auto &[Key, Line] : Lines) {
      if (!Line.Interior)
        continue;
      Junctions[Line.A].push_back(Key);
      Junctions[Line.B].push_back(Key);
    }
    if (!Initialized) {
      SelectedTile = Source.Cells.front().Coordinate;
      Viewport.X = 6LL * SelectedTile.Q + 3LL * SelectedTile.R;
      Viewport.Y = 3LL * SelectedTile.R;
      Initialized = true;
    }
    const auto Selected = Lines.find(SelectedLine);
    if (LineMode && (Selected == Lines.end() || !Selected->second.Interior))
      LineMode = false;
    if (!mapPerimeterOpenings(ActiveMap()).empty())
      Session.Status =
          "Perimeter openings restored. Saving requires border conversion.";
  };
  auto EnsureBorders = [&] {
    const auto Openings = mapPerimeterOpenings(ActiveMap());
    if (Openings.empty())
      return true;
    std::ostringstream Details;
    for (const auto Index : Openings) {
      const auto &Record =
          *ActiveMap()["edges"].as_array()->get(Index)->as_table();
      const auto Edge = mapRecordEdge(Record);
      Details << Edge.Cell.Q << "," << Edge.Cell.R << " "
              << SideNames[static_cast<unsigned>(Edge.Side)] << " : "
              << Record["kind"].value<std::string>().value_or("open");
      if (const auto Barrier = Record["barrier_id"].value<std::string>())
        Details << " [" << *Barrier << "]";
      Details << '\n';
    }
    showText("Perimeter edges to convert into walls", Details.str());
    if (!confirm(
            "Close these perimeter openings for this editor? Changes remain unsaved and undoable."))
      return false;
    Session.checkpoint();
    closeMapPerimeter(ActiveMap(), Openings);
    Refresh();
    Session.Status = "Perimeter walls converted. Save to keep changes.";
    return true;
  };
  auto Action = [&](const std::function<void()> &Function) {
    Screen.WithRestoredIO([&] {
      const auto Before = Session.snapshot();
      const auto Undo = Session.Undo;
      const auto Redo = Session.Redo;
      Session.Status.clear();
      // Serialize all modified TOML documents atomically; Session::save restores on failure.
      auto Result = guard([&]() -> Error {
        Function();
        Refresh();
        return Error::success();
      });
      if (Result) {
        Session.restore(Before);
        Session.Undo = Undo;
        Session.Redo = Redo;
        Refresh();
        Session.Status = Result.toString();
      }
    })();
  };
  auto CurrentEdge = [&]() -> toml::table * {
    const auto Edge = Lines.at(SelectedLine).Edge;
    auto *Edges = ActiveMap()["edges"].as_array();
    if (!Edges)
      return nullptr;
    for (auto &Record : *Edges) {
      const auto *Cell = Record.at_path("cell").as_array();
      if (!Cell || Cell->size() != 2)
        continue;
      const auto Name =
          Record.at_path("side").value<std::string>().value_or("");
      const auto *Found = std::find(SideNames.begin(), SideNames.end(), Name);
      if (Found == SideNames.end())
        continue;
      const auto Existing = take(scene::canonicalEdge(
          {{Cell->get(0)->value<int32_t>().value_or(0),
            Cell->get(1)->value<int32_t>().value_or(0)},
           static_cast<scene::HexSide>(Found - SideNames.begin())}));
      if (mapEdgeKey(Existing) == mapEdgeKey(Edge))
        return Record.as_table();
    }
    return nullptr;
  };
  auto StoreEdge = [&](toml::table Draft) {
    auto *Current = CurrentEdge();
    Session.checkpoint();
    if (Current)
      *Current = std::move(Draft);
    else
      records(ActiveMap(), "edges").push_back(std::move(Draft));
  };
  auto EdgeDraft = [&] {
    if (const auto *Current = CurrentEdge())
      return *Current;
    const auto &Line = Lines.at(SelectedLine);
    return toml::table{
        {"cell", toml::array{Line.Edge.Cell.Q, Line.Edge.Cell.R}},
        {"side", SideNames[static_cast<unsigned>(Line.Edge.Side)]},
        {"kind", Line.Kind == scene::HexBoundaryKind::Open ? "open" : "solid"},
        {"smoothness", "straight"}};
  };
  auto RemoveTile = [&] {
    Action([&] {
      if (LineMode)
        fail("switch to Tile mode to remove a tile");
      auto *Tile = findTile(ActiveMap(), SelectedTile.Q, SelectedTile.R);
      if (!Tile)
        return;
      const size_t LayerCount =
          ActiveLayer == 0 ? Source.Cells.size()
                           : Source.Layers[ActiveLayer - 1].Cells.size();
      if (LayerCount == 1)
        fail("a layer requires at least one tile");
      for (const auto *Name : {"models", "markers", "cameras"})
        for (const auto &Record : records(ActiveMap(), Name)) {
          const auto *Cell = Record.at_path("cell").as_array();
          if (Cell && Cell->size() == 2 &&
              Cell->get(0)->value<int32_t>() == SelectedTile.Q &&
              Cell->get(1)->value<int32_t>() == SelectedTile.R)
            fail("move or remove objects on the tile before deleting it");
        }
      Session.checkpoint();
      auto &Tiles = records(ActiveMap(), "cells");
      for (auto I = Tiles.begin(); I != Tiles.end(); ++I)
        if (I->as_table() == Tile) {
          Tiles.erase(I);
          break;
        }
      auto &Edges = records(ActiveMap(), "edges");
      for (auto I = Edges.begin(); I != Edges.end();) {
        const auto *Cell = I->at_path("cell").as_array();
        const auto Name = I->at_path("side").value<std::string>().value_or("");
        const auto *Side = std::find(SideNames.begin(), SideNames.end(), Name);
        const scene::HexCoordinate Owner{
            Cell->get(0)->value<int32_t>().value_or(0),
            Cell->get(1)->value<int32_t>().value_or(0)};
        const auto Other = take(scene::neighbour(
            Owner, static_cast<scene::HexSide>(Side - SideNames.begin())));
        if (!findTile(ActiveMap(), Owner.Q, Owner.R) &&
            !findTile(ActiveMap(), Other.Q, Other.R))
          I = Edges.erase(I);
        else
          ++I;
      }
      const auto Openings = mapPerimeterOpenings(ActiveMap());
      bool HasBarrier = false;
      for (const auto Index : Openings)
        HasBarrier = HasBarrier || records(ActiveMap(), "edges")
                                           .get(Index)
                                           ->at_path("kind")
                                           .value<std::string>() == "barrier";
      if (HasBarrier &&
          !confirm(
              "Removing this tile exposes a barrier. Convert exposed barriers to perimeter walls?"))
        fail("tile removal cancelled; barrier retained");
      if (!Openings.empty())
        closeMapPerimeter(ActiveMap(), Openings);
    });
  };
  auto TileTitle = [&] {
    return "Tile (" + std::to_string(SelectedTile.Q) + ", " +
           std::to_string(SelectedTile.R) + ")";
  };
  auto EditProperties = [&] {
    Action([&] {
      if (LineMode) {
        auto Draft = EdgeDraft();
        const auto Identity = mapRecordEdge(Draft);
        Draft.erase("cell");
        Draft.erase("side");
        if (!Draft.contains("smoothness"))
          Draft.insert("smoothness", "straight");
        if (editRecord(Draft, "Edge", Session, {})) {
          Draft.insert_or_assign("cell",
                                 toml::array{Identity.Cell.Q, Identity.Cell.R});
          Draft.insert_or_assign(
              "side", SideNames[static_cast<unsigned>(Identity.Side)]);
          StoreEdge(std::move(Draft));
        }
      } else {
        auto *Tile = findTile(ActiveMap(), SelectedTile.Q, SelectedTile.R);
        if (!Tile)
          fail("select an occupied tile to edit its properties");
        auto Draft = *Tile;
        Draft.erase("q");
        Draft.erase("r");
        if (!Draft.contains("type"))
          Draft.insert("type", "ground");
        if (!Draft.contains("height"))
          Draft.insert("height", 0.0);
        if (!Draft.contains("floor_material"))
          Draft.insert("floor_material", "");
        if (!editRecord(Draft, "Tile", Session, {}))
          return;
        if (Draft["floor_material"].value<std::string>() == "")
          Draft.erase("floor_material");
        Draft.insert_or_assign("q", SelectedTile.Q);
        Draft.insert_or_assign("r", SelectedTile.R);
        Session.checkpoint();
        *Tile = std::move(Draft);
      }
    });
  };
  auto PlaceObject = [&](const std::string &Category, const std::string &Title,
                         scene::HexCoordinate Subtile) {
    Action([&] {
      if (!findTile(ActiveMap(), SelectedTile.Q, SelectedTile.R))
        fail("select an existing tile first");
      const auto *ExistingRecords = Map()[Category].as_array();
      const toml::array EmptyRecords;
      auto Draft = recordTemplate(
          Category, ExistingRecords ? *ExistingRecords : EmptyRecords, &Map());
      Draft.insert_or_assign("cell",
                             toml::array{SelectedTile.Q, SelectedTile.R});
      const auto Offset = mapSubtileOffset(Source.Layout, Subtile);
      Draft.insert_or_assign("offset", toml::array{Offset.X, 0.0, Offset.Z});
      const auto Location = " | Subtile (" + std::to_string(Subtile.Q) + ", " +
                            std::to_string(Subtile.R) + ")";
      if (!editRecord(Draft, Title + " | " + TileTitle() + Location, Session,
                      {}))
        return;
      Session.checkpoint();
      records(ActiveMap(), Category).push_back(std::move(Draft));
    });
  };
  auto ManageObjects = [&](bool SelectedTileOnly) {
    Action([&] {
      if (!SelectedTileOnly) {
        const int Category =
            select("All scene objects", {"Models", "Markers", "Cameras"});
        if (Category < 0)
          return;
        const std::array<std::string, 3> Categories{"models", "markers",
                                                    "cameras"};
        const auto &Name = Categories[Category];
        const auto *Entries = ActiveMap()[Name].as_array();
        auto Draft = Entries ? *Entries : toml::array{};
        editArray(Draft, Name, Session, {}, &ActiveMap());
        if ((Entries && Draft == *Entries) || (!Entries && Draft.empty()))
          return;
        Session.checkpoint();
        records(ActiveMap(), Name) = std::move(Draft);
        return;
      }
      std::vector<std::string> Labels;
      std::vector<std::pair<std::string, size_t>> Objects;
      for (const auto *Category : {"models", "markers", "cameras"}) {
        const auto *Entries = ActiveMap()[Category].as_array();
        if (!Entries)
          continue;
        for (size_t Index = 0; Index < Entries->size(); ++Index) {
          const auto &Record = *Entries->get(Index)->as_table();
          const auto *Cell = Record["cell"].as_array();
          if (!Cell || Cell->size() != 2 ||
              Cell->get(0)->value<int32_t>() != SelectedTile.Q ||
              Cell->get(1)->value<int32_t>() != SelectedTile.R)
            continue;
          const std::string Kind =
              std::string_view(Category) == "models"    ? "Model"
              : std::string_view(Category) == "markers" ? "Marker"
                                                        : "Camera";
          Labels.push_back(Kind + ": " +
                           Record["id"].value<std::string>().value_or(""));
          Objects.emplace_back(Category, Index);
        }
      }
      const auto Title = "Objects on " + TileTitle();
      if (Objects.empty()) {
        showText(Title, "No objects on this tile.");
        return;
      }
      const int Selected = select(Title, Labels);
      if (Selected < 0)
        return;
      const int Operation =
          select(Labels[Selected], {"Edit", "Remove", "Back"});
      if (Operation < 0 || Operation == 2)
        return;
      const auto &[Category, Index] = Objects[Selected];
      auto &Entries = records(ActiveMap(), Category);
      if (Operation == 0) {
        auto Draft = *Entries.get(Index)->as_table();
        if (!editRecord(Draft, Labels[Selected] + " | " + TileTitle(), Session,
                        {}))
          return;
        Session.checkpoint();
        *Entries.get(Index)->as_table() = std::move(Draft);
      } else if (confirm("Remove " + Labels[Selected] + "?")) {
        Session.checkpoint();
        Entries.erase(Entries.begin() + Index);
      }
    });
  };
  auto TileMenu = [&] {
    size_t SelectedSubtile = MapPlacementSubtiles.size() / 2;
    int SelectedAction = 0;
    bool FocusGrid = true;
    while (Occupied.contains({SelectedTile.Q, SelectedTile.R})) {
      std::array<std::vector<std::string>, 19> Placements;
      for (const auto *Category : {"models", "markers", "cameras"}) {
        const auto *Entries = Map()[Category].as_array();
        if (!Entries)
          continue;
        for (const auto &Entry : *Entries) {
          const auto *Cell = Entry.at_path("cell").as_array();
          if (!Cell || Cell->size() != 2 ||
              Cell->get(0)->value<int32_t>() != SelectedTile.Q ||
              Cell->get(1)->value<int32_t>() != SelectedTile.R)
            continue;
          math::Vector3 Offset;
          if (const auto *Coordinates = Entry.at_path("offset").as_array();
              Coordinates && Coordinates->size() == 3) {
            Offset.X = Coordinates->get(0)->value<float>().value_or(0);
            Offset.Z = Coordinates->get(2)->value<float>().value_or(0);
          }
          size_t Nearest = 0;
          double Distance = std::numeric_limits<double>::infinity();
          for (size_t Index = 0; Index < MapPlacementSubtiles.size(); ++Index) {
            const auto Position =
                mapSubtileOffset(Source.Layout, MapPlacementSubtiles[Index]);
            const double DX = double(Offset.X) - Position.X;
            const double DZ = double(Offset.Z) - Position.Z;
            const double CandidateDistance = DX * DX + DZ * DZ;
            if (CandidateDistance < Distance) {
              Distance = CandidateDistance;
              Nearest = Index;
            }
          }
          Placements[Nearest].push_back(
              Entry.at_path("id").value<std::string>().value_or(""));
        }
      }
      int Choice = -1;
      Screen.WithRestoredIO([&] {
        // Nested ScreenInteractive::Fullscreen modal pairing a Menu action list with a subtile Canvas.
        auto PanelScreen = ftxui::ScreenInteractive::Fullscreen();
        PanelScreen.TrackMouse(false);
        PanelScreen.ForceHandleCtrlC(false);
        const std::vector<std::string> Choices{
            "Edit tile",    "Place model",          "Place marker",
            "Place camera", "Objects on this tile", "Remove tile"};
        auto Menu = ftxui::Menu(&Choices, &SelectedAction);
        auto Grid = ftxui::Renderer([&](bool) {
          return ftxui::canvas([&](ftxui::Canvas &Surface) {
                   drawMapPlacementGrid(Surface, SelectedSubtile, Placements);
                 }) |
                 ftxui::flex;
        });
        auto Controls = ftxui::Container::Horizontal({Menu, Grid});
        if (FocusGrid)
          Grid->TakeFocus();
        else
          Menu->TakeFocus();
        auto View = ftxui::Renderer(Controls, [&] {
          const auto Subtile = MapPlacementSubtiles[SelectedSubtile];
          std::ostringstream Details;
          Details << "Subtile (" << Subtile.Q << ", " << Subtile.R << ") | "
                  << Placements[SelectedSubtile].size() << " placements";
          std::ostringstream Names;
          for (const auto &Name : Placements[SelectedSubtile]) {
            if (Names.tellp() > 0)
              Names << ", ";
            Names << Name;
          }
          if (Placements[SelectedSubtile].empty())
            Names << "No placements here.";
          return ftxui::vbox(
              {ftxui::text(TileTitle()) | ftxui::bold,
               ftxui::hbox({ftxui::window(ftxui::text(Menu->Focused()
                                                          ? "Actions [Active]"
                                                          : "Actions"),
                                          Menu->Render()) |
                                ftxui::size(ftxui::WIDTH, ftxui::EQUAL, 27),
                            ftxui::window(ftxui::text(Grid->Focused()
                                                          ? "Placement [Active]"
                                                          : "Placement"),
                                          Grid->Render()) |
                                ftxui::flex}) |
                   ftxui::flex,
               ftxui::text(Details.str()), ftxui::text(Names.str()),
               ftxui::text(Session.Status),
               ftxui::text(
                   Grid->Focused()
                       ? "Arrows/hjkl: Move  Tab/Enter: Actions  Esc: Back"
                       : "Arrows/hjkl: Choose  Tab: Placement  Enter: Select  Esc: Back")});
        });
        PanelScreen.Loop(ftxui::CatchEvent(View, [&](ftxui::Event Event) {
          if (Event == ftxui::Event::Escape || Event == ftxui::Event::CtrlC) {
            PanelScreen.Exit();
            return true;
          }
          if (Event == ftxui::Event::Tab) {
            if (Grid->Focused())
              Menu->TakeFocus();
            else
              Grid->TakeFocus();
            return true;
          }
          if (Event == ftxui::Event::Return) {
            if (Grid->Focused())
              Menu->TakeFocus();
            else {
              Choice = SelectedAction;
              PanelScreen.Exit();
            }
            return true;
          }
          if (!Grid->Focused())
            return false;
          int X = 0;
          int Y = 0;
          if (Event == ftxui::Event::ArrowLeft ||
              Event == ftxui::Event::Character('h'))
            X = -1;
          else if (Event == ftxui::Event::ArrowRight ||
                   Event == ftxui::Event::Character('l'))
            X = 1;
          else if (Event == ftxui::Event::ArrowUp ||
                   Event == ftxui::Event::Character('k'))
            Y = -1;
          else if (Event == ftxui::Event::ArrowDown ||
                   Event == ftxui::Event::Character('j'))
            Y = 1;
          if (!X && !Y)
            return false;
          const auto Current = MapPlacementSubtiles[SelectedSubtile];
          size_t Next = SelectedSubtile;
          double Best = 0;
          for (unsigned Side = 0; Side < 6; ++Side) {
            const auto Candidate = take(
                scene::neighbour(Current, static_cast<scene::HexSide>(Side)));
            const auto Found = std::find(MapPlacementSubtiles.begin(),
                                         MapPlacementSubtiles.end(), Candidate);
            if (Found == MapPlacementSubtiles.end())
              continue;
            const double DX = 6.0 * (Candidate.Q - Current.Q) +
                              3.0 * (Candidate.R - Current.R);
            const double DY = 3.0 * (Candidate.R - Current.R);
            const double Score = (DX * X + DY * Y) / std::hypot(DX, DY);
            if (Score > Best) {
              Best = Score;
              Next = static_cast<size_t>(Found - MapPlacementSubtiles.begin());
            }
          }
          SelectedSubtile = Next;
          return true;
        }));
        FocusGrid = Grid->Focused();
      })();
      if (Choice < 0)
        return;
      const auto Subtile = MapPlacementSubtiles[SelectedSubtile];
      if (Choice == 0)
        EditProperties();
      else if (Choice == 1)
        PlaceObject("models", "Place model", Subtile);
      else if (Choice == 2)
        PlaceObject("markers", "Place marker", Subtile);
      else if (Choice == 3)
        PlaceObject("cameras", "Place camera", Subtile);
      else if (Choice == 4)
        ManageObjects(true);
      else if (Choice == 5)
        RemoveTile();
    }
  };
  auto Enter = [&] {
    if (!LineMode) {
      if (Occupied.contains({SelectedTile.Q, SelectedTile.R}))
        TileMenu();
      else
        Action([&] {
          Session.checkpoint();
          records(ActiveMap(), "cells")
              .push_back(toml::table{{"q", SelectedTile.Q},
                                     {"r", SelectedTile.R},
                                     {"type", "ground"},
                                     {"height", 0.0}});
        });
      return;
    }
    Action([&] {
      if (!Lines.at(SelectedLine).Interior)
        fail("perimeter walls are automatic");
      const auto Kind = Lines.at(SelectedLine).Kind;
      if (Kind == scene::HexBoundaryKind::Barrier &&
          !confirm("Convert this barrier to an ordinary open edge?"))
        return;
      auto Draft = EdgeDraft();
      Draft.insert_or_assign(
          "kind", Kind == scene::HexBoundaryKind::Open ? "solid" : "open");
      Draft.erase("barrier_id");
      Draft.erase("initially_open");
      StoreEdge(std::move(Draft));
    });
  };
  auto ManageMaterials = [&] {
    Action([&] {
      auto &Materials = records(Map(), "materials");
      std::vector<std::string> Labels;
      for (const auto &Material : Materials)
        Labels.push_back(
            Material.at_path("id").value<std::string>().value_or("(unnamed)"));
      Labels.push_back("+ Add material");
      const int Selected = select("Material", Labels);
      if (Selected < 0)
        return;
      const bool Adding = static_cast<size_t>(Selected) == Materials.size();
      auto Draft = Adding ? recordTemplate("materials")
                          : *Materials.get(Selected)->as_table();
      const auto OldID = Draft["id"].value<std::string>().value_or("");
      if (!editRecord(Draft, "Material", Session, {}))
        return;
      const auto NewID = Draft["id"].value<std::string>().value_or("");
      Session.checkpoint();
      if (Adding)
        Materials.push_back(std::move(Draft));
      else {
        *Materials.get(Selected)->as_table() = std::move(Draft);
        if (NewID != OldID) {
          if (!Map().contains("defaults"))
            Map().insert("defaults", toml::table{});
          if (auto *Defaults = Map()["defaults"].as_table())
            for (const auto *Field : {"floor_material", "wall_material"})
              if ((*Defaults)[Field].value<std::string>().value_or(
                      Field == std::string_view("floor_material")
                          ? "floor"
                          : "wall") == OldID)
                Defaults->insert_or_assign(Field, NewID);
          for (const auto *Category : {"cells", "edges"})
            for (auto &Record : records(Map(), Category))
              for (const auto *Field : {"floor_material", "material"})
                if (Record.at_path(Field).value<std::string>() == OldID)
                  Record.as_table()->insert_or_assign(Field, NewID);
        }
      }
    });
  };
  auto SceneSettings = [&] {
    int Choice = -1;
    Screen.WithRestoredIO([&] {
      Choice = select("Scene settings", {"Materials", "Grid and defaults",
                                         "Default camera", "Rename scene"});
    })();
    if (Choice < 0)
      return;
    if (Choice == 0) {
      ManageMaterials();
      return;
    }
    Action([&] {
      if (Choice == 1) {
        toml::table Draft;
        Draft.insert(
            "layout",
            toml::table{{"radius", Source.Layout.Radius},
                        {"origin", toml::array{Source.Layout.Origin.X,
                                               Source.Layout.Origin.Y,
                                               Source.Layout.Origin.Z}}});
        Draft.insert(
            "defaults",
            toml::table{{"floor_material", Source.Defaults.FloorMaterial},
                        {"wall_material", Source.Defaults.WallMaterial},
                        {"wall_height", Source.Defaults.WallHeight},
                        {"wall_thickness", Source.Defaults.WallThickness}});
        for (const auto *Name : {"layout", "defaults"})
          if (const auto *Properties = Map()[Name].as_table())
            for (const auto &[Key, Value] : *Properties)
              Draft[Name].as_table()->insert_or_assign(Key, Value);
        if (!editRecord(Draft, "Grid and defaults", Session, {}))
          return;
        Session.checkpoint();
        for (const auto &[Key, Value] : Draft)
          Map().insert_or_assign(Key, Value);
      } else if (Choice == 2) {
        std::vector<std::string> Cameras{"No default camera"};
        int SelectedCamera = 0;
        for (const auto &Camera : Source.Cameras) {
          Cameras.push_back(Camera.ID);
          if (Source.DefaultCameraID == Camera.ID)
            SelectedCamera = static_cast<int>(Cameras.size()) - 1;
        }
        const int Selected =
            select("Default camera", Cameras, false, SelectedCamera);
        if (Selected < 0)
          return;
        Session.checkpoint();
        if (Selected == 0)
          Map().erase("default_camera");
        else
          Map().insert_or_assign("default_camera", Cameras[Selected]);
      } else if (Choice == 3) {
        const auto Name = prompt("Scene ID", SceneID());
        if (!Name || *Name == SceneID())
          return;
        if (!validName(*Name))
          fail("invalid scene ID");
        Session.checkpoint();
        Session.renameScene(SceneID(), *Name);
      }
    });
  };
  auto OpenPreview = [&] {
    Arguments Args;
    Args.Action = Command::MapPreview;
    Args.Subject = SceneID();
    Args.ProjectDirectory = Project.Directory;
    Args.ExplicitProject = true;
    Args.ConfigurationFile = Settings.ConfigurationOverride;
    if (Preview)
      require(Preview->close());
    Preview = take(startPreview(Args));
    Session.Status = "Starting preview. Valid saves restart it.";
  };
  auto SaveChanges = [&](bool RestartPreview) {
    if (!EnsureBorders() || !saveSession(Session))
      return false;
    if (RestartPreview && Preview &&
        validateDraft(Session, DocumentIndex, {}).find("Map valid.") !=
            std::string::npos)
      OpenPreview();
    Session.Status = "Saved.";
    return true;
  };
  auto Save = [&] { Action([&] { SaveChanges(true); }); };
  auto ShowPreview = [&] {
    Action([&] {
      const auto Validation = validateDraft(Session, DocumentIndex, {});
      if (Validation.find("Map valid.") == std::string::npos) {
        showText("Map validation", Validation);
        return;
      }
      if (SaveChanges(false))
        OpenPreview();
    });
  };
  auto Leave = [&](MapEditorResult Destination) {
    Screen.WithRestoredIO([&] {
      if (Session.dirty()) {
        const int Choice =
            select("Unsaved changes", {"Save", "Discard", "Cancel"});
        if (Choice < 0 || Choice == 2)
          return;
        if (Choice == 0) {
          bool Saved = false;
          auto Failure = guard([&]() -> Error {
            Saved = SaveChanges(true);
            return Error::success();
          });
          if (Failure || !Saved) {
            if (Failure)
              Session.Status = Failure.toString();
            return;
          }
        }
      }
      Result = Destination;
      Screen.Exit();
    })();
  };
  auto Menu = [&] {
    int Choice = -1;
    Screen.WithRestoredIO([&] {
      std::vector<std::string> Choices{"Save",
                                       "Undo",
                                       "Redo",
                                       "Save and preview",
                                       "All scene objects",
                                       "Scene settings",
                                       "Add upper layer",
                                       "Validate map",
                                       "Switch scene",
                                       "Close editor"};
      if (ActiveLayer > 0)
        Choices.insert(Choices.begin() + 7, "Remove current layer");
      if (LineMode)
        Choices.insert(Choices.begin(), "Selected edge settings");
      Choice = select("Map menu", Choices);
    })();
    if (Choice < 0)
      return;
    if (LineMode) {
      if (Choice == 0) {
        EditProperties();
        return;
      }
      --Choice;
    }
    if (Choice == 0)
      Save();
    else if (Choice == 1)
      Action([&] { Session.undo(); });
    else if (Choice == 2)
      Action([&] { Session.redo(); });
    else if (Choice == 3)
      ShowPreview();
    else if (Choice == 4)
      ManageObjects(false);
    else if (Choice == 5)
      SceneSettings();
    else if (Choice == 6)
      Action([&] {
        const float PrevElev =
            Source.Layers.empty() ? 0.0f : Source.Layers.back().Elevation;
        const float PrevWall = Source.Layers.empty()
                                   ? Source.Defaults.WallHeight
                                   : Source.Layers.back().WallHeight.value_or(
                                         Source.Defaults.WallHeight);
        toml::table NewLayer{
            {"elevation", static_cast<double>(PrevElev + PrevWall + 0.2f)},
            {"cells", toml::array{toml::table{{"q", SelectedTile.Q},
                                              {"r", SelectedTile.R},
                                              {"type", "ground"},
                                              {"height", 0.0}}}}};
        Session.checkpoint();
        records(Map(), "layers").push_back(std::move(NewLayer));
        ActiveLayer = static_cast<int>(records(Map(), "layers").size());
      });
    else if (ActiveLayer > 0 && Choice == 7)
      Action([&] {
        if (!confirm("Remove layer " + std::to_string(ActiveLayer) + "?"))
          return;
        Session.checkpoint();
        auto &Layers = records(Map(), "layers");
        Layers.erase(Layers.begin() + (ActiveLayer - 1));
        if (Layers.empty())
          Map().erase("layers");
        --ActiveLayer;
      });
    else {
      const int Adjusted = ActiveLayer > 0 ? Choice - 1 : Choice;
      if (Adjusted == 7)
        Action([&] {
          showText("Map validation", validateDraft(Session, DocumentIndex, {}));
        });
      else if (Adjusted == 8)
        Leave(MapEditorResult::SelectScene);
      else if (Adjusted == 9)
        Leave(MapEditorResult::Close);
    }
  };
  Refresh();
  if (!EnsureBorders())
    return MapEditorResult::SelectScene;
  // Root FTXUI Renderer composing header (layer/elevation), drawMapGrid Canvas, status, and hints.
  auto View = ftxui::Renderer([&] {
    if (Preview) {
      auto Exit = Preview->poll();
      if (!Exit) {
        Session.Status = Exit.takeError().toString();
        Preview.reset();
      } else if (*Exit) {
        Session.Status = "Preview exited " + std::to_string((*Exit)->ExitCode) +
                         ": " + (*Exit)->Output;
        Preview.reset();
      }
    }
    const float LayerElevation =
        ActiveLayer == 0 ? 0.0f : Source.Layers[ActiveLayer - 1].Elevation;
    return ftxui::vbox(
        {ftxui::text("TEngine Map Editor - " + SceneID() + " | Layer " +
                     std::to_string(ActiveLayer) + "/" +
                     std::to_string(Source.Layers.size()) + " (Elev " +
                     std::to_string(LayerElevation) + "m)" +
                     (Session.dirty() ? " [Modified]" : "")) |
             ftxui::bold,
         ftxui::canvas([&](ftxui::Canvas &Surface) {
           drawMapGrid(Surface, Viewport, SelectedTile, SelectedLine, LineMode,
                       Occupied, WaterTiles, OpenTiles, LowerOccupied, Lines);
         }) | ftxui::flex |
             ftxui::border,
         ftxui::text([&] {
           std::ostringstream Text;
           if (LineMode) {
             const auto &Line = Lines.at(SelectedLine);
             Text << "LINE | " << Line.Edge.Cell.Q << "," << Line.Edge.Cell.R
                  << " " << SideNames[static_cast<unsigned>(Line.Edge.Side)]
                  << " | "
                  << (Line.Kind == scene::HexBoundaryKind::Open    ? "Open"
                      : Line.Kind == scene::HexBoundaryKind::Solid ? "Wall"
                                                                   : "Barrier")
                  << " | "
                  << (Line.Smoothness == scene::HexSmoothness::Straight
                          ? "Straight"
                          : "Curved");
             const auto Other =
                 scene::neighbour(Line.Edge.Cell, Line.Edge.Side);
             const auto *A =
                 findTile(ActiveMap(), Line.Edge.Cell.Q, Line.Edge.Cell.R);
             const auto *B =
                 Other ? findTile(ActiveMap(), Other->Q, Other->R) : nullptr;
             if (A && B) {
               if ((*A)["type"].value<std::string>().value_or("ground") ==
                       "water" ||
                   (*B)["type"].value<std::string>().value_or("ground") ==
                       "water")
                 Text << " | Water boundary";
               else {
                 const double Rise =
                     std::abs((*A)["height"].value<double>().value_or(0) -
                              (*B)["height"].value<double>().value_or(0));
                 Text << " | Height difference " << Rise << " m";
               }
             }
           } else {
             Text << "TILE | " << SelectedTile.Q << "," << SelectedTile.R;
             if (const auto *Tile =
                     findTile(ActiveMap(), SelectedTile.Q, SelectedTile.R))
               Text << " | "
                    << (*Tile)["type"].value<std::string>().value_or("ground")
                    << " | Height "
                    << (*Tile)["height"].value<double>().value_or(0);
             else
               Text << " | Empty coordinate";
             if (ActiveLayer > 0)
               Text << " | Overlap below: "
                    << (LowerOccupied.contains({SelectedTile.Q, SelectedTile.R})
                            ? "Yes"
                            : "No");
           }
           return Text.str();
         }()),
         ftxui::paragraph(Session.Status) |
             ftxui::size(ftxui::HEIGHT, ftxui::LESS_THAN, 2),
         ftxui::text(
             "Arrows/hjkl: Move  Tab: Tile/Line  PgUp/PgDn: Layer  Esc: Menu"),
         ftxui::text(LineMode ? (Lines.at(SelectedLine).Kind ==
                                         scene::HexBoundaryKind::Open
                                     ? "Enter: Add wall"
                                 : Lines.at(SelectedLine).Kind ==
                                         scene::HexBoundaryKind::Solid
                                     ? "Enter: Remove wall"
                                     : "Enter: Convert barrier to open edge")
                     : Occupied.contains({SelectedTile.Q, SelectedTile.R})
                         ? "Enter: Tile actions"
                         : "Enter: Add tile")});
  });
  // Handles Esc menu, Tab tile/line toggle, PgUp/PgDn/[/] layer switching, and directional move.
  Screen.Loop(ftxui::CatchEvent(View, [&](ftxui::Event Event) {
    if (Event == ftxui::Event::Escape)
      Menu();
    else if (Event == ftxui::Event::CtrlC)
      Leave(MapEditorResult::Close);
    else if (Event == ftxui::Event::Tab) {
      if (LineMode) {
        LineMode = false;
        const auto &Edge = Lines.at(SelectedLine).Edge;
        const auto Other = take(scene::neighbour(Edge.Cell, Edge.Side));
        if (SelectedTile != Edge.Cell && SelectedTile != Other)
          SelectedTile = Edge.Cell;
      } else if (!Occupied.contains({SelectedTile.Q, SelectedTile.R}))
        Session.Status = "Select an occupied tile before entering Line mode.";
      else {
        std::optional<MapEdgeKey> Candidate;
        for (unsigned I = 0; I < 6; ++I) {
          const auto Edge = take(scene::canonicalEdge(
              {SelectedTile, static_cast<scene::HexSide>(I)}));
          const auto Key = mapEdgeKey(Edge);
          const auto Line = Lines.find(Key);
          if (Line == Lines.end() || !Line->second.Interior)
            continue;
          if (!Candidate)
            Candidate = Key;
          if (Key == SelectedLine) {
            Candidate = Key;
            break;
          }
        }
        if (Candidate) {
          SelectedLine = *Candidate;
          LineMode = true;
          Session.Status.clear();
        } else
          Session.Status = "Add an adjacent tile to edit interior edges.";
      }
    } else if (Event == ftxui::Event::Return)
      Enter();
    else if (Event == ftxui::Event::Character('[') ||
             Event == ftxui::Event::PageDown) {
      if (ActiveLayer > 0) {
        --ActiveLayer;
        LineMode = false;
        Refresh();
      } else {
        Session.Status = "Already on base layer (Layer 0).";
      }
    } else if (Event == ftxui::Event::Character(']') ||
               Event == ftxui::Event::PageUp) {
      if (ActiveLayer < static_cast<int>(Source.Layers.size())) {
        ++ActiveLayer;
        LineMode = false;
        Refresh();
      } else {
        Session.Status = "No higher layer (Esc -> Add upper layer).";
      }
    } else {
      int X = 0;
      int Y = 0;
      if (Event == ftxui::Event::ArrowLeft ||
          Event == ftxui::Event::Character('h'))
        X = -1;
      else if (Event == ftxui::Event::ArrowRight ||
               Event == ftxui::Event::Character('l'))
        X = 1;
      else if (Event == ftxui::Event::ArrowUp ||
               Event == ftxui::Event::Character('k'))
        Y = -1;
      else if (Event == ftxui::Event::ArrowDown ||
               Event == ftxui::Event::Character('j'))
        Y = 1;

      if (!X && !Y)
        return false;
      {
        double Best = -1;
        if (LineMode) {
          SelectedLine =
              mapLineInDirection(SelectedLine, Lines, Junctions, X, Y);
        } else {
          auto Next = SelectedTile;
          for (unsigned I = 0; I < 6; ++I) {
            const auto Candidate =
                scene::neighbour(SelectedTile, static_cast<scene::HexSide>(I));
            if (!Candidate)
              continue;
            const double DX = static_cast<double>(
                6LL * (int64_t(Candidate->Q) - SelectedTile.Q) +
                3LL * (int64_t(Candidate->R) - SelectedTile.R));
            const double DY = static_cast<double>(
                3LL * (int64_t(Candidate->R) - SelectedTile.R));
            const double Score = (DX * X + DY * Y) / std::hypot(DX, DY);
            if (Score > 0 && Score > Best) {
              Best = Score;
              Next = *Candidate;
            }
          }
          SelectedTile = Next;
        }
      }
    }
    return true;
  }));
  return Result;
}

int editMap(const Project &Project, const std::string &ID,
            const ToolSettings &Settings) {
  if (!terminalAttached())
    fail("map edit requires an interactive terminal");
  std::string NextScene = ID;
  while (true) {
    if (!NextScene.empty()) {
      const auto Current = take(discoverProject(Project.Directory));
      const auto Result = editMapScene(Current, NextScene, Settings);
      NextScene.clear();
      if (Result == MapEditorResult::Close)
        return 0;
    }
    const auto Current = take(discoverProject(Project.Directory));
    std::vector<std::string> Names;
    for (const auto &Map : Current.Maps)
      Names.push_back(Map.SceneID);
    Names.push_back("+ New scene");
    Names.push_back("Back");
    const int Choice = select("Select scene", Names);
    if (Choice < 0 || static_cast<size_t>(Choice) == Names.size() - 1)
      return 0;
    if (static_cast<size_t>(Choice) < Current.Maps.size())
      NextScene = Current.Maps[Choice].SceneID;
    else {
      const auto Name = prompt("New scene ID");
      if (!Name)
        continue;
      auto Result = createMap(Current, *Name);
      if (Result)
        showText("Cannot create scene", Result.toString());
      else
        NextScene = *Name;
    }
  }
}

static std::string storyDisplayName(const toml::table &Node) {
  const auto NodeID = Node["id"].value<std::string>().value_or("(missing ID)");
  const auto Name = Node["name"].value<std::string>().value_or(NodeID);
  return Name == NodeID ? Name : Name + " [" + NodeID + "]";
}

static std::string storyIdentifier(const std::string &Name,
                                   const std::vector<std::string> &Existing) {
  std::string Base;
  for (unsigned char Character : Name) {
    if (Character < 128 && std::isalnum(Character))
      Base += static_cast<char>(std::tolower(Character));
    else if (!Base.empty() && Base.back() != '-')
      Base += '-';
  }
  while (!Base.empty() && Base.back() == '-')
    Base.pop_back();
  if (Base.empty())
    Base = "node";
  std::string Candidate = Base;
  for (size_t Suffix = 2;
       std::find(Existing.begin(), Existing.end(), Candidate) != Existing.end();
       ++Suffix)
    Candidate = Base + "-" + std::to_string(Suffix);
  return Candidate;
}

namespace {
constexpr int64_t StoryNodeWidth = 22;

struct StoryConnection {
  size_t InstructionIndex = 0;
  std::optional<size_t> OptionIndex;
  std::string Destination;
  std::string Label;
};

/// Node card or branch slot flattened onto the 2D story canvas.
struct StoryCanvasItem {
  std::optional<size_t> DocumentIndex;
  std::optional<size_t> Parent;
  std::optional<StoryConnection> Incoming;
  std::vector<size_t> Children;
  std::string NodeID;
  std::string Label;
  std::string ChapterTitle;
  bool Add = false;
  bool Link = false;
  bool Disconnected = false;
  int64_t X = 0;
  int64_t Y = 0;
  int64_t Left = 0;
  int64_t SubtreeWidth = StoryNodeWidth;
};

struct StoryViewport {
  int64_t Left = 0;
  int64_t Top = -1;
  int Width = 0;
  int Height = 0;

  void keepVisible(const StoryCanvasItem &Item) {
    auto Adjust = [](int64_t &Start, int Size, int64_t Low, int64_t High) {
      if (Size <= 0)
        return;
      if (High - Low + 2 >= Size)
        Start = (Low + High - Size) / 2;
      else if (Low < Start + 1)
        Start = Low - 1;
      else if (High >= Start + Size - 1)
        Start = High - Size + 2;
    };
    Adjust(Left, Width, Item.X - (Item.Add ? 2 : 10),
           Item.X + (Item.Add ? 2 : 9));
    Adjust(Top, Height, Item.Y, Item.Y + 2);
  }
};
} // namespace

static std::vector<StoryConnection> storyConnections(const toml::table &Node) {
  std::vector<StoryConnection> Connections;
  const auto *Instructions = Node["instructions"].as_array();
  if (!Instructions)
    return Connections;
  for (size_t I = 0; I < Instructions->size(); ++I) {
    const auto &Instruction = *Instructions->get(I);
    const auto Operation = Instruction.at_path("op").value<std::string>();
    if (Operation == "go_to") {
      Connections.push_back(
          {I, std::nullopt,
           Instruction.at_path("node_id").value<std::string>().value_or(""),
           "Continue"});
    } else if (Operation == "choose") {
      if (const auto *Options = Instruction.at_path("options").as_array())
        for (size_t J = 0; J < Options->size(); ++J) {
          const auto &Option = *Options->get(J);
          Connections.push_back(
              {I, J,
               Option.at_path("target_node").value<std::string>().value_or(""),
               Option.at_path("text").value<std::string>().value_or("Answer")});
        }
    }
  }
  return Connections;
}

static std::vector<StoryCanvasItem> storyCanvas(const Session &Session,
                                                const std::string &StoryID) {
  std::map<std::string, std::string> ChapterTitles;
  for (const auto &Chapter : Session.chapters(StoryID))
    ChapterTitles.emplace(Chapter.ID, Chapter.Title);
  std::map<std::string, size_t> Documents;
  std::vector<size_t> DocumentOrder;
  for (size_t I = 0; I < Session.Documents.size(); ++I) {
    const auto &File = Session.Documents[I];
    if (!File.Active || File.Catalog || File.StoryID != StoryID)
      continue;
    Documents.emplace(File.Table["id"].value<std::string>().value_or(""), I);
    DocumentOrder.push_back(I);
  }

  struct PendingNode {
    std::string NodeID;
    std::optional<size_t> DocumentIndex;
    std::optional<size_t> Parent;
    std::optional<StoryConnection> Incoming;
    bool Add = false;
    bool Disconnected = false;
  };

  const auto StartID =
      Session.storyRecord(StoryID)["start_node"].value<std::string>().value_or(
          "");
  std::vector<PendingNode> Pending{
      {StartID, std::nullopt, std::nullopt, std::nullopt}};
  std::set<size_t> Expanded;
  std::vector<StoryCanvasItem> Items;
  std::vector<size_t> Roots;
  size_t NextDisconnected = 0;
  while (true) {
    if (Pending.empty()) {
      while (NextDisconnected < DocumentOrder.size() &&
             Expanded.contains(DocumentOrder[NextDisconnected]))
        ++NextDisconnected;
      if (NextDisconnected == DocumentOrder.size())
        break;
      const size_t DocumentIndex = DocumentOrder[NextDisconnected];
      ++NextDisconnected;
      Pending.push_back({Session.Documents[DocumentIndex]
                             .Table["id"]
                             .value<std::string>()
                             .value_or(""),
                         DocumentIndex, std::nullopt, std::nullopt, false,
                         true});
    }
    auto Entry = std::move(Pending.back());
    Pending.pop_back();
    StoryCanvasItem Item;
    Item.NodeID = std::move(Entry.NodeID);
    Item.DocumentIndex = Entry.DocumentIndex;
    Item.Parent = Entry.Parent;
    Item.Incoming = std::move(Entry.Incoming);
    Item.Add = Entry.Add;
    Item.Disconnected = Entry.Disconnected;
    if (!Item.DocumentIndex) {
      const auto Found = Documents.find(Item.NodeID);
      if (Found != Documents.end())
        Item.DocumentIndex = Found->second;
    }
    if (Item.DocumentIndex) {
      const auto &Node = Session.Documents[*Item.DocumentIndex].Table;
      Item.Label = Node["name"].value<std::string>().value_or(Item.NodeID);
      const auto ChapterID = Node["chapter"].value<std::string>().value_or("");
      if (!ChapterID.empty()) {
        const auto Chapter = ChapterTitles.find(ChapterID);
        Item.ChapterTitle = Chapter != ChapterTitles.end()
                                ? Chapter->second
                                : "Unknown: " + ChapterID;
      }
      Item.Link = !Item.Add && Expanded.contains(*Item.DocumentIndex);
    } else
      Item.Label = Item.NodeID + " [missing]";
    const size_t ItemIndex = Items.size();
    Items.push_back(std::move(Item));
    if (Entry.Parent)
      Items[*Entry.Parent].Children.push_back(ItemIndex);
    else
      Roots.push_back(ItemIndex);
    if (Items.back().Add || Items.back().Link || !Items.back().DocumentIndex)
      continue;
    const size_t DocumentIndex = *Items.back().DocumentIndex;
    Expanded.insert(DocumentIndex);
    Pending.push_back(
        {Items.back().NodeID, DocumentIndex, ItemIndex, std::nullopt, true});
    const auto Connections =
        storyConnections(Session.Documents[DocumentIndex].Table);
    for (auto Connection = Connections.rbegin();
         Connection != Connections.rend(); ++Connection)
      Pending.push_back(
          {Connection->Destination, std::nullopt, ItemIndex, *Connection});
  }
  for (size_t I = Items.size(); I > 0; --I) {
    auto &Item = Items[I - 1];
    int64_t ChildrenWidth = 0;
    for (size_t Child : Item.Children)
      ChildrenWidth += Items[Child].SubtreeWidth + 4;
    if (!Item.Children.empty())
      Item.SubtreeWidth = std::max<int64_t>(StoryNodeWidth, ChildrenWidth - 4);
  }
  int64_t RegionTop = 0;
  for (size_t Region = 0; Region < Roots.size(); ++Region) {
    const size_t Root = Roots[Region];
    Items[Root].Left = -Items[Root].SubtreeWidth / 2;
    Items[Root].Y = RegionTop;
    int64_t Bottom = RegionTop;
    const size_t End =
        Region + 1 == Roots.size() ? Items.size() : Roots[Region + 1];
    for (size_t I = Root; I < End; ++I) {
      auto &Item = Items[I];
      Item.X = Item.Left + Item.SubtreeWidth / 2;
      Bottom = std::max(Bottom, Item.Y + 2);
      int64_t ChildrenWidth = 0;
      for (size_t Child : Item.Children)
        ChildrenWidth += Items[Child].SubtreeWidth + 4;
      int64_t ChildLeft =
          Item.Left +
          (Item.SubtreeWidth - std::max<int64_t>(0, ChildrenWidth - 4)) / 2;
      for (size_t Child : Item.Children) {
        Items[Child].Left = ChildLeft;
        Items[Child].Y = Item.Y + 7;
        ChildLeft += Items[Child].SubtreeWidth + 4;
      }
    }
    RegionTop = Bottom + 8;
  }
  return Items;
}

/// Truncates labels cleanly at multi-byte glyph boundaries using ftxui::Utf8ToGlyphs.
static std::string storyCanvasText(std::string Text, size_t Width) {
  std::replace(Text.begin(), Text.end(), '\n', ' ');
  std::replace(Text.begin(), Text.end(), '\r', ' ');
  const auto Glyphs = ftxui::Utf8ToGlyphs(Text);
  if (Glyphs.size() <= Width)
    return Text;
  std::string Result;
  for (size_t I = 0; I + 1 < Width; ++I) {
    if (!Glyphs[I].empty() && I + 1 == Width - 1 && Glyphs[I + 1].empty())
      break;
    Result += Glyphs[I];
  }
  return Result + "~";
}

/// Draws story node cards, branch connectors, and edge labels onto an FTXUI Canvas.
static void drawStoryCanvas(ftxui::Canvas &Surface, StoryViewport &Viewport,
                            const std::vector<StoryCanvasItem> &Items,
                            size_t Selected) {
  // Uses ftxui::string_width for centered text and DrawBlockLine/DrawPointLine for connectors.
  const int Width = std::max(0, Surface.width() / 2);
  const int Height = std::max(0, Surface.height() / 4);
  if (!Viewport.Width)
    Viewport.Left = -Width / 2;
  Viewport.Width = Width;
  Viewport.Height = Height;
  if (Selected < Items.size())
    Viewport.keepVisible(Items[Selected]);
  const auto Background = ftxui::Color::RGB(13, 19, 27);
  const auto Muted = ftxui::Color::RGB(74, 100, 116);
  const auto Accent = ftxui::Color::RGB(94, 218, 224);
  auto DrawText = [&](int64_t X, int64_t Y, const std::string &Text,
                      ftxui::Color Foreground, ftxui::Color Fill,
                      bool Bold = false) {
    if (Y < Viewport.Top || Y >= Viewport.Top + Height ||
        X >= Viewport.Left + Width ||
        X + ftxui::string_width(Text) <= Viewport.Left)
      return;
    const int ScreenX = static_cast<int>(X - Viewport.Left);
    const int ScreenY = static_cast<int>(Y - Viewport.Top);
    Surface.DrawText(ScreenX * 2, ScreenY * 4, Text, [&](ftxui::Cell &Cell) {
      Cell.foreground_color = Foreground;
      Cell.background_color = Fill;
      Cell.bold = Bold;
    });
  };
  for (int Y = 0; Y < Height; ++Y)
    DrawText(Viewport.Left, Viewport.Top + Y, std::string(Width, ' '), Muted,
             Background);
  std::vector<uint8_t> Segments(static_cast<size_t>(Width) * Height, 0);
  auto Segment = [&](int64_t X, int64_t Y, uint8_t Directions) {
    if (X < Viewport.Left || X >= Viewport.Left + Width || Y < Viewport.Top ||
        Y >= Viewport.Top + Height)
      return;
    const auto Index = static_cast<size_t>(Y - Viewport.Top) * Width +
                       static_cast<size_t>(X - Viewport.Left);
    Segments[Index] |= Directions;
  };
  auto Horizontal = [&](int64_t A, int64_t B, int64_t Y) {
    const int64_t Low = std::min(A, B);
    const int64_t High = std::max(A, B);
    for (int64_t X = std::max(Low, Viewport.Left);
         X <= std::min(High, Viewport.Left + Width - 1); ++X)
      Segment(X, Y,
              static_cast<uint8_t>((X > Low ? 8 : 0) | (X < High ? 4 : 0)));
  };
  auto Vertical = [&](int64_t X, int64_t A, int64_t B) {
    const int64_t Low = std::min(A, B);
    const int64_t High = std::max(A, B);
    for (int64_t Y = std::max(Low, Viewport.Top);
         Y <= std::min(High, Viewport.Top + Height - 1); ++Y)
      Segment(X, Y,
              static_cast<uint8_t>((Y > Low ? 1 : 0) | (Y < High ? 2 : 0)));
  };
  for (const auto &Item : Items) {
    if (!Item.Parent)
      continue;
    const auto &Parent = Items[*Item.Parent];
    Vertical(Parent.X, Parent.Y + 2, Parent.Y + 4);
    Horizontal(Parent.X, Item.X, Parent.Y + 4);
    Vertical(Item.X, Parent.Y + 4, Item.Y);
  }
  const std::array<std::string, 16> Junctions{" ", "│", "│", "│", "─", "└",
                                              "┌", "├", "─", "┘", "┐", "┤",
                                              "─", "┴", "┬", "┼"};
  for (int Y = 0; Y < Height; ++Y)
    for (int X = 0; X < Width; ++X) {
      const auto Directions = Segments[static_cast<size_t>(Y) * Width + X];
      if (Directions)
        DrawText(Viewport.Left + X, Viewport.Top + Y, Junctions[Directions],
                 Muted, Background);
    }
  for (size_t I = 0; I < Items.size(); ++I) {
    const auto &Item = Items[I];
    if (Item.Y + 2 < Viewport.Top || Item.Y - 2 >= Viewport.Top + Height ||
        Item.X + StoryNodeWidth / 2 < Viewport.Left ||
        Item.X - StoryNodeWidth / 2 >= Viewport.Left + Width)
      continue;
    const bool Highlight = I == Selected;
    const bool Root = !Item.Parent && !Item.Disconnected;
    auto Outline = Root        ? ftxui::Color::RGB(226, 179, 92)
                   : Item.Link ? ftxui::Color::RGB(177, 151, 219)
                   : Item.Add  ? ftxui::Color::RGB(102, 188, 138)
                               : ftxui::Color::RGB(103, 139, 157);
    auto Fill = Item.Add ? ftxui::Color::RGB(18, 42, 34)
                         : ftxui::Color::RGB(23, 34, 46);
    if (!Item.DocumentIndex)
      Outline = ftxui::Color::RGB(225, 112, 112);
    if (Highlight) {
      Outline = Accent;
      Fill = ftxui::Color::RGB(24, 67, 78);
    }
    if (Item.Incoming) {
      const auto Label =
          " " + storyCanvasText(Item.Incoming->Label, StoryNodeWidth - 4) + " ";
      DrawText(Item.X - ftxui::string_width(Label) / 2, Item.Y - 2, Label,
               Highlight ? Accent : ftxui::Color::RGB(157, 177, 191),
               Background, Highlight);
    }
    const int CardWidth = Item.Add ? 5 : static_cast<int>(StoryNodeWidth);
    const int InnerWidth = CardWidth - 2;
    std::string Top = Highlight ? "╔" : "╭";
    std::string Bottom = Highlight ? "╚" : "╰";
    for (int Column = 0; Column < InnerWidth; ++Column) {
      Top += Highlight ? "═" : "─";
      Bottom += Highlight ? "═" : "─";
    }
    Top += Highlight ? "╗" : "╮";
    Bottom += Highlight ? "╝" : "╯";
    auto Label =
        Item.Add ? std::string("+") : storyCanvasText(Item.Label, InnerWidth);
    const int Padding = std::max(0, InnerWidth - ftxui::string_width(Label));
    Label = std::string(Padding / 2, ' ') + Label +
            std::string(Padding - Padding / 2, ' ');
    const std::string Side = Highlight ? "║" : "│";
    const int64_t Left = Item.X - CardWidth / 2;
    DrawText(Left, Item.Y, Top, Outline, Fill, Highlight);
    DrawText(Left, Item.Y + 1, Side + Label + Side, Outline, Fill, Highlight);
    DrawText(Left, Item.Y + 2, Bottom, Outline, Fill, Highlight);
    if (!Item.Add && !Item.ChapterTitle.empty())
      DrawText(Left + 2, Item.Y + 2,
               " " + storyCanvasText(Item.ChapterTitle, CardWidth - 6) + " ",
               Outline, Fill);
    if (!Item.Add) {
      const std::string Tag = Root                ? " ROOT "
                              : Item.Link         ? " LINK "
                              : Item.Disconnected ? " UNCONNECTED "
                                                  : "";
      if (!Tag.empty())
        DrawText(Left + 2, Item.Y, Tag, Outline, Fill, true);
    }
  }
}

static size_t storyItemInDirection(const std::vector<StoryCanvasItem> &Items,
                                   size_t Selected, int X, int Y) {
  if (Selected >= Items.size())
    return Selected;
  const auto &Current = Items[Selected];
  size_t Best = Selected;
  std::tuple<int, double, double> BestScore{
      2, std::numeric_limits<double>::infinity(), 0};
  for (size_t I = 0; I < Items.size(); ++I) {
    if (I == Selected)
      continue;
    const double DX = static_cast<double>(Items[I].X - Current.X);
    const double DY = static_cast<double>(Items[I].Y - Current.Y);
    std::tuple<int, double, double> Score;
    if (Y) {
      if (DY * Y <= 0)
        continue;
      Score = {0, DY * Y, std::abs(DX)};
    } else {
      if (DX * X <= 0 || std::abs(DY) > std::abs(DX) * 2)
        continue;
      Score = {DY == 0 ? 0 : 1, std::abs(DX) + std::abs(DY) * 4, 0};
    }
    if (Score < BestScore) {
      Best = I;
      BestScore = Score;
    }
  }
  return Best;
}

static void addStoryBranch(toml::table &Node, const std::string &Destination) {
  auto &Instructions = records(Node, "instructions");
  std::optional<size_t> Transition;
  bool Finished = false;
  for (size_t I = 0; I < Instructions.size(); ++I) {
    const auto Operation =
        Instructions.get(I)->at_path("op").value<std::string>();
    if (Operation == "branch" || Operation == "jump")
      fail(
          "Complex control flow: resolve transitions in the node file (Tab) before adding a branch.");
    if (Operation == "choose" || Operation == "go_to") {
      if (Transition || Finished)
        fail(
            "Multiple transitions: resolve them in the node file (Tab) before adding a branch.");
      Transition = I;
    }
    if (Operation == "complete") {
      if (!Transition && I + 1 != Instructions.size())
        fail(
            "Content follows End: resolve it in the node file (Tab) before adding a branch.");
      Finished = true;
    }
  }
  if (!Transition) {
    auto Choice = instructionTemplate("choose");
    Choice.insert_or_assign("text", "Continue?");
    if (!Instructions.empty() &&
        Instructions.back().at_path("op").value<std::string>() == "complete") {
      const auto Label =
          Instructions.back().at_path("label").value<std::string>().value_or(
              "");
      Choice.insert_or_assign("label", Label);
      Instructions.replace(Instructions.cend() - 1, std::move(Choice));
      Transition = Instructions.size() - 1;
    } else {
      Instructions.push_back(std::move(Choice));
      Transition = Instructions.size() - 1;
    }
  }
  auto *Choice = Instructions.get(*Transition)->as_table();
  if (!Choice)
    fail("Invalid transition; repair it in the node file (Tab).");
  if ((*Choice)["op"].value<std::string>() == "go_to") {
    const auto Previous =
        (*Choice)["node_id"].value<std::string>().value_or("");
    const auto Label = (*Choice)["label"].value<std::string>().value_or("");
    if (Previous.empty())
      fail("Missing destination; repair it in the node file (Tab).");
    *Choice = instructionTemplate("choose");
    Choice->insert_or_assign("text", "Continue?");
    Choice->insert_or_assign("label", Label);
    records(*Choice, "options")
        .push_back(toml::table{{"id", "continue"},
                               {"text", "Continue"},
                               {"target_node", Previous}});
  }
  auto &Options = records(*Choice, "options");
  std::vector<std::string> Existing;
  for (const auto &Option : Options)
    Existing.push_back(Option.at_path("id").value<std::string>().value_or(""));
  const auto Answer = Options.empty()
                          ? "Continue"
                          : "Continue " + std::to_string(Options.size() + 1);
  Options.push_back(toml::table{{"id", storyIdentifier(Answer, Existing)},
                                {"text", Answer},
                                {"target_node", Destination}});
}

static void removeStoryConnection(toml::table &Node,
                                  const StoryConnection &Connection) {
  auto &Instructions = records(Node, "instructions");
  if (Connection.InstructionIndex >= Instructions.size())
    fail("Connection changed; select it again.");
  auto *Instruction = Instructions.get(Connection.InstructionIndex)->as_table();
  if (!Instruction)
    fail("Invalid transition; repair it in the node file (Tab).");
  if (Connection.OptionIndex) {
    auto &Options = records(*Instruction, "options");
    if (*Connection.OptionIndex >= Options.size())
      fail("Connection changed; select it again.");
    Options.erase(Options.begin() +
                  static_cast<ptrdiff_t>(*Connection.OptionIndex));
    if (!Options.empty())
      return;
  }
  const auto Label = (*Instruction)["label"].value<std::string>().value_or("");
  *Instruction = instructionTemplate("complete");
  Instruction->insert_or_assign("label", Label);
}

/// Runs the interactive fullscreen Story graph editor.
static bool editStoryProgram(const Project &Project, const std::string &ID,
                             const ToolSettings &Settings) {
  if (!terminalAttached())
    fail("story edit requires an interactive terminal");
  findStory(Project, ID);
  Session Session(Project);
  auto Screen = ftxui::ScreenInteractive::Fullscreen();
  Screen.TrackMouse(false);
  Screen.ForceHandleCtrlC(false);
  std::vector<size_t> NodeDocuments;
  std::vector<StoryCanvasItem> CanvasItems;
  StoryViewport Viewport;
  int SelectedNode = 0;
  bool SelectAnotherStory = false;
  std::optional<size_t> PreferredDocument;
  auto RefreshNodes = [&] {
    std::optional<StoryCanvasItem> Previous;
    std::optional<size_t> PreviousParentDocument;
    if (static_cast<size_t>(SelectedNode) < CanvasItems.size()) {
      Previous = CanvasItems[SelectedNode];
      if (Previous->Parent)
        PreviousParentDocument = CanvasItems[*Previous->Parent].DocumentIndex;
    }
    CanvasItems = storyCanvas(Session, ID);
    NodeDocuments.clear();
    for (const auto &Item : CanvasItems)
      NodeDocuments.push_back(
          Item.DocumentIndex.value_or(Session.Documents.size()));
    SelectedNode = std::clamp(
        SelectedNode, 0, std::max(0, static_cast<int>(CanvasItems.size()) - 1));
    bool RestoredSelection = false;
    for (size_t I = 0; I < CanvasItems.size(); ++I) {
      const auto &Item = CanvasItems[I];
      if (PreferredDocument) {
        if (Item.DocumentIndex == PreferredDocument && !Item.Add &&
            !Item.Link) {
          SelectedNode = static_cast<int>(I);
          RestoredSelection = true;
          break;
        }
      } else if (Previous && Item.NodeID == Previous->NodeID &&
                 Item.Add == Previous->Add && Item.Link == Previous->Link) {
        const bool SameIncoming =
            (!Item.Incoming && !Previous->Incoming) ||
            (Item.Incoming && Previous->Incoming &&
             Item.Incoming->InstructionIndex ==
                 Previous->Incoming->InstructionIndex &&
             Item.Incoming->OptionIndex == Previous->Incoming->OptionIndex);
        const auto ParentDocument =
            Item.Parent ? CanvasItems[*Item.Parent].DocumentIndex
                        : std::nullopt;
        if (!SameIncoming || ParentDocument != PreviousParentDocument)
          continue;
        SelectedNode = static_cast<int>(I);
        RestoredSelection = true;
        if (Viewport.Width) {
          Viewport.Left += Item.X - Previous->X;
          Viewport.Top += Item.Y - Previous->Y;
        }
        break;
      }
    }
    if (!RestoredSelection && Previous) {
      auto DocumentIndex = Previous->DocumentIndex;
      if (!DocumentIndex || !Session.Documents[*DocumentIndex].Active)
        DocumentIndex = PreviousParentDocument;
      for (size_t I = 0; I < CanvasItems.size(); ++I)
        if (CanvasItems[I].DocumentIndex == DocumentIndex &&
            !CanvasItems[I].Add && !CanvasItems[I].Link) {
          SelectedNode = static_cast<int>(I);
          break;
        }
    }
    PreferredDocument.reset();
  };
  auto CurrentFile = [&]() -> Document * {
    return static_cast<size_t>(SelectedNode) < NodeDocuments.size() &&
                   NodeDocuments[SelectedNode] < Session.Documents.size()
               ? &Session.Documents[NodeDocuments[SelectedNode]]
               : nullptr;
  };
  auto Refresh = [&] { RefreshNodes(); };
  auto Action = [&](const std::function<void()> &Function) {
    Screen.WithRestoredIO([&] {
      const auto Before = Session.snapshot();
      const auto Undo = Session.Undo;
      const auto Redo = Session.Redo;
      // Serialize all modified TOML documents atomically; Session::save restores on failure.
      auto Result = guard([&]() -> Error {
        Function();
        return Error::success();
      });
      if (Result) {
        Session.restore(Before);
        Session.Undo = Undo;
        Session.Redo = Redo;
        Session.Status = Result.toString();
      }
    })();
    Refresh();
  };
  auto CreateNode = [&]() -> std::optional<std::string> {
    const auto Name = prompt("Node name");
    if (!Name)
      return std::nullopt;
    if (std::none_of(Name->begin(), Name->end(), [](unsigned char Character) {
          return Character < 128 && std::isalnum(Character);
        }))
      fail("Node name needs a letter or number for its ID.");

    auto Existing = Session.nodeIDs(ID);
    for (const auto &File : Session.Documents)
      if (File.StoryID == ID && !File.Catalog && !File.Active)
        Existing.push_back(File.Table["id"].value<std::string>().value_or(""));
    const auto *Parent = CurrentFile();
    const auto Chapter =
        Parent ? Parent->Table["chapter"].value<std::string>().value_or("")
               : "";
    auto Scene =
        Parent ? Parent->Table["scene"].value<std::string>().value_or("") : "";
    if (Scene.empty()) {
      const auto Scenes = Session.sceneIDs();
      if (Scenes.empty())
        fail("create a scene before creating a node");
      Scene = Scenes.front();
    }
    const auto Directory = findStory(Project, ID).SourceDirectory;
    auto NodeID = storyIdentifier(*Name, Existing);
    auto File = Directory / "nodes" / physical(NodeID) / "node.toml";
    while (fs::exists(File)) {
      Existing.push_back(NodeID);
      NodeID = storyIdentifier(*Name, Existing);
      File = Directory / "nodes" / physical(NodeID) / "node.toml";
    }
    Session.checkpoint();
    Document Node;
    Node.Path = File;
    Node.StoryID = ID;
    Node.Exists = false;
    Node.SavedActive = false;
    Node.Table = toml::table{
        {"id", NodeID},
        {"name", *Name},
        {"scene", Scene},
        {"resources", toml::array{}},
        {"instructions", toml::array{instructionTemplate("complete")}}};
    if (!Chapter.empty())
      Node.Table.insert("chapter", Chapter);
    Session.Documents.push_back(std::move(Node));
    auto &Declared = records(Session.storyRecord(ID), "scene_ids");
    if (std::none_of(Declared.begin(), Declared.end(), [&](const auto &Value) {
          return Value.template value<std::string>() == Scene;
        }))
      Declared.push_back(Scene);
    return NodeID;
  };
  auto AddBranch = [&] {
    Action([&] {
      if (!CurrentFile())
        return;
      const size_t ParentIndex = NodeDocuments[SelectedNode];
      auto Draft = Session.Documents[ParentIndex].Table;
      addStoryBranch(Draft, "pending");
      const auto NodeID = CreateNode();
      if (!NodeID)
        return;
      addStoryBranch(Session.Documents[ParentIndex].Table, *NodeID);
      PreferredDocument = Session.Documents.size() - 1;
      Session.Status = "Created node " + *NodeID + ".";
    });
  };
  auto ConnectExisting = [&] {
    Action([&] {
      if (!CurrentFile())
        return;
      std::vector<std::string> Labels;
      std::vector<std::string> IDs;
      for (const auto &File : Session.Documents) {
        if (!File.Active || File.Catalog || File.StoryID != ID)
          continue;
        Labels.push_back(storyDisplayName(File.Table));
        IDs.push_back(File.Table["id"].value<std::string>().value_or(""));
      }
      const int Choice = select("Connect existing node", Labels, true);
      if (Choice < 0)
        return;
      Session.checkpoint();
      addStoryBranch(CurrentFile()->Table, IDs[Choice]);
    });
  };
  auto RemoveConnection = [&] {
    Action([&] {
      auto *File = CurrentFile();
      if (!File)
        return;
      const auto Connections = storyConnections(File->Table);
      std::vector<std::string> Labels;
      for (const auto &Connection : Connections)
        Labels.push_back(Connection.Label + " -> " + Connection.Destination);
      if (Labels.empty()) {
        Session.Status = "This node has no connections.";
        return;
      }
      const int Choice = select("Remove connection", Labels, true);
      if (Choice < 0)
        return;
      Session.checkpoint();
      removeStoryConnection(File->Table, Connections[Choice]);
      Session.Status = "Connection removed. The destination node is retained.";
    });
  };
  auto RenameNode = [&] {
    Action([&] {
      auto *File = CurrentFile();
      if (!File)
        return;
      const auto Name = prompt(
          "Node name", File->Table["name"].value<std::string>().value_or(""));
      if (!Name)
        return;
      if (Name->find_first_not_of(" \t\r\n") == std::string::npos)
        fail("Node name cannot be empty.");
      const auto OldID = File->Table["id"].value<std::string>().value_or("");
      if (std::none_of(Name->begin(), Name->end(), [](unsigned char Character) {
            return Character < 128 && std::isalnum(Character);
          }))
        fail("Node name needs a letter or number to generate its ID.");
      std::vector<std::string> Existing;
      for (const auto &Other : Session.Documents)
        if (&Other != File && Other.Active && !Other.Catalog &&
            Other.StoryID == ID)
          Existing.push_back(
              Other.Table["id"].value<std::string>().value_or(""));
      const auto NewID = storyIdentifier(*Name, Existing);
      const auto NewPath = File->Path.parent_path().parent_path() /
                           physical(NewID) / "node.toml";
      const auto &StoryRoot = findStory(Project, ID).SourceDirectory;
      if (!within(File->Path.parent_path(), StoryRoot) ||
          File->Path.parent_path() == detail::absolute(StoryRoot) ||
          !within(NewPath.parent_path(), StoryRoot))
        fail(
            "node needs its own folder inside the story directory before renaming");
      if (NewPath != File->Path && fs::exists(NewPath.parent_path()))
        fail("destination folder already exists: " +
             utf8(NewPath.parent_path()));
      for (const auto &Other : Session.Documents)
        if (&Other != File && Other.Active && Other.Path == NewPath)
          fail("another node uses the destination folder");
      if (*Name == File->Table["name"].value<std::string>().value_or("") &&
          NewID == OldID && NewPath == File->Path)
        return;
      Session.checkpoint();
      File->Table.insert_or_assign("name", *Name);
      File->Table.insert_or_assign("id", NewID);
      File->Path = NewPath;
      Session.renameNode(ID, OldID, NewID);
      Session.Status =
          "Renamed to " + NewID + ". Review C++ references and existing saves.";
    });
  };
  auto RemoveNode = [&] {
    Action([&] {
      auto *File = CurrentFile();
      if (!File)
        return;
      const auto NodeID = File->Table["id"].value<std::string>().value_or("");
      if (Session.storyRecord(ID)["start_node"].value<std::string>() == NodeID)
        fail("select another start node before deleting this node");
      for (const auto &Other : Session.Documents) {
        if (!Other.Active || Other.Catalog || Other.StoryID != ID ||
            &Other == File)
          continue;
        if (const auto *Instructions = Other.Table["instructions"].as_array())
          for (const auto &Instruction : *Instructions) {
            if (Instruction.at_path("node_id").value<std::string>() == NodeID)
              fail("node referenced by " +
                   Other.Table["id"].value<std::string>().value_or(""));
            if (const auto *Options = Instruction.at_path("options").as_array())
              for (const auto &Option : *Options)
                if (Option.at_path("target_node").value<std::string>() ==
                    NodeID)
                  fail("node referenced by " +
                       Other.Table["id"].value<std::string>().value_or(""));
          }
      }
      if (confirm("Remove node " + NodeID + "?")) {
        Session.checkpoint();
        File->Active = false;
      }
    });
  };
  auto Save = [&] { Action([&] { saveSession(Session); }); };
  auto Validate = [&] {
    Action(
        [&] { showText("Story validation", validateDraft(Session, 0, ID)); });
  };
  auto Preview = [&] {
    Action([&] {
      if (saveSession(Session))
        previewStory(take(discoverProject(Project.Directory)), ID, Settings);
    });
  };
  auto OpenNode = [&] {
    if (CanvasItems[SelectedNode].Add || CanvasItems[SelectedNode].Link)
      return;
    Action([&] {
      auto *File = CurrentFile();
      if (!File)
        return;
      if (Session.dirty() &&
          select("Unsaved changes", {"Save and open editor", "Cancel"}) != 0)
        return;
      if (!saveSession(Session))
        return;
      const auto Result = openEditor(Settings, File->Path);
      const auto Text = readText(File->Path);
      auto &Metadata = Session.storyMetadata(ID);
      const bool MetadataExists = fs::exists(Metadata.Path);
      const auto MetadataText =
          MetadataExists ? readText(Metadata.Path) : std::string{};
      auto MetadataTable = toml::parse(MetadataText, utf8(Metadata.Path));
      take(parseStoryChapters({Metadata.Path, MetadataText}));
      const bool MetadataChanged = MetadataExists != Metadata.Exists ||
                                   MetadataText != Metadata.DiskText;
      if (Text == File->DiskText && !MetadataChanged) {
        Session.Status = Result ? "Editor failed. Check its configuration."
                                : "Returned from editor; no saved changes.";
        if (Result)
          select("Cannot edit node", {Result.toString()}, true);
        return;
      }
      auto Draft = toml::parse(Text, utf8(File->Path));
      const auto OldID = File->Table["id"].value<std::string>().value_or("");
      const auto SavedText = tomlText(Draft);
      Session.checkpoint();
      File->Table = std::move(Draft);
      Session.renameNode(ID, OldID,
                         File->Table["id"].value<std::string>().value_or(""));
      File->DiskText = Text;
      File->SavedText = SavedText;
      File->Exists = true;
      Metadata.Table = std::move(MetadataTable);
      Metadata.Active = MetadataExists;
      Metadata.SavedActive = MetadataExists;
      Metadata.Exists = MetadataExists;
      Metadata.DiskText = MetadataText;
      Metadata.SavedText = tomlText(Metadata.Table);
      Session.Status = Result
                           ? Result.toString()
                           : "Reloaded node. The graph reflects saved changes.";
      if (Result)
        select("Editor exited with an error", {Result.toString()}, true);
    });
  };
  auto StartNode = [&] {
    Action([&] {
      if (const auto *File = CurrentFile()) {
        Session.checkpoint();
        Session.storyRecord(ID).insert_or_assign(
            "start_node", File->Table["id"].value<std::string>().value_or(""));
      }
    });
  };
  auto StorySettings = [&] {
    Action([&] {
      const auto &Record = Session.storyRecord(ID);
      toml::table Draft;
      for (const auto *Name : {"scene_ids", "action_ids"})
        if (const auto *Value = Record.get(Name))
          Draft.insert(Name, *Value);
      if (editRecord(Draft, "Story settings", Session, ID)) {
        Session.checkpoint();
        for (const auto &[Key, Value] : Draft)
          Session.storyRecord(ID).insert_or_assign(Key, Value);
      }
    });
  };
  auto Leave = [&](bool StorySelection) {
    Action([&] {
      if (Session.dirty()) {
        const int Choice =
            select("Unsaved changes", {"Save", "Discard", "Cancel"});
        if (Choice < 0 || Choice == 2)
          return;
        if (Choice == 0 && !saveSession(Session))
          return;
      }
      SelectAnotherStory = StorySelection;
      Screen.Exit();
    });
  };
  auto Chapters = [&](bool AssignSelectedNode) {
    Action([&] {
      auto &Metadata = Session.storyMetadata(ID);
      const auto Declared = Session.chapters(ID);
      auto CreateChapter = [&]() -> std::optional<std::string> {
        const auto Title = prompt("Chapter title");
        if (!Title)
          return std::nullopt;
        if (std::none_of(Title->begin(), Title->end(),
                         [](unsigned char Character) {
                           return Character < 128 && std::isalnum(Character);
                         }))
          fail("Chapter title needs a letter or number for its ID.");
        std::vector<std::string> Existing;
        for (const auto &Chapter : Declared)
          Existing.push_back(Chapter.ID);
        const auto ChapterID = storyIdentifier(*Title, Existing);
        Session.checkpoint();
        Metadata.Active = true;
        records(Metadata.Table, "chapters")
            .push_back(toml::table{{"id", ChapterID}, {"title", *Title}});
        return ChapterID;
      };
      int Operation = 0;
      if (!AssignSelectedNode) {
        const int Choice =
            select("Manage chapters", {"Create chapter", "Rename chapter",
                                       "Delete chapter", "Go to chapter"});
        if (Choice < 0)
          return;
        Operation = Choice + 1;
      }
      if (Operation == 1) {
        CreateChapter();
        return;
      }
      std::vector<std::string> Labels;
      if (Operation == 0)
        Labels.push_back("No chapter");
      for (const auto &Chapter : Declared)
        Labels.push_back(Chapter.Title + " [" + Chapter.ID + "]");
      if (Operation == 0)
        Labels.push_back("+ New chapter");
      const int Choice = select(
          Operation == 0 ? "Assign chapter" : "Select chapter", Labels, true);
      if (Choice < 0)
        return;
      if (Operation == 0) {
        auto *File = CurrentFile();
        if (!File)
          fail("Select an existing node before assigning a chapter.");
        std::string ChapterID;
        if (static_cast<size_t>(Choice) == Declared.size() + 1) {
          const auto Created = CreateChapter();
          if (!Created)
            return;
          ChapterID = *Created;
        } else {
          Session.checkpoint();
          if (Choice > 0)
            ChapterID = Declared[Choice - 1].ID;
        }
        if (ChapterID.empty())
          File->Table.erase("chapter");
        else
          File->Table.insert_or_assign("chapter", ChapterID);
        return;
      }
      const auto &Chapter = Declared[Choice];
      if (Operation == 4) {
        for (size_t I = 0; I < CanvasItems.size(); ++I) {
          const auto &Item = CanvasItems[I];
          if (Item.DocumentIndex && !Item.Add && !Item.Link &&
              Session.Documents[*Item.DocumentIndex]
                      .Table["chapter"]
                      .value<std::string>() == Chapter.ID) {
            SelectedNode = static_cast<int>(I);
            return;
          }
        }
        Session.Status = "This chapter has no nodes.";
        return;
      }
      if (Operation == 2) {
        const auto Title = prompt("Chapter title", Chapter.Title);
        if (!Title)
          return;
        if (std::none_of(Title->begin(), Title->end(),
                         [](unsigned char Character) {
                           return Character < 128 && std::isalnum(Character);
                         }))
          fail("Chapter title needs a letter or number for its ID.");
        std::vector<std::string> Existing;
        for (const auto &Other : Declared)
          if (Other.ID != Chapter.ID)
            Existing.push_back(Other.ID);
        const auto NewID = storyIdentifier(*Title, Existing);
        Session.checkpoint();
        auto &Record =
            *records(Metadata.Table, "chapters").get(Choice)->as_table();
        Record.insert_or_assign("id", NewID);
        Record.insert_or_assign("title", *Title);
        for (auto &File : Session.Documents)
          if (File.Active && !File.Catalog && File.StoryID == ID &&
              File.Table["chapter"].value<std::string>() == Chapter.ID)
            File.Table.insert_or_assign("chapter", NewID);
      } else if (
          Operation == 3 &&
          confirm(
              "Delete chapter and clear its node labels? Nodes and connections are retained.")) {
        Session.checkpoint();
        auto &Records = records(Metadata.Table, "chapters");
        Records.erase(Records.begin() + Choice);
        for (auto &File : Session.Documents)
          if (File.Active && !File.Catalog && File.StoryID == ID &&
              File.Table["chapter"].value<std::string>() == Chapter.ID)
            File.Table.erase("chapter");
      }
    });
  };
  auto NodeMenu = [&] {
    if (static_cast<size_t>(SelectedNode) >= CanvasItems.size())
      return;
    const auto Selected = CanvasItems[SelectedNode];
    if (Selected.Add)
      return;
    if (Selected.Link) {
      for (size_t Index = 0; Index < CanvasItems.size(); ++Index) {
        const auto &Item = CanvasItems[Index];
        if (Item.DocumentIndex == Selected.DocumentIndex && !Item.Add &&
            !Item.Link) {
          SelectedNode = static_cast<int>(Index);
          return;
        }
      }
      return;
    }
    const auto *File = CurrentFile();
    if (!File)
      return;
    int Choice = -1;
    Screen.WithRestoredIO([&] {
      Choice = select("Node: " + storyDisplayName(File->Table),
                      {"Edit node file", "Rename", "Assign chapter",
                       "Add branch", "Connect existing node",
                       "Remove connection", "Make story start", "Delete node"});
    })();
    if (Choice == 0)
      OpenNode();
    else if (Choice == 1)
      RenameNode();
    else if (Choice == 2)
      Chapters(true);
    else if (Choice == 3)
      AddBranch();
    else if (Choice == 4)
      ConnectExisting();
    else if (Choice == 5)
      RemoveConnection();
    else if (Choice == 6)
      StartNode();
    else if (Choice == 7)
      RemoveNode();
  };
  auto Menu = [&] {
    const std::vector<std::string> Choices{"Save",
                                           "Undo",
                                           "Redo",
                                           "Save and preview",
                                           "Manage chapters",
                                           "Story settings",
                                           "Validate story",
                                           "Switch story",
                                           "Close editor"};
    int Choice = -1;
    Screen.WithRestoredIO([&] { Choice = select("Story menu", Choices); })();
    if (Choice == 0)
      Save();
    else if (Choice == 1)
      Action([&] { Session.undo(); });
    else if (Choice == 2)
      Action([&] { Session.redo(); });
    else if (Choice == 3)
      Preview();
    else if (Choice == 4)
      Chapters(false);
    else if (Choice == 5)
      StorySettings();
    else if (Choice == 6)
      Validate();
    else if (Choice == 7)
      Leave(true);
    else if (Choice == 8)
      Leave(false);
  };
  Refresh();
  // Wraps drawStoryCanvas inside FTXUI Renderer + status/hint footer.
  auto Content = ftxui::Renderer([&] {
    return ftxui::canvas([&](ftxui::Canvas &Surface) {
             drawStoryCanvas(Surface, Viewport, CanvasItems,
                             static_cast<size_t>(SelectedNode));
           }) |
           ftxui::flex;
  });
  auto View = ftxui::Renderer(Content, [&] {
    std::string Details = "Select a node or a plus control.";
    if (const auto *File = CurrentFile()) {
      Details =
          storyDisplayName(File->Table) + " | Chapter: " +
          (CanvasItems[SelectedNode].ChapterTitle.empty()
               ? std::string("No chapter")
               : CanvasItems[SelectedNode].ChapterTitle) +
          " | Scene: " + File->Table["scene"].value<std::string>().value_or("");
      if (CanvasItems[SelectedNode].Add)
        Details = "Add a branch from " + storyDisplayName(File->Table);
      else if (CanvasItems[SelectedNode].Link)
        Details = "Link to " + storyDisplayName(File->Table);
    }
    return ftxui::vbox(
        {ftxui::text("TEngine Story Builder - " + ID +
                     (Session.dirty() ? " [Modified]" : "")) |
             ftxui::bold,
         ftxui::text("STORY GRAPH") | ftxui::bold |
             ftxui::color(ftxui::Color::RGB(95, 205, 215)),
         ftxui::paragraph(Details) |
             ftxui::size(ftxui::HEIGHT, ftxui::LESS_THAN, 2),
         Content->Render() | ftxui::vscroll_indicator | ftxui::frame |
             ftxui::flex | ftxui::border,
         ftxui::paragraph(Session.Status) |
             ftxui::size(ftxui::HEIGHT, ftxui::LESS_THAN, 2),
         ftxui::text("Arrows/hjkl: Move  Esc: Menu"),
         ftxui::text(CanvasItems[SelectedNode].Add ? "Enter: Add branch"
                     : CanvasItems[SelectedNode].Link
                         ? "Enter: Go to node"
                         : "Enter: Node actions  Tab: Edit node file")});
  });
  // Dispatches Enter (edit/add/follow link), Delete, and directional card selection.
  Screen.Loop(ftxui::CatchEvent(View, [&](ftxui::Event Event) {
    if (Event == ftxui::Event::Escape)
      Menu();
    else if (Event == ftxui::Event::CtrlC)
      Leave(false);
    else if (Event == ftxui::Event::Tab)
      OpenNode();
    else if (Event == ftxui::Event::Return) {
      if (CanvasItems[SelectedNode].Add)
        AddBranch();
      else
        NodeMenu();
    } else {
      int X = 0;
      int Y = 0;
      if (Event == ftxui::Event::ArrowLeft ||
          Event == ftxui::Event::Character('h'))
        X = -1;
      else if (Event == ftxui::Event::ArrowRight ||
               Event == ftxui::Event::Character('l'))
        X = 1;
      else if (Event == ftxui::Event::ArrowUp ||
               Event == ftxui::Event::Character('k'))
        Y = -1;
      else if (Event == ftxui::Event::ArrowDown ||
               Event == ftxui::Event::Character('j'))
        Y = 1;

      if (!X && !Y)
        return false;
      SelectedNode = static_cast<int>(storyItemInDirection(
          CanvasItems, static_cast<size_t>(SelectedNode), X, Y));
    }
    return true;
  }));
  return SelectAnotherStory;
}

int editStory(const Project &Project, const std::string &ID,
              const ToolSettings &Settings) {
  if (!terminalAttached())
    fail("story edit requires an interactive terminal");
  std::string NextStory = ID.empty() ? Project.DefaultStory : ID;
  if (NextStory.empty() && Project.Stories.size() == 1)
    NextStory = Project.Stories.front().StoryID;
  while (true) {
    if (!NextStory.empty()) {
      const auto Current = take(discoverProject(Project.Directory));
      const bool SelectStory = editStoryProgram(Current, NextStory, Settings);
      NextStory.clear();
      if (!SelectStory)
        return 0;
    }
    const auto Current = take(discoverProject(Project.Directory));
    std::vector<std::string> Names;
    for (const auto &Story : Current.Stories)
      Names.push_back(Story.StoryID);
    Names.push_back(Current.Stories.empty() ? "Create story" : "+ New story");
    Names.push_back("Back");
    const int Choice = select(
        Current.Stories.empty() ? "Create the game's story" : "Select story",
        Names);
    if (Choice < 0 || static_cast<size_t>(Choice) == Names.size() - 1)
      return 0;
    if (static_cast<size_t>(Choice) < Current.Stories.size()) {
      NextStory = Current.Stories[Choice].StoryID;
      continue;
    }
    if (Current.Maps.empty()) {
      showText("Cannot create story",
               "Create a scene before creating a story.");
      continue;
    }
    std::vector<std::string> Existing;
    for (const auto &Story : Current.Stories)
      Existing.push_back(Story.StoryID);
    auto NewID = storyIdentifier("main", Existing);
    while (fs::exists(Current.AssetDirectory / "story" / physical(NewID))) {
      Existing.push_back(NewID);
      NewID = storyIdentifier("main", Existing);
    }
    std::vector<std::string> Scenes;
    for (const auto &Map : Current.Maps)
      Scenes.push_back(Map.SceneID);
    const int Scene = select("Starting scene", Scenes);
    if (Scene < 0)
      continue;
    if (!confirm(
            "Create story? Updating game.toml normalizes its TOML and may remove comments."))
      continue;
    const auto Result = createStory(Current, NewID, Scenes[Scene]);
    if (Result)
      showText("Cannot create story", Result.toString());
    else
      NextStory = NewID;
  }
}

namespace {
class PreviewHost final : public story::Host {
public:
  std::optional<story::NodeEntry> Pending;
  std::function<Error(const story::ActionInvocation &)> Action;

  Error requestNodeEntry(const story::NodeEntry &Entry) override {
    Pending = Entry;
    return Error::success();
  }

  Error invoke(const story::ActionInvocation &Invocation) override {
    return Action(Invocation);
  }
};
} // namespace

static std::string bankText(const persistence::Bank &Bank) {
  toml::table Table;
  const auto Snapshot = Bank.snapshot();
  for (const auto &[Key, Value] : Snapshot.values())
    std::visit([&](const auto &Scalar) { Table.insert(Key, Scalar); }, Value);
  return tomlText(Table);
}

static persistence::Bank parseBank(const std::string &Text) {
  const auto Table = toml::parse(Text);
  persistence::Bank Bank;
  for (const auto &[Key, Value] : Table) {
    persistence::Value Scalar;
    if (Value.is_boolean())
      Scalar = Value.as_boolean()->get();
    else if (Value.is_integer())
      Scalar = Value.as_integer()->get();
    else if (Value.is_floating_point())
      Scalar = Value.as_floating_point()->get();
    else if (Value.is_string())
      Scalar = Value.as_string()->get();
    else
      fail(
          "bank values must be booleans, integers, floating-point numbers, or strings");
    require(Bank.set(std::string(Key.str()), std::move(Scalar)));
  }
  return Bank;
}

/// Runs an interactive fullscreen story playback preview with variable bank inspection.
int previewStory(const Project &Project, const std::string &ID,
                 const ToolSettings &Settings) {
  if (!terminalAttached())
    fail("story preview requires an interactive terminal");
  Arguments Validation;
  Validation.StoryID = ID;
  Validation.ShaderCompiler = Settings.ShaderCompiler;
  auto Compiled = validateContent(Project, Validation);
  if (!Compiled.valid()) {
    printDiagnostics(Compiled.Diagnostics, false);
    return 1;
  }
  if (Compiled.Stories.empty())
    fail("story has no compiled program");
  auto Program = std::make_shared<const story::Program>(
      std::move(Compiled.Stories.front().Program));
  persistence::Bank Bank;
  persistence::Bank Seed;
  PreviewHost Host;
  std::unique_ptr<story::Interpreter> Interpreter;
  std::vector<std::string> Transcript;
  std::vector<std::string> ChoiceLabels;
  std::vector<std::string> ChoiceIDs;
  std::string Status =
      "Temporary bank; game defaults and C++ actions are not executed.";
  int SelectedChoice = 0;
  bool ShowBank = false;
  // Uses ScreenInteractive::Fullscreen, ftxui::Menu for choices, Renderer, and CatchEvent.
  auto Screen = ftxui::ScreenInteractive::Fullscreen();
  Screen.TrackMouse(false);
  Screen.ForceHandleCtrlC(false);
  Host.Action = [&](const story::ActionInvocation &Invocation) -> Error {
    return guard([&]() -> Error {
      std::ostringstream Text;
      Text << "Action " << Invocation.ID << ". No game code runs. ";
      for (const auto &[Name, Value] : Invocation.Arguments)
        std::visit(
            [&](const auto &Scalar) {
              Text << Name << " = " << Scalar << "; ";
            },
            Value);
      Transcript.push_back("[action] " + Invocation.ID);
      const int Choice = select(
          Text.str(),
          {"Simulate success", "Edit bank and succeed", "Simulate failure"},
          true);
      if (Choice == 0)
        return Error::success();
      if (Choice != 1)
        return makeError("preview stopped at game action: " + Invocation.ID);
      const auto Response =
          prompt("Bank after simulated success (TOML)", bankText(Bank));
      if (!Response)
        return makeError("preview stopped at game action: " + Invocation.ID);
      const auto ResponseBank = parseBank(*Response);
      require(Bank.restore(ResponseBank.snapshot()));
      return Error::success();
    });
  };
  auto Pump = [&] {
    const auto Before = Bank.snapshot();
    for (size_t I = 0; I < 10000; ++I) {
      if (Host.Pending) {
        auto Entry = std::move(*Host.Pending);
        Host.Pending.reset();
        require(Interpreter->activateNode(Entry));
        Transcript.push_back("[node] " + Entry.Position.NodeID + " [scene] " +
                             Entry.SceneID);
      }
      if (Interpreter->status().State != story::ExecutionState::Running)
        break;
      require(Interpreter->advance());
      if (I == 9999)
        fail("preview transition limit reached");
    }
    const auto After = Bank.snapshot();
    for (const auto &[Key, Value] : After.values()) {
      const auto Previous = Before.values().find(Key);
      if (Previous == Before.values().end() || Previous->second != Value) {
        std::ostringstream Text;
        std::visit(
            [&](const auto &Scalar) {
              Text << "[bank] " << Key << " = " << std::boolalpha << Scalar;
            },
            Value);
        Transcript.push_back(Text.str());
      }
    }
    ChoiceLabels.clear();
    ChoiceIDs.clear();
    const auto &State = Interpreter->status();
    if (const auto *Dialogue =
            std::get_if<story::DialoguePrompt>(&State.Presentation))
      Transcript.push_back(Dialogue->Speaker + ": " + Dialogue->Text);
    if (const auto *Choice =
            std::get_if<story::ChoicePrompt>(&State.Presentation)) {
      Transcript.push_back(Choice->Speaker + ": " + Choice->Text);
      for (const auto &Option : Choice->Options) {
        ChoiceLabels.push_back(Option.Text);
        ChoiceIDs.push_back(Option.ID);
      }
    }
    SelectedChoice = 0;
    if (State.State == story::ExecutionState::Completed)
      Status = "Story completed.";
    else if (State.State == story::ExecutionState::WaitingForEvent)
      Status = "Waiting for event: " + State.WaitingForEvent;
    else if (State.State == story::ExecutionState::Failed)
      Status = State.Failure.toString();
    else
      Status = "Node: " + State.Position.NodeID;
  };
  auto Action = [&](const std::function<void()> &Function) {
    Screen.WithRestoredIO([&] {
      // Serialize all modified TOML documents atomically; Session::save restores on failure.
      auto Result = guard([&]() -> Error {
        Function();
        return Error::success();
      });
      if (Result)
        Status = Result.toString();
    })();
  };
  auto Restart = [&] {
    Action([&] {
      require(Bank.restore(Seed.snapshot()));
      Transcript.clear();
      Host.Pending.reset();
      Interpreter = take(story::Interpreter::create(Program, Bank, Host));
      require(Interpreter->start());
      Pump();
    });
  };
  auto Continue = [&] {
    Action([&] {
      if (!Interpreter)
        return;
      const auto &State = Interpreter->status();
      if (const auto *Dialogue =
              std::get_if<story::DialoguePrompt>(&State.Presentation))
        require(Interpreter->continueDialogue(Dialogue->ID));
      else if (const auto *Choice =
                   std::get_if<story::ChoicePrompt>(&State.Presentation)) {
        if (static_cast<size_t>(SelectedChoice) >= ChoiceIDs.size())
          return;
        Transcript.push_back("> " + ChoiceLabels[SelectedChoice]);
        require(Interpreter->choose(Choice->ID, ChoiceIDs[SelectedChoice]));
      }
      Pump();
    });
  };
  auto EditBank = [&] {
    Action([&] {
      const auto Values =
          prompt("Temporary bank (TOML). Also becomes the restart seed.",
                 bankText(Bank));
      if (!Values)
        return;
      auto Edited = parseBank(*Values);
      require(Bank.restore(Edited.snapshot()));
      require(Seed.restore(Edited.snapshot()));
      Status =
          "Temporary bank updated. Restart to re-evaluate a failed instruction or existing prompt.";
    });
  };
  auto Publish = [&] {
    Action([&] {
      if (!Interpreter)
        return;
      const auto EventID =
          prompt("Event ID", Interpreter->status().WaitingForEvent);
      if (!EventID)
        return;
      const auto Values = prompt("Event values (TOML)", "");
      if (!Values)
        return;
      const auto EventBank = parseBank(*Values);
      story::Event Event;
      Event.ID = *EventID;
      Event.Values = EventBank.snapshot().values();
      require(Interpreter->publish(std::move(Event)));
      Pump();
    });
  };
  Restart();
  ftxui::MenuOption Wrapped;
  Wrapped.entries_option.transform = [](const ftxui::EntryState &State) {
    auto Row = ftxui::paragraph(State.label);
    if (State.focused)
      Row |= ftxui::inverted;
    return Row;
  };
  auto Choices = ftxui::Menu(&ChoiceLabels, &SelectedChoice, Wrapped);
  auto Menu = [&] {
    int Choice = -1;
    Screen.WithRestoredIO([&] {
      Choice = select("Story preview", {"Restart", "Transcript", "Debugging",
                                        "Close preview", "Back"});
    })();
    if (Choice == 0)
      Restart();
    else if (Choice == 1) {
      Screen.WithRestoredIO([&] { select("Transcript", Transcript, true); })();
    } else if (Choice == 2) {
      int Debug = -1;
      Screen.WithRestoredIO([&] {
        Debug = select("Temporary state - no scenes or game code",
                       {"Edit bank", "Publish event",
                        ShowBank ? "Hide bank" : "Show bank", "Back"});
      })();
      if (Debug == 0)
        EditBank();
      else if (Debug == 1)
        Publish();
      else if (Debug == 2)
        ShowBank = !ShowBank;
    } else if (Choice == 3)
      Screen.Exit();
  };
  auto View = ftxui::Renderer(Choices, [&] {
    ftxui::Elements Lines;
    for (size_t I = 0; I < Transcript.size(); ++I) {
      auto Line = ftxui::paragraph(Transcript[I]);
      if (I + 1 == Transcript.size())
        Line |= ftxui::focus;
      Lines.push_back(std::move(Line));
    }
    ftxui::Element Body = ftxui::vbox(std::move(Lines)) | ftxui::frame |
                          ftxui::flex | ftxui::border;
    if (ShowBank) {
      const auto BankPanel = ftxui::vbox({ftxui::text("TEMPORARY BANK"),
                                          ftxui::paragraph(bankText(Bank))}) |
                             ftxui::border;
      Body = ftxui::vbox(
          {Body, BankPanel | ftxui::size(ftxui::HEIGHT, ftxui::LESS_THAN, 8)});
    }
    return ftxui::vbox(
        {ftxui::text("Story Preview - " + ID) | ftxui::bold,
         ftxui::paragraph(
             "Story only | Temporary state | No scenes or game code"),
         Body | ftxui::flex,
         Choices->Render() | ftxui::frame |
             ftxui::size(ftxui::HEIGHT, ftxui::LESS_THAN, 8),
         ftxui::paragraph(Status) |
             ftxui::size(ftxui::HEIGHT, ftxui::LESS_THAN, 2),
         ftxui::text("Arrows: Choose  Enter: Next  Esc: Menu")});
  });
  Screen.Loop(ftxui::CatchEvent(View, [&](ftxui::Event Event) {
    if (Event == ftxui::Event::Escape)
      Menu();
    else if (Event == ftxui::Event::CtrlC)
      Screen.Exit();
    else if (Event == ftxui::Event::Return)
      Continue();
    else
      return false;
    return true;
  }));
  return 0;
}

/// Runs the top-level project dashboard using a fullscreen ftxui::Menu.
int dashboard(Arguments Args, const ToolSettings &Settings) {
  // ScreenInteractive::Fullscreen + ftxui::Menu + CatchEvent + Renderer.
  auto Screen = ftxui::ScreenInteractive::Fullscreen();
  Screen.TrackMouse(false);
  Screen.ForceHandleCtrlC(false);
  std::vector<std::string> Actions{
      "Create project",  "Select project", "Edit map", "Edit story",
      "Create map",      "Validate",       "Build",    "Run",
      "Inspect project", "Doctor",         "Quit"};
  int Selected = 0;
  std::string Status;
  auto Found =
      guard([&]() -> Expected<fs::path> { return resolveProjectRoot(Args); });
  if (Found) {
    Args.ProjectDirectory = *Found;
    Args.ExplicitProject = true;
  }
  auto Menu = ftxui::Menu(&Actions, &Selected);
  auto Activate = [&] {
    Screen.WithRestoredIO([&] {
      // Serialize all modified TOML documents atomically; Session::save restores on failure.
      auto Result = guard([&]() -> Error {
        if (Selected == 10) {
          Screen.Exit();
          return Error::success();
        }
        if (Selected == 0 || Selected == 1) {
          const auto Path = prompt(Selected == 0 ? "New project directory"
                                                 : "Project directory");
          if (!Path)
            return Error::success();
          if (Selected == 0)
            require(createProject(physical(*Path)));
          Args.ProjectDirectory = detail::absolute(physical(*Path));
          Args.ExplicitProject = true;
          resolveProjectRoot(Args);
          return Error::success();
        }
        Arguments Command = Args;
        if (Selected == 9)
          Command.Action = Command::Doctor;
        else {
          const auto Project = take(discoverProject(resolveProjectRoot(Args)));
          if (Selected == 2) {
            editMap(Project, {}, Settings);
            return Error::success();
          }
          if (Selected == 3) {
            editStory(Project, {}, Settings);
            return Error::success();
          }
          if (Selected == 4) {
            const auto ID = prompt("New map ID");
            if (ID)
              require(createMap(Project, *ID));
            return Error::success();
          }
          Command.Action = Selected == 5   ? Command::Validate
                           : Selected == 6 ? Command::Build
                           : Selected == 7 ? Command::Run
                                           : Command::ProjectInspect;
        }
        const auto Code = executeCommand(Command);
        const auto Continue = prompt("Command exited " + std::to_string(Code) +
                                     ". Press Apply to return.");
        Status = "Last command exit: " + std::to_string(Code);
        return Error::success();
      });
      if (Result)
        Status = Result.toString();
    })();
  };
  auto Controls = ftxui::CatchEvent(Menu, [&](ftxui::Event Event) {
    if (Event == ftxui::Event::Return) {
      Activate();
      return true;
    }
    if (Event == ftxui::Event::Escape || Event == ftxui::Event::CtrlC ||
        Event == ftxui::Event::Character('q')) {
      Screen.Exit();
      return true;
    }
    return false;
  });
  auto View = ftxui::Renderer(Controls, [&] {
    return ftxui::vbox(
               {ftxui::text("TEngine Development") | ftxui::bold,
                ftxui::text(Args.ExplicitProject ? utf8(Args.ProjectDirectory)
                                                 : "No project selected"),
                ftxui::separator(),
                Menu->Render() | ftxui::vscroll_indicator | ftxui::frame |
                    ftxui::flex,
                ftxui::paragraph(Status),
                ftxui::text("Enter: Select   Q/Esc: Quit")}) |
           ftxui::border;
  });
  Screen.Loop(View);
  return 0;
}
} // namespace tengine::cli::detail

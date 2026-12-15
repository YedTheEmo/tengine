#include "Runtime.h"

#include <toml.hpp>

#include <algorithm>
#include <fstream>
#include <iostream>
#include <iterator>
#include <stdexcept>

namespace tengine::application {

template <class T> static T take(Expected<T> V) {
  if (!V)
    throw std::runtime_error(V.takeError().toString());
  return std::move(*V);
}

static void keys(const toml::table &Table,
                 std::initializer_list<std::string_view> Allowed) {
  for (const auto &[K, V] : Table)
    if (std::find(Allowed.begin(), Allowed.end(), K.str()) == Allowed.end())
      throw std::runtime_error("unknown runtime descriptor key: " +
                               std::string(K.str()));
}

static std::string text(const toml::table &Table, std::string_view Key,
                        bool Required = true) {
  const auto *Node = Table.get(Key);
  if (!Node && !Required)
    return {};
  if (!Node || !Node->is_string() ||
      (Required && Node->value<std::string>()->empty()))
    throw std::runtime_error("runtime descriptor requires string: " +
                             std::string(Key));
  return *Node->value<std::string>();
}

template <class F>
static void records(const toml::table &Table, std::string_view Key,
                    F Function) {
  const auto *Node = Table.get(Key);
  if (!Node)
    return;
  if (!Node->is_array())
    throw std::runtime_error("runtime descriptor requires array: " +
                             std::string(Key));
  for (const auto &Record : *Node->as_array()) {
    if (!Record.is_table())
      throw std::runtime_error("runtime descriptor requires table entries");
    Function(*Record.as_table());
  }
}

int run(Game &Game, int Argc, const char *const *Argv, const Options &Options) {
  try {
    detail::Runtime Runtime(Game, Options);
    if (auto Failure = detail::loadLaunch(Runtime, Argc, Argv)) {
      std::cerr << Failure.toString() << '\n';
      return 1;
    }
    return detail::executeRuntime(Runtime);
  } catch (const std::exception &Exception) {
    std::cerr << "tengine: " << Exception.what() << '\n';
    return 1;
  }
}

Error detail::loadLaunch(Runtime &Application, int Argc,
                         const char *const *Argv) {
  try {
    std::filesystem::path Descriptor;
    bool Explicit = false;
    for (int I = 1; I < Argc; ++I) {
      if (!Argv || !Argv[I])
        return makeError("tengine: invalid game arguments");
      std::string Argument = Argv[I];
      if (Argument == "--engine-descriptor") {
        if (Explicit)
          return makeError("tengine: invalid runtime descriptor argument");
        ++I;
        if (I >= Argc || !Argv[I] || !*Argv[I])
          return makeError("tengine: invalid runtime descriptor argument");
        Descriptor =
            std::filesystem::absolute(std::filesystem::u8path(Argv[I]));
        Explicit = true;
      } else if (Argument == "--fullscreen" || Argument == "--windowed") {
        const bool Fullscreen = Argument == "--fullscreen";
        if (Application.FullscreenOverride &&
            *Application.FullscreenOverride != Fullscreen)
          return makeError("tengine: contradictory display overrides");
        Application.FullscreenOverride = Fullscreen;
      } else if (Argument.starts_with("--engine-"))
        return makeError("tengine: unknown engine launch argument: " +
                         Argument);
    }

    // Default to the descriptor beside the executable.
    if (!Explicit)
      Descriptor = take(platform::storage::executableDirectory()) /
                   "tengine.runtime.toml";
    if (!std::filesystem::exists(Descriptor) && !Explicit)
      return Error::success();
    if (std::filesystem::file_size(Descriptor) > 1024 * 1024)
      return makeError("tengine: runtime descriptor exceeds size limit");
    std::ifstream Input(Descriptor, std::ios::binary);
    if (!Input)
      return makeError("tengine: cannot read runtime descriptor");
    std::string Text((std::istreambuf_iterator<char>(Input)),
                     std::istreambuf_iterator<char>());
    if (Input.bad())
      return makeError("tengine: incomplete runtime descriptor read");
    const auto DescriptorName = Descriptor.generic_u8string();
    auto DescriptorTable = toml::parse(
        Text, std::string(reinterpret_cast<const char *>(DescriptorName.data()),
                          DescriptorName.size()));
    keys(DescriptorTable,
         {"version", "content", "default_story", "mounts", "maps", "stories"});
    auto Version = DescriptorTable["version"].value<int64_t>();
    if (!Version || *Version != 1)
      return makeError("tengine: unsupported runtime descriptor version");

    persistence::ContentIdentity Identity;
    if (auto *ContentNode = DescriptorTable.get("content")) {
      if (!ContentNode->is_table())
        return makeError("tengine: descriptor content must be a table");
      auto &ContentTable = *ContentNode->as_table();
      keys(ContentTable, {"game_id", "version"});
      Identity = {text(ContentTable, "game_id", false),
                  text(ContentTable, "version", false)};
    }
    if (Application.Config.Persistence) {
      auto &Expected = Application.Config.Persistence->Content;
      if (Expected.GameID.empty())
        Expected.GameID = Identity.GameID;
      if (Expected.ContentVersion.empty())
        Expected.ContentVersion = Identity.ContentVersion;
      if ((!Identity.GameID.empty() || !Identity.ContentVersion.empty()) &&
          Expected != Identity)
        return makeError(
            "tengine: game persistence identity conflicts with deployment content");
    }

    // Resolve content paths relative to the descriptor.
    std::vector<assets::vfs::Mount> Mounts;
    records(DescriptorTable, "mounts", [&](const toml::table &MountTable) {
      keys(MountTable, {"kind", "source", "prefix"});
      const auto Kind = text(MountTable, "kind");
      if (Kind != "directory" && Kind != "package")
        throw std::runtime_error("unknown deployment mount kind");
      auto Source = std::filesystem::u8path(text(MountTable, "source"));
      if (Source.is_relative())
        Source = Descriptor.parent_path() / Source;
      Mounts.push_back(
          {Kind == "directory" ? assets::vfs::MountKind::Directory
                               : assets::vfs::MountKind::Package,
           Source.lexically_normal(),
           take(assets::vfs::Path::parse(text(MountTable, "prefix", false)))});
    });
    if (Mounts.empty())
      return makeError("tengine: deployment descriptor needs content mounts");
    Application.Config.Assets.Content.Mounts = std::move(Mounts);
    records(DescriptorTable, "maps", [&](const toml::table &MapTable) {
      keys(MapTable, {"id", "resource"});
      auto ID = text(MapTable, "id");
      auto Resource =
          take(assets::vfs::Path::parse(text(MapTable, "resource")));
      if (!Application.DefaultScenes.insert(ID).second)
        throw std::runtime_error("duplicate deployment scene ID");
      Application.SceneFactories.emplace(
          ID, [Resource](const persistence::BankSnapshot &) {
            return scene::SceneDefinition::fromHexMap(Resource);
          });
    });
    records(DescriptorTable, "stories", [&](const toml::table &StoryTable) {
      keys(StoryTable, {"id", "program"});
      auto ID = text(StoryTable, "id");
      auto Program =
          take(assets::vfs::Path::parse(text(StoryTable, "program")));
      if (!Application.DefaultStories.insert(ID).second)
        throw std::runtime_error("duplicate deployment story ID");
      Application.Stories.emplace(ID, std::move(Program));
    });
    Application.SelectedStory = text(DescriptorTable, "default_story", false);
    if (!Application.SelectedStory.empty() &&
        !Application.Stories.contains(Application.SelectedStory))
      return makeError("tengine: deployment selects an unregistered story");
    return Error::success();
  } catch (const std::exception &Exception) {
    return makeError(std::string("tengine: deployment: ") + Exception.what());
  }
}
} // namespace tengine::application

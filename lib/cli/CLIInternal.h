#ifndef TENGINE_LIB_CLI_CLIINTERNAL_H
#define TENGINE_LIB_CLI_CLIINTERNAL_H

#include "Interrupt.h"
#include "tengine/CLI/CLI.h"
#include "tengine/Platform/Storage/Storage.h"

#include <toml.hpp>

#include <algorithm>
#include <chrono>
#include <cwctype>
#include <fstream>
#include <functional>
#include <initializer_list>
#include <set>
#include <sstream>
#include <stdexcept>
#include <string_view>
#include <utility>

namespace tengine::cli::detail {
namespace fs = std::filesystem;
namespace vfs = assets::vfs;

struct Failure {
  Error Value;
};

struct LocatedFailure : Failure {
  story::SourceLocation Source;
  std::string Message;
};

inline void require(Error Error) {
  if (Error)
    throw Failure{std::move(Error)};
}

[[noreturn]] inline void fail(std::string Text) {
  throw Failure{makeError("tengine: " + std::move(Text))};
}

template <class T> T take(Expected<T> Result) {
  if (!Result)
    throw Failure{Result.takeError()};
  return std::move(*Result);
}

template <class F> auto guard(F &&Function) -> decltype(Function()) {
  try {
    return Function();
  } catch (const Failure &Error) {
    return Error.Value;
  } catch (const std::exception &Error) {
    return makeError(std::string("tengine: ") + Error.what());
  }
}

inline std::string utf8(const fs::path &Path) {
  const auto UTF8Path = Path.generic_u8string();
  return {reinterpret_cast<const char *>(UTF8Path.data()), UTF8Path.size()};
}

inline fs::path physical(const std::string &Text) { return fs::u8path(Text); }

inline std::string readText(const fs::path &Path,
                            uint64_t Limit = 16 * 1024 * 1024) {
  std::ifstream InputStream(Path, std::ios::binary | std::ios::ate);
  if (!InputStream || InputStream.tellg() < 0 ||
      static_cast<uint64_t>(InputStream.tellg()) > Limit)
    fail("cannot read source: " + utf8(Path));
  std::string Text(static_cast<size_t>(InputStream.tellg()), '\0');
  InputStream.seekg(0);
  if (!InputStream.read(Text.data(), static_cast<std::streamsize>(Text.size())))
    fail("incomplete read: " + utf8(Path));
  return Text;
}

inline fs::path absolute(const fs::path &Path,
                         const fs::path &Base = fs::current_path()) {
  return fs::absolute(Path.is_absolute() ? Path : Base / Path)
      .lexically_normal();
}

inline bool within(const fs::path &Path, const fs::path &Root) {
  const auto CanonicalRoot = fs::weakly_canonical(Root);
  const auto CanonicalPath = fs::weakly_canonical(Path);
  auto RootComponent = CanonicalRoot.begin();
  auto PathComponent = CanonicalPath.begin();
  for (; RootComponent != CanonicalRoot.end();
       ++RootComponent, ++PathComponent) {
    if (PathComponent == CanonicalPath.end())
      return false;
#ifdef _WIN32
    auto RootComponentName = RootComponent->native();
    auto PathComponentName = PathComponent->native();
    std::transform(RootComponentName.begin(), RootComponentName.end(),
                   RootComponentName.begin(),
                   [](wchar_t Character) { return std::towlower(Character); });
    std::transform(PathComponentName.begin(), PathComponentName.end(),
                   PathComponentName.begin(),
                   [](wchar_t Character) { return std::towlower(Character); });
    if (RootComponentName != PathComponentName)
      return false;
#else
    if (*RootComponent != *PathComponent)
      return false;
#endif
  }
  return true;
}

inline void copy(const fs::path &Source, const fs::path &Target) {
  fs::create_directories(Target.parent_path());
  fs::copy_file(Source, Target, fs::copy_options::overwrite_existing);
}

inline std::string quoted(const std::string &Value) {
  std::ostringstream QuotedText;
  QuotedText << toml::value<std::string>(Value);
  return QuotedText.str();
}

inline std::string cmakeQuote(const fs::path &Path) {
  std::string PathText = utf8(Path);
  std::string QuotedText = "\"";
  for (char Character : PathText) {
    if (Character == '"' || Character == '$' || Character == ';' ||
        Character == '\\')
      QuotedText += '\\';
    QuotedText += Character;
  }
  return QuotedText + "\"";
}

struct Parser {
  [[noreturn]] static void error(const toml::node &Node,
                                 const std::string &Text) {
    const auto &SourceLocation = Node.source();
    const auto Path =
        SourceLocation.path ? *SourceLocation.path : std::string("<input>");
    throw LocatedFailure{
        {makeError("tengine: " + Path + ":" +
                   std::to_string(SourceLocation.begin.line) + ":" +
                   std::to_string(SourceLocation.begin.column) + ": " + Text)},
        {Path, SourceLocation.begin.line, SourceLocation.begin.column},
        Text};
  }

  static void keys(const toml::table &Table,
                   std::initializer_list<std::string_view> Allowed) {
    for (const auto &[Key, Entry] : Table)
      if (std::find(Allowed.begin(), Allowed.end(), Key.str()) == Allowed.end())
        error(Entry, "unknown key: " + std::string(Key.str()));
  }

  static std::string text(const toml::table &Table, std::string_view Key,
                          std::string Default = {}, bool Required = false) {
    const auto *Node = Table.get(Key);
    if (!Node) {
      if (Required)
        error(Table, "missing string: " + std::string(Key));
      return Default;
    }
    auto StringValue = Node->value<std::string>();
    if (!Node->is_string() || !StringValue ||
        (Required && StringValue->empty()))
      error(*Node, "expected nonempty string: " + std::string(Key));
    return *StringValue;
  }

  static bool boolean(const toml::table &Table, std::string_view Key,
                      bool Default = false) {
    auto *Node = Table.get(Key);
    if (!Node)
      return Default;
    if (!Node->is_boolean())
      error(*Node, "expected boolean");
    return *Node->value<bool>();
  }

  static const toml::table *table(const toml::table &Table,
                                  std::string_view Key) {
    auto *Node = Table.get(Key);
    if (!Node)
      return nullptr;
    if (!Node->is_table())
      error(*Node, "expected table");
    return Node->as_table();
  }

  static std::vector<std::string> strings(const toml::table &Table,
                                          std::string_view Key) {
    auto *Node = Table.get(Key);
    if (!Node)
      return {};
    if (!Node->is_array())
      error(*Node, "expected string array");
    std::vector<std::string> Strings;
    for (const auto &Element : *Node->as_array()) {
      if (!Element.is_string())
        error(Element, "expected string");
      Strings.push_back(*Element.value<std::string>());
    }
    return Strings;
  }

  template <class F>
  static void records(const toml::table &Table, std::string_view Key,
                      F Function) {
    auto *Node = Table.get(Key);
    if (!Node)
      return;
    if (!Node->is_array())
      error(*Node, "expected array of tables");
    for (const auto &Record : *Node->as_array()) {
      if (!Record.is_table())
        error(Record, "expected table");
      Function(*Record.as_table());
    }
  }

  static assets::vfs::Path path(const toml::table &Table,
                                std::string_view Key) {
    const auto PathText = text(Table, Key, {}, true);
    return take(assets::vfs::Path::parse(PathText));
  }
};

std::filesystem::path enginePackage();
Error validateProjectName(const std::string &Name);
Expected<BuildResult> buildProject(const Project &Project,
                                   const BuildOptions &Options,
                                   const std::function<Error()> &BeforePublish);
std::vector<std::filesystem::path>
watchPaths(const Project &Project, const std::filesystem::path &Output);
int watchProject(const Arguments &Args, const Project &Project,
                 BuildResult Build);
ProcessOptions launchOptions(const BuildResult &Build,
                             const LaunchOptions &Options);
Error writeDescriptor(const Project &Project, const fs::path &Directory,
                      std::span<const assets::vfs::Mount> Mounts, bool Packed,
                      const fs::path &RuntimeDirectory = {});
} // namespace tengine::cli::detail

#endif // TENGINE_LIB_CLI_CLIINTERNAL_H

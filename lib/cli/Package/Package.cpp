#include "CLIInternal.h"
#include "VFS/PackageFormat.h"

#include <array>
#include <atomic>
#include <limits>

namespace tengine::cli {
using namespace detail;
namespace vfs = assets::vfs;

Expected<vfs::PackageIndex>
buildPackageIndex(std::span<const ContentEntry> Entries) {
  return guard([&]() -> Expected<vfs::PackageIndex> {
    std::vector<ContentEntry> Sorted(Entries.begin(), Entries.end());
    std::sort(Sorted.begin(), Sorted.end(), [](const auto &A, const auto &B) {
      return A.LogicalPath.string() < B.LogicalPath.string();
    });

    // Reserve the complete index before assigning payload offsets.
    uint64_t Offset = vfs::detail::PackageHeaderSize;
    for (const auto &Entry : Sorted) {
      auto Size = Entry.LogicalPath.string().size();
      if (Size > std::numeric_limits<uint32_t>::max() ||
          Offset > std::numeric_limits<uint64_t>::max() -
                       vfs::detail::PackageEntrySize - Size)
        fail("package index overflow");
      Offset += vfs::detail::PackageEntrySize + Size;
    }

    vfs::PackageIndex Index;
    for (const auto &Entry : Sorted) {
      auto Size = fs::file_size(Entry.Source);
      if (Offset > std::numeric_limits<uint64_t>::max() - Size)
        fail("package payload overflow");
      Index.Entries.push_back({Entry.LogicalPath, Entry.Type, Offset, Size});
      Offset += Size;
    }
    require(vfs::validate(Index, Offset));
    return Index;
  });
}

Expected<vfs::PackageIndex>
writeContentPackage(const fs::path &Output,
                    std::span<const ContentEntry> Entries) {
  return guard([&]() -> Expected<vfs::PackageIndex> {
    auto Index = take(buildPackageIndex(Entries));
    auto Header = take(vfs::detail::encodePackageIndex(Index));
    auto Destination = detail::absolute(Output);
    fs::create_directories(Destination.parent_path());
    static std::atomic<uint64_t> Serial{0};
    fs::path Scratch;
    for (unsigned I = 0; I < 128; ++I) {
      auto ScratchPath =
          Destination.parent_path() /
          (".tengine-package-" +
           std::to_string(
               std::chrono::steady_clock::now().time_since_epoch().count()) +
           "-" + std::to_string(++Serial));
      if (fs::create_directory(ScratchPath)) {
        Scratch = ScratchPath;
        break;
      }
    }
    if (Scratch.empty())
      fail("cannot allocate package staging directory");
    struct Cleanup {
      fs::path Path;
      ~Cleanup() {
        std::error_code CleanupError;
        fs::remove_all(Path, CleanupError);
      }
    } Cleanup{Scratch};
    const auto Temporary = Scratch / "content.tpkg";
    std::ofstream Out(Temporary, std::ios::binary);
    if (!Out)
      fail("cannot open package output");
    Out.write(reinterpret_cast<const char *>(Header.data()),
              static_cast<std::streamsize>(Header.size()));
    std::map<std::string, fs::path> Sources;
    for (const auto &Entry : Entries)
      Sources.emplace(Entry.LogicalPath.string(), Entry.Source);
    std::array<char, 64 * 1024> Buffer;

    // Copy payloads in index order and reject files that changed size.
    for (const auto &Entry : Index.Entries) {
      std::ifstream In(Sources.at(Entry.LogicalPath.string()),
                       std::ios::binary);
      if (!In)
        fail("cannot open package input: " + Entry.LogicalPath.string());
      uint64_t Remaining = Entry.Size;
      while (Remaining) {
        auto Count = static_cast<std::streamsize>(
            std::min<uint64_t>(Remaining, Buffer.size()));
        if (!In.read(Buffer.data(), Count))
          fail("package input changed while reading: " +
               Entry.LogicalPath.string());
        Out.write(Buffer.data(), Count);
        Remaining -= static_cast<uint64_t>(Count);
      }
      if (In.peek() != std::char_traits<char>::eof())
        fail("package input grew while reading: " + Entry.LogicalPath.string());
    }
    Out.close();
    if (!Out)
      fail("cannot finish package output");
#ifdef _WIN32
    if (fs::exists(Destination))
      fail(
          "package destination already exists; assemble into an empty directory");
#endif
    fs::rename(Temporary, Destination);
    return Index;
  });
}

Error detail::writeDescriptor(const Project &Project, const fs::path &Directory,
                              std::span<const vfs::Mount> Mounts, bool Packed,
                              const fs::path &RuntimeDirectory) {
  return guard([&]() -> Error {
    toml::table Root;
    Root.insert("version", int64_t{1});
    Root.insert("content",
                toml::table{{"game_id", Project.Content.GameID},
                            {"version", Project.Content.ContentVersion}});
    if (!Project.DefaultStory.empty())
      Root.insert("default_story", Project.DefaultStory);
    toml::array MountTables;
    if (Packed)
      MountTables.push_back(toml::table{
          {"kind", "package"}, {"source", "content.tpkg"}, {"prefix", ""}});
    else
      for (const auto &Mount : Mounts) {
        std::error_code RelativePathError;
        const auto &Base =
            RuntimeDirectory.empty() ? Directory : RuntimeDirectory;
        auto Source = fs::relative(Mount.Source, Base, RelativePathError);
        if (RelativePathError || Source.empty())
          Source = Mount.Source;
        MountTables.push_back(toml::table{
            {"kind",
             Mount.Kind == vfs::MountKind::Directory ? "directory" : "package"},
            {"source", utf8(Source)},
            {"prefix", Mount.Prefix.string()}});
      }
    Root.insert("mounts", std::move(MountTables));
    toml::array Maps;
    toml::array Stories;
    for (const auto &Map : Project.Maps)
      Maps.push_back(toml::table{{"id", Map.SceneID},
                                 {"resource", Map.SceneResource.string()}});
    for (const auto &Story : Project.Stories)
      Stories.push_back(toml::table{{"id", Story.StoryID},
                                    {"program", Story.ProgramPath.string()}});
    Root.insert("maps", std::move(Maps));
    Root.insert("stories", std::move(Stories));
    std::ostringstream Text;
    Text << Root;
    return platform::storage::replaceFileAtomically(
        Directory / "tengine.runtime.toml", Text.str());
  });
}

Error package(const Project &Project, const PackageOptions &Options) {
  return guard([&]() -> Error {
    auto Out = detail::absolute(Options.OutputDirectory);
    fs::create_directories(Out);
    auto Copy = [&](const fs::path &Source, const fs::path &Target) {
      if (!fs::exists(Target) || !fs::equivalent(Source, Target))
        detail::copy(Source, Target);
    };
    Copy(Options.Executable, Out / Options.Executable.filename());
    for (const auto &Library : Options.RuntimeLibraries) {
      auto Current = Library;
      std::set<fs::path> Visited;
      while (fs::is_symlink(Current)) {
        if (!Visited.insert(detail::absolute(Current)).second)
          fail("cyclic runtime library alias: " + utf8(Current));
        auto Target = fs::read_symlink(Current);
        auto Destination = Out / Current.filename();
        const bool ExistingAlias =
            fs::is_symlink(Destination) &&
            fs::read_symlink(Destination).filename() == Target.filename();
        if (!ExistingAlias && (!fs::exists(Destination) ||
                               !fs::equivalent(Current, Destination))) {
#ifdef _WIN32
          Copy(Current, Destination);
#else
          fs::create_symlink(Target.filename(), Destination);
#endif
        }
        Current =
            Target.is_absolute() ? Target : Current.parent_path() / Target;
      }
      Copy(Current, Out / Current.filename());
    }
    for (const auto &License : Options.LicenseFiles)
      Copy(License, Out / "licenses" / License.parent_path().filename() /
                        License.filename());
    take(writeContentPackage(Out / "content.tpkg", Options.Content));
    require(writeDescriptor(Project, Out, {}, true));
    return Error::success();
  });
}
} // namespace tengine::cli

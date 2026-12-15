#include "tengine/Assets/VFS/VirtualFileSystem.h"

#include "PackageFormat.h"

#include <algorithm>
#include <atomic>
#include <cstring>
#include <cwctype>
#include <fstream>
#include <limits>
#include <map>
#include <mutex>
#include <optional>
#include <set>
#include <utility>

namespace tengine::assets::vfs {

namespace {
namespace fs = std::filesystem;
} // namespace

static std::string utf8(const fs::path &Path) {
  const auto Text = Path.generic_u8string();
  return {reinterpret_cast<const char *>(Text.data()), Text.size()};
}

static fs::path nativePath(const std::string &Text) {
  return fs::path(std::u8string(reinterpret_cast<const char8_t *>(Text.data()),
                                Text.size()));
}

static bool below(std::string_view Name, std::string_view Prefix) {
  return Prefix.empty() || Name == Prefix ||
         (Name.size() > Prefix.size() && Name.starts_with(Prefix) &&
          Name[Prefix.size()] == '/');
}

static bool inside(const fs::path &Root, const fs::path &Target) {
  auto RootComponent = Root.begin();
  auto TargetComponent = Target.begin();
  for (; RootComponent != Root.end(); ++RootComponent, ++TargetComponent) {
    if (TargetComponent == Target.end())
      return false;
#ifdef _WIN32
    auto RootComponentName = RootComponent->native();
    auto TargetComponentName = TargetComponent->native();
    std::transform(RootComponentName.begin(), RootComponentName.end(),
                   RootComponentName.begin(),
                   [](wchar_t Character) { return std::towlower(Character); });
    std::transform(TargetComponentName.begin(), TargetComponentName.end(),
                   TargetComponentName.begin(),
                   [](wchar_t Character) { return std::towlower(Character); });
    if (RootComponentName != TargetComponentName)
      return false;
#else
    if (*RootComponent != *TargetComponent)
      return false;
#endif
  }
  return true;
}

static Error fileError(const std::string &Operation,
                       const std::error_code &Code) {
  return makeError("tengine: " + Operation + ": " + Code.message());
}

namespace {
struct Backing {
  std::ifstream Stream;
  uint64_t Size = 0;
  std::mutex Mutex;

  static Expected<std::shared_ptr<Backing>> open(const fs::path &Path) {
    std::error_code Code;
    const auto Size = fs::file_size(Path, Code);
    if (Code)
      return fileError("cannot determine content file size", Code);
    if (Size >
        static_cast<uint64_t>(std::numeric_limits<std::streamoff>::max()))
      return makeError("tengine: content file exceeds stream offset limits");
    auto Result = std::make_shared<Backing>();
    Result->Stream.open(Path, std::ios::binary);
    if (!Result->Stream)
      return makeError("tengine: cannot open content file: " + utf8(Path));
    Result->Size = Size;
    return Result;
  }

  Error read(uint64_t Offset, std::span<std::byte> Destination) {
    if (Offset > Size || Destination.size() > Size - Offset)
      return makeError("tengine: content read exceeds file bounds");
    if (Destination.empty())
      return Error::success();

    // Serialize seek and read because package entries share the backing stream.
    std::lock_guard Lock(Mutex);
    Stream.clear();
    Stream.seekg(static_cast<std::streamoff>(Offset));
    if (!Stream)
      return makeError("tengine: content seek failed");
    size_t Done = 0;
    while (Done < Destination.size()) {
      const auto Count = static_cast<std::streamsize>(std::min(
          Destination.size() - Done,
          static_cast<size_t>(std::numeric_limits<std::streamsize>::max())));
      Stream.read(reinterpret_cast<char *>(Destination.data() + Done), Count);
      if (Stream.gcount() != Count || !Stream)
        return makeError("tengine: incomplete content file read");
      Done += static_cast<size_t>(Count);
    }
    return Error::success();
  }
};

enum class NodeKind { Missing, Directory, File };

struct Node {
  NodeKind Kind = NodeKind::Missing;
  fs::path Physical;
  std::shared_ptr<Package> Archive;
  Path Relative;
};
} // namespace

static Expected<std::optional<fs::path>>
exactPath(const fs::path &Root, const std::string &Relative) {
  fs::path Current = Root;
  size_t Start = 0;
  while (Start < Relative.size()) {
    const auto End = Relative.find('/', Start);
    const auto Component = Relative.substr(Start, End - Start);
    std::error_code Code;
    if (!fs::is_directory(Current, Code)) {
      if (Code)
        return fileError("cannot inspect mounted directory", Code);
      return std::optional<fs::path>{};
    }

    // Match each path component exactly, even on case-insensitive filesystems.
    fs::directory_iterator Entries(Current, Code);
    if (Code)
      return fileError("cannot enumerate mounted directory", Code);
    std::optional<fs::path> Match;
    const fs::directory_iterator Last;
    for (; Entries != Last; Entries.increment(Code)) {
      if (Code)
        return fileError("cannot enumerate mounted directory", Code);
      if (utf8(Entries->path().filename()) == Component) {
        Match = Entries->path();
        break;
      }
    }
    if (Code)
      return fileError("cannot enumerate mounted directory", Code);
    if (!Match)
      return std::optional<fs::path>{};
    Current = fs::canonical(*Match, Code);
    if (Code)
      return fileError("cannot resolve mounted content", Code);
    if (!inside(Root, Current))
      return makeError(
          "tengine: content resolves outside its mounted directory");
    if (End == std::string::npos)
      break;
    Start = End + 1;
  }
  return std::optional<fs::path>(std::move(Current));
}

namespace {
struct Mounted {
  MountID ID;
  MountKind Kind;
  fs::path Source;
  Path Prefix;
  std::shared_ptr<Package> Archive;

  Expected<Node> node(const Path &Logical) const {
    const auto &Name = Logical.string();
    const auto &Root = Prefix.string();
    if (!Root.empty() && Name != Root && below(Root, Name)) {
      Node Result;
      Result.Kind = NodeKind::Directory;
      return Result;
    }
    if (!below(Name, Root))
      return Node{};
    const auto RelativeName = Root.empty()   ? Name
                              : Name == Root ? std::string{}
                                             : Name.substr(Root.size() + 1);
    auto Relative = Path::parse(RelativeName);
    if (!Relative)
      return Relative.takeError();
    if (Kind == MountKind::Package) {
      if (Relative->empty())
        return Node{NodeKind::Directory, {}, Archive, *Relative};
      for (const auto &Entry : Archive->index().Entries)
        if (Entry.LogicalPath == *Relative)
          return Node{NodeKind::File, {}, Archive, *Relative};
      for (const auto &Entry : Archive->index().Entries)
        if (below(Entry.LogicalPath.string(), RelativeName))
          return Node{NodeKind::Directory, {}, Archive, *Relative};
      return Node{};
    }
    auto Physical = exactPath(Source, RelativeName);
    if (!Physical)
      return Physical.takeError();
    if (!*Physical)
      return Node{};
    std::error_code Code;
    const auto Status = fs::status(**Physical, Code);
    if (Code)
      return fileError("cannot inspect mounted content", Code);
    if (fs::is_directory(Status))
      return Node{NodeKind::Directory, **Physical, {}, *Relative};
    if (fs::is_regular_file(Status))
      return Node{NodeKind::File, **Physical, {}, *Relative};
    return Node{};
  }

  Error children(const Path &Directory, std::set<std::string> &Names) const {
    const auto &Name = Directory.string();
    if (!Prefix.empty() && Name != Prefix.string() &&
        below(Prefix.string(), Name)) {
      const auto Start = Name.empty() ? 0 : Name.size() + 1;
      const auto End = Prefix.string().find('/', Start);
      Names.insert(Prefix.string().substr(Start, End - Start));
      return Error::success();
    }
    auto Here = node(Directory);
    if (!Here)
      return Here.takeError();
    if (Here->Kind != NodeKind::Directory)
      return Error::success();
    if (Kind == MountKind::Package) {
      const auto &Relative = Here->Relative.string();
      for (const auto &Entry : Archive->index().Entries) {
        const auto &Path = Entry.LogicalPath.string();
        if (!below(Path, Relative) || Path == Relative)
          continue;
        const auto Start = Relative.empty() ? 0 : Relative.size() + 1;
        Names.insert(Path.substr(Start, Path.find('/', Start) - Start));
      }
    } else {
      std::error_code Code;
      fs::directory_iterator Entries(Here->Physical, Code);
      if (Code)
        return fileError("cannot list mounted directory", Code);
      const fs::directory_iterator End;
      for (; Entries != End; Entries.increment(Code)) {
        if (Code)
          return fileError("cannot list mounted directory", Code);
        Names.insert(utf8(Entries->path().filename()));
      }
      if (Code)
        return fileError("cannot list mounted directory", Code);
    }
    return Error::success();
  }
};
} // namespace

Path::Path() = default;

Path::Path(std::string Normalized) : Value(std::move(Normalized)) {}

Expected<Path> Path::parse(std::string_view Text) {
  if (!detail::validUTF8(Text) || Text.find('\0') != std::string_view::npos ||
      Text.find(':') != std::string_view::npos ||
      (!Text.empty() && (Text.front() == '/' || Text.front() == '\\')))
    return makeError("tengine: invalid logical content path");
  std::string Normalized(Text);
  std::replace(Normalized.begin(), Normalized.end(), '\\', '/');
  std::vector<std::string> Components;
  size_t Start = 0;
  while (Start < Normalized.size()) {
    const auto End = Normalized.find('/', Start);
    auto Component = Normalized.substr(Start, End - Start);
    if (Component == "..") {
      if (Components.empty())
        return makeError("tengine: logical path escapes the content root");
      Components.pop_back();
    } else if (!Component.empty() && Component != ".") {
      Components.push_back(std::move(Component));
    }
    if (End == std::string::npos)
      break;
    Start = End + 1;
  }
  std::string Result;
  for (const auto &Component : Components) {
    if (!Result.empty())
      Result += '/';
    Result += Component;
  }
  return Path(std::move(Result));
}

const std::string &Path::string() const { return Value; }

bool Path::empty() const { return Value.empty(); }

Expected<Path> Path::resolve(std::string_view RelativePath) const {
  if ((!RelativePath.empty() &&
       (RelativePath.front() == '/' || RelativePath.front() == '\\')) ||
      RelativePath.find(':') != std::string_view::npos)
    return makeError("tengine: expected a relative content reference");
  return parse(Value.empty() ? std::string(RelativePath)
                             : Value + "/" + std::string(RelativePath));
}

Path Path::parent() const {
  const auto Position = Value.find_last_of('/');
  return Position == std::string::npos ? Path{}
                                       : Path(Value.substr(0, Position));
}

struct File::Impl {
  std::shared_ptr<Backing> Storage;
  uint64_t Begin = 0;
  uint64_t Length = 0;
  uint64_t Cursor = 0;
};

File::File(std::unique_ptr<Impl> State) : State(std::move(State)) {}

File::~File() = default;
File::File(File &&) noexcept = default;
File &File::operator=(File &&) noexcept = default;

uint64_t File::size() const { return State ? State->Length : 0; }

uint64_t File::position() const { return State ? State->Cursor : 0; }

Error File::seek(uint64_t Offset) {
  if (!State || Offset > State->Length)
    return makeError("tengine: invalid content file seek");
  State->Cursor = Offset;
  return Error::success();
}

Expected<size_t> File::read(std::span<std::byte> Destination) {
  if (!State)
    return makeError("tengine: content file has been moved from");
  const auto Count = static_cast<size_t>(
      std::min<uint64_t>(Destination.size(), State->Length - State->Cursor));
  if (auto Failure = State->Storage->read(State->Begin + State->Cursor,
                                          Destination.first(Count)))
    return Failure;
  State->Cursor += Count;
  return Count;
}

Expected<std::vector<std::byte>> File::readRange(uint64_t Offset,
                                                 uint64_t Size) {
  if (!State || Offset > State->Length || Size > State->Length - Offset ||
      Size > std::numeric_limits<size_t>::max())
    return makeError("tengine: invalid content file range");
  std::vector<std::byte> Result(static_cast<size_t>(Size));
  if (auto Failure = State->Storage->read(State->Begin + Offset, Result))
    return Failure;
  return Result;
}

struct Package::Impl {
  std::shared_ptr<Backing> Storage;
  PackageIndex Index;
  std::map<std::string, size_t> Entries;
};

Expected<std::unique_ptr<Package>>
Package::open(const std::filesystem::path &Path) {
  auto Storage = Backing::open(Path);
  if (!Storage)
    return Storage.takeError();
  std::vector<std::byte> HeaderBytes(detail::PackageHeaderSize);
  if (auto Failure = (*Storage)->read(0, HeaderBytes))
    return Failure;
  auto Header = detail::decodePackageHeader(HeaderBytes, (*Storage)->Size);
  if (!Header)
    return Header.takeError();
  std::vector<std::byte> Bytes(
      static_cast<size_t>(detail::PackageHeaderSize + Header->IndexSize));
  if (auto Failure = (*Storage)->read(0, Bytes))
    return Failure;
  auto Index = detail::decodePackageIndex(Bytes, (*Storage)->Size);
  if (!Index)
    return Index.takeError();
  auto State = std::make_unique<Impl>();
  State->Storage = std::move(*Storage);
  State->Index = std::move(*Index);
  for (size_t I = 0; I < State->Index.Entries.size(); ++I)
    State->Entries.emplace(State->Index.Entries[I].LogicalPath.string(), I);
  return std::unique_ptr<Package>(new Package(std::move(State)));
}

Package::Package(std::unique_ptr<Impl> State) : State(std::move(State)) {}

Package::~Package() = default;

const PackageIndex &Package::index() const { return State->Index; }

Expected<File> Package::open(const vfs::Path &Path) const {
  auto Entry = State->Entries.find(Path.string());
  if (Path.empty() || Entry == State->Entries.end())
    return makeError("tengine: package resource not found: " + Path.string());
  const auto &Range = State->Index.Entries[Entry->second];
  auto FileState = std::make_unique<File::Impl>();
  FileState->Storage = State->Storage;
  FileState->Begin = Range.Offset;
  FileState->Length = Range.Size;
  return File(std::move(FileState));
}

struct FileSystem::Impl {
  std::vector<Mounted> Mounts;

  Expected<Node> resolve(const Path &Logical) const {
    Node Result;
    Result.Kind = NodeKind::Directory;
    if (Logical.empty())
      return Result;
    const auto &Name = Logical.string();
    size_t End = 0;
    while (End < Name.size()) {
      if (Result.Kind != NodeKind::Directory)
        return Node{};
      const auto Slash = Name.find('/', End);
      const auto Prefix = Name.substr(0, Slash);
      auto Path = vfs::Path::parse(Prefix);
      if (!Path)
        return Path.takeError();
      Result = {};

      // Resolve later mounts first; the first visible entry wins.
      for (auto MountEntry = Mounts.rbegin(); MountEntry != Mounts.rend();
           ++MountEntry) {
        auto Candidate = MountEntry->node(*Path);
        if (!Candidate)
          return Candidate.takeError();
        if (Candidate->Kind != NodeKind::Missing) {
          Result = std::move(*Candidate);
          break;
        }
      }
      if (Slash == std::string::npos)
        break;
      End = Slash + 1;
    }
    return Result;
  }
};

Expected<std::unique_ptr<FileSystem>>
FileSystem::create(const Options &Options) {
  if (Options.Precedence != MountPrecedence::LaterMountWins)
    return makeError("tengine: unsupported content mount precedence");
  auto Result =
      std::unique_ptr<FileSystem>(new FileSystem(std::make_unique<Impl>()));
  for (const auto &Mount : Options.Mounts)
    if (auto Added = Result->mount(Mount); !Added)
      return Added.takeError();
  return Result;
}

FileSystem::FileSystem(std::unique_ptr<Impl> State) : State(std::move(State)) {}

FileSystem::~FileSystem() = default;

Expected<MountID> FileSystem::mount(const Mount &Mount) {
  static std::atomic<uint64_t> NextMount{0};
  if (Mount.Kind != MountKind::Directory && Mount.Kind != MountKind::Package)
    return makeError("tengine: unsupported content mount kind");
  std::error_code Code;
  auto Source = fs::canonical(Mount.Source, Code);
  if (Code)
    return fileError("cannot resolve content mount source", Code);
  Mounted Added{{++NextMount}, Mount.Kind, Source, Mount.Prefix, {}};
  if (Mount.Kind == MountKind::Directory) {
    if (!fs::is_directory(Source, Code)) {
      if (Code)
        return fileError("cannot inspect mount source", Code);
      return makeError("tengine: directory mount source is not a directory");
    }
  } else {
    auto Archive = Package::open(Source);
    if (!Archive)
      return Archive.takeError();
    Added.Archive = std::shared_ptr<Package>(std::move(*Archive));
  }
  const auto ID = Added.ID;
  State->Mounts.push_back(std::move(Added));
  return ID;
}

Error FileSystem::unmount(MountID Mount) {
  auto MountEntry =
      std::find_if(State->Mounts.begin(), State->Mounts.end(),
                   [&](const Mounted &Value) { return Value.ID == Mount; });
  if (MountEntry == State->Mounts.end())
    return makeError("tengine: unknown content mount");
  State->Mounts.erase(MountEntry);
  return Error::success();
}

Expected<bool> FileSystem::exists(const Path &Path) const {
  auto Node = State->resolve(Path);
  if (!Node)
    return Node.takeError();
  return Node->Kind != NodeKind::Missing;
}

Expected<File> FileSystem::open(const Path &Path) const {
  auto Node = State->resolve(Path);
  if (!Node)
    return Node.takeError();
  if (Path.empty() || Node->Kind != NodeKind::File)
    return makeError("tengine: content file not found: " + Path.string());
  if (Node->Archive)
    return Node->Archive->open(Node->Relative);
  auto Storage = Backing::open(Node->Physical);
  if (!Storage)
    return Storage.takeError();
  auto FileState = std::make_unique<File::Impl>();
  FileState->Storage = std::move(*Storage);
  FileState->Length = FileState->Storage->Size;
  return File(std::move(FileState));
}

Expected<std::vector<std::byte>> FileSystem::read(const Path &Path) const {
  auto Opened = open(Path);
  if (!Opened)
    return Opened.takeError();
  return Opened->readRange(0, Opened->size());
}

Expected<std::string> FileSystem::readText(const Path &Path) const {
  auto Bytes = read(Path);
  if (!Bytes)
    return Bytes.takeError();
  std::string Result(Bytes->size(), '\0');
  if (!Bytes->empty())
    std::memcpy(Result.data(), Bytes->data(), Bytes->size());
  return Result;
}

Expected<std::vector<DirectoryEntry>>
FileSystem::list(const Path &Directory) const {
  auto Here = State->resolve(Directory);
  if (!Here)
    return Here.takeError();
  if (Here->Kind != NodeKind::Directory)
    return makeError("tengine: content directory not found: " +
                     Directory.string());
  std::set<std::string> Names;
  for (const auto &Mount : State->Mounts)
    if (auto Failure = Mount.children(Directory, Names))
      return Failure;
  std::vector<DirectoryEntry> Result;
  for (const auto &Name : Names) {
    auto Child = Directory.resolve(Name);
    if (!Child)
      return Child.takeError();
    if (Child->parent() != Directory)
      return makeError(
          "tengine: directory contains an unsupported logical filename");
    auto Visible = State->resolve(*Child);
    if (!Visible)
      return Visible.takeError();
    if (Visible->Kind != NodeKind::Missing)
      Result.push_back({*Child, Visible->Kind == NodeKind::Directory});
  }
  return Result;
}
} // namespace tengine::assets::vfs

//==-------------- VirtualFileSystem.h - Virtual file system ---------------==//
//
// Access logical paths through mounted directories or packages.
//
//==------------------------------------------------------------------------==//

#ifndef TENGINE_ASSETS_VFS_VIRTUALFILESYSTEM_H
#define TENGINE_ASSETS_VFS_VIRTUALFILESYSTEM_H

#include "tengine/Support/Error.h"

#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <memory>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace tengine::assets::vfs {

// Logical Path within the VFS
class Path {
public:
  Path();
  static Expected<Path> parse(std::string_view Text);
  const std::string &string() const;
  bool empty() const;
  bool operator==(const Path &) const = default;
  Expected<Path> resolve(std::string_view RelativePath) const;
  Path parent() const;

private:
  explicit Path(std::string Normalized);
  std::string Value;
};

class FileSystem;
class Package;

// Opened byte stream construct
class File {
public:
  ~File();
  File(File &&) noexcept;
  File &operator=(File &&) noexcept;
  File(const File &) = delete;
  File &operator=(const File &) = delete;
  uint64_t size() const;
  uint64_t position() const;
  Error seek(uint64_t Offset);
  Expected<size_t> read(std::span<std::byte> Destination);
  Expected<std::vector<std::byte>> readRange(uint64_t Offset, uint64_t Size);

private:
  friend class FileSystem;
  friend class Package;
  struct Impl;
  explicit File(std::unique_ptr<Impl> State);
  std::unique_ptr<Impl> State;
};

// Selects a directory or package source
enum class MountKind { Directory, Package };

// Defines conflict handling.
enum class MountPrecedence { LaterMountWins };

struct Mount {
  MountKind Kind = MountKind::Directory;
  std::filesystem::path Source = "assets";
  Path Prefix;
};

struct Options {
  std::vector<Mount> Mounts{Mount{}};
  MountPrecedence Precedence = MountPrecedence::LaterMountWins;
};

inline constexpr uint32_t PackageFormatVersion = 1;
enum class ResourceType {
  Binary,
  Text,
  Image,
  Model,
  Font,
  Audio,
  Shader,
  Story,
  Scene
};

struct PackageEntry {
  Path LogicalPath;
  ResourceType Type = ResourceType::Binary;
  uint64_t Offset = 0;
  uint64_t Size = 0;
};

struct PackageIndex {
  uint32_t FormatVersion = PackageFormatVersion;
  std::vector<PackageEntry> Entries;
};

Error validate(const PackageIndex &Index, uint64_t PackageSize);

class Package {
public:
  static Expected<std::unique_ptr<Package>>
  open(const std::filesystem::path &Path);
  ~Package();
  Package(const Package &) = delete;
  Package &operator=(const Package &) = delete;
  const PackageIndex &index() const;
  Expected<File> open(const vfs::Path &Path) const;

private:
  struct Impl;
  explicit Package(std::unique_ptr<Impl> State);
  std::unique_ptr<Impl> State;
};

struct MountID {
  uint64_t Value = 0;
  bool operator==(const MountID &) const = default;
};

struct DirectoryEntry {
  Path LogicalPath;
  bool Directory = false;
};

class FileSystem {
public:
  static Expected<std::unique_ptr<FileSystem>>
  create(const Options &Options = {});
  ~FileSystem();
  FileSystem(const FileSystem &) = delete;
  FileSystem &operator=(const FileSystem &) = delete;
  Expected<MountID> mount(const Mount &Mount);
  Error unmount(MountID Mount);
  Expected<bool> exists(const Path &Path) const;
  Expected<File> open(const Path &Path) const;
  Expected<std::vector<std::byte>> read(const Path &Path) const;
  Expected<std::string> readText(const Path &Path) const;
  Expected<std::vector<DirectoryEntry>> list(const Path &Directory = {}) const;

private:
  struct Impl;
  explicit FileSystem(std::unique_ptr<Impl> State);
  std::unique_ptr<Impl> State;
};
} // namespace tengine::assets::vfs

#endif // TENGINE_ASSETS_VFS_VIRTUALFILESYSTEM_H

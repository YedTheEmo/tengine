//==-------------------- Package.h - Release packaging ---------------------==//
//
// Build content packages and assemble the release directory.
//
//==------------------------------------------------------------------------==//

#ifndef TENGINE_CLI_PACKAGE_PACKAGE_H
#define TENGINE_CLI_PACKAGE_PACKAGE_H

#include "tengine/Assets/VFS/VirtualFileSystem.h"
#include "tengine/CLI/Project/Project.h"

#include <cstddef>
#include <filesystem>
#include <span>
#include <vector>

namespace tengine::cli {
struct ContentEntry {
  assets::vfs::Path LogicalPath;
  assets::vfs::ResourceType Type = assets::vfs::ResourceType::Binary;
  std::filesystem::path Source;
};

Expected<assets::vfs::PackageIndex>
buildPackageIndex(std::span<const ContentEntry> Entries);
Expected<assets::vfs::PackageIndex>
writeContentPackage(const std::filesystem::path &Output,
                    std::span<const ContentEntry> Entries);

struct PackageOptions {
  std::filesystem::path OutputDirectory;
  std::filesystem::path Executable;
  std::vector<std::filesystem::path> RuntimeLibraries;
  std::vector<std::filesystem::path> LicenseFiles;
  std::vector<ContentEntry> Content;
};

Error package(const Project &Project, const PackageOptions &Options);
} // namespace tengine::cli

#endif // TENGINE_CLI_PACKAGE_PACKAGE_H

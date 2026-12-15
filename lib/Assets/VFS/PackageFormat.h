#ifndef TENGINE_LIB_ASSETS_VFS_PACKAGEFORMAT_H
#define TENGINE_LIB_ASSETS_VFS_PACKAGEFORMAT_H

#include "tengine/Assets/VFS/VirtualFileSystem.h"

#include <span>
#include <string_view>

namespace tengine::assets::vfs::detail {
inline constexpr std::string_view PackageMagic{"TENGPKG\0", 8};
inline constexpr uint64_t PackageHeaderSize = 24;
inline constexpr uint64_t PackageEntrySize = 24;

struct PackageHeader {
  uint32_t EntryCount = 0;
  uint64_t IndexSize = 0;
};

bool validUTF8(std::string_view Text);
Expected<PackageHeader> decodePackageHeader(std::span<const std::byte> Bytes,
                                            uint64_t PackageSize);
Expected<PackageIndex> decodePackageIndex(std::span<const std::byte> Bytes,
                                          uint64_t PackageSize);
Expected<std::vector<std::byte>> encodePackageIndex(const PackageIndex &Index);
} // namespace tengine::assets::vfs::detail

#endif // TENGINE_LIB_ASSETS_VFS_PACKAGEFORMAT_H

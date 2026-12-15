//==----------------------- Watch.h - File watching ------------------------==//
//
// Snapshot watched files and detect changes.
//
//==------------------------------------------------------------------------==//

#ifndef TENGINE_CLI_WATCH_WATCH_H
#define TENGINE_CLI_WATCH_WATCH_H

#include <cstdint>
#include <filesystem>
#include <span>
#include <vector>

namespace tengine::cli {
struct FileStamp {
  std::filesystem::path Path;
  uintmax_t Size = 0;
  std::filesystem::file_time_type Modified;
};

std::vector<FileStamp> snapshot(std::span<const std::filesystem::path> Paths);
bool changed(std::span<const FileStamp> Before,
             std::span<const FileStamp> After);
} // namespace tengine::cli

#endif // TENGINE_CLI_WATCH_WATCH_H

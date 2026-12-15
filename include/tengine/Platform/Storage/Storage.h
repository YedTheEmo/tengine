//==------------------- Storage.h - Application storage --------------------==//
//
// Locate application storage and replace files atomically.
//
//==------------------------------------------------------------------------==//

#ifndef TENGINE_PLATFORM_STORAGE_STORAGE_H
#define TENGINE_PLATFORM_STORAGE_STORAGE_H

#include "tengine/Support/Error.h"

#include <cstddef>
#include <filesystem>
#include <span>
#include <string>
#include <string_view>

namespace tengine::platform::storage {
struct Identity {
  std::string Organization;
  std::string Application;
};

Expected<std::filesystem::path> executableDirectory();
Expected<std::filesystem::path> preferencesDirectory(const Identity &Identity);
Expected<std::filesystem::path> savesDirectory(const Identity &Identity);
Error replaceFileAtomically(const std::filesystem::path &Path,
                            std::string_view Contents);
Error replaceFileAtomically(const std::filesystem::path &Path,
                            std::span<const std::byte> Contents);
} // namespace tengine::platform::storage

#endif // TENGINE_PLATFORM_STORAGE_STORAGE_H

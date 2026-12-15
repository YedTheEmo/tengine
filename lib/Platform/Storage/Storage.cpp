#include "tengine/Platform/Storage/Storage.h"

#include "SDLSession.h"

#include <algorithm>
#include <atomic>
#include <cerrno>
#include <chrono>
#include <limits>
#include <system_error>

#ifdef _WIN32
#define NOMINMAX
#include <windows.h>
#else
#include <fcntl.h>
#include <unistd.h>
#endif

namespace tengine::platform::storage {

static bool validIdentity(const std::string &Value) {
  return !Value.empty() && Value != "." && Value != ".." &&
         Value.find_first_of("/\\:") == std::string::npos &&
         std::none_of(Value.begin(), Value.end(), [](unsigned char Character) {
           return Character < 32 || Character == 127;
         });
}

static std::filesystem::path temporaryPath(const std::filesystem::path &Path) {
  static std::atomic<uint64_t> Serial{0};
#ifdef _WIN32
  const auto Process = GetCurrentProcessId();
#else
  const auto Process = getpid();
#endif
  const auto Stamp =
      std::chrono::steady_clock::now().time_since_epoch().count();
  auto Result = Path;
  Result += ".tmp-" + std::to_string(Process) + "-" + std::to_string(Stamp) +
            "-" + std::to_string(++Serial);
  return Result;
}

static Error fileError(const std::string &Operation,
                       const std::error_code &Code) {
  return makeError("tengine: " + Operation + ": " + Code.message());
}

static void removeTemporary(const std::filesystem::path &Path) {
  std::error_code Ignored;
  std::filesystem::remove(Path, Ignored);
}

Expected<std::filesystem::path> preferencesDirectory(const Identity &Identity) {
  if (!validIdentity(Identity.Organization) ||
      !validIdentity(Identity.Application))
    return makeError(
        "tengine: storage needs valid organization/application names");
  char *Directory = SDL_GetPrefPath(Identity.Organization.c_str(),
                                    Identity.Application.c_str());
  if (!Directory)
    return detail::sdlError("cannot locate preferences directory");
  const std::unique_ptr<char, decltype(&SDL_free)> Owner(Directory, SDL_free);
  return std::filesystem::path(reinterpret_cast<const char8_t *>(Directory));
}

Expected<std::filesystem::path> executableDirectory() {
  const char *Directory = SDL_GetBasePath();
  if (!Directory)
    return detail::sdlError("cannot locate executable directory");
  return std::filesystem::path(reinterpret_cast<const char8_t *>(Directory));
}

Expected<std::filesystem::path> savesDirectory(const Identity &Identity) {
  auto Base = preferencesDirectory(Identity);
  if (!Base)
    return Base.takeError();
  auto Directory = *Base / "saves";
  std::error_code Code;
  std::filesystem::create_directories(Directory, Code);
  if (Code)
    return fileError("cannot create saves directory", Code);
  return Directory;
}

Error replaceFileAtomically(const std::filesystem::path &Path,
                            std::string_view Contents) {
  return replaceFileAtomically(
      Path, std::as_bytes(std::span(Contents.data(), Contents.size())));
}

Error replaceFileAtomically(const std::filesystem::path &Path,
                            std::span<const std::byte> Contents) {
  if (Path.empty() || Path.filename().empty())
    return makeError("tengine: atomic replacement needs a destination file");
  std::error_code Code;
  const auto Parent = Path.parent_path();
  if (!Parent.empty()) {
    std::filesystem::create_directories(Parent, Code);
    if (Code)
      return fileError("cannot create destination directory", Code);
  }

  // Write to a temporary file beside the destination.
  std::filesystem::path Temporary;
#ifdef _WIN32

  // Create a new file without overwriting an existing one.
  HANDLE File = INVALID_HANDLE_VALUE;
  for (unsigned Attempt = 0; Attempt < 128; ++Attempt) {
    Temporary = temporaryPath(Path);
    File = CreateFileW(Temporary.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_NEW,
                       FILE_ATTRIBUTE_NORMAL, nullptr);
    if (File != INVALID_HANDLE_VALUE)
      break;
    const auto Failure = GetLastError();
    if (Failure != ERROR_FILE_EXISTS && Failure != ERROR_ALREADY_EXISTS)
      return fileError("cannot create temporary file",
                       {static_cast<int>(Failure), std::system_category()});
  }
  if (File == INVALID_HANDLE_VALUE)
    return makeError("tengine: cannot allocate a unique temporary file");

  // Continue until all bytes are written; a write can be partial.
  size_t Written = 0;
  while (Written < Contents.size()) {
    const auto Count = static_cast<DWORD>(
        std::min(Contents.size() - Written,
                 static_cast<size_t>(std::numeric_limits<DWORD>::max())));
    DWORD Actual = 0;
    const bool Success = WriteFile(File, Contents.data() + Written, Count,
                                   &Actual, nullptr) != 0;
    if (!Success || Actual == 0) {
      const auto Failure = Success ? ERROR_WRITE_FAULT : GetLastError();
      CloseHandle(File);
      removeTemporary(Temporary);
      return fileError("cannot write temporary file",
                       {static_cast<int>(Failure), std::system_category()});
    }
    Written += Actual;
  }

  if (!CloseHandle(File)) {
    const auto Failure = GetLastError();
    removeTemporary(Temporary);
    return fileError("cannot close temporary file",
                     {static_cast<int>(Failure), std::system_category()});
  }

  // Replace the destination after writing and closing the temporary file.
  if (!MoveFileExW(Temporary.c_str(), Path.c_str(),
                   MOVEFILE_REPLACE_EXISTING)) {
    const auto Failure = GetLastError();
    removeTemporary(Temporary);
    return fileError("cannot replace destination file",
                     {static_cast<int>(Failure), std::system_category()});
  }
#else

  // Create a new file without overwriting an existing one.
  int File = -1;
  for (unsigned Attempt = 0; Attempt < 128; ++Attempt) {
    Temporary = temporaryPath(Path);
    File = ::open(Temporary.c_str(), O_WRONLY | O_CREAT | O_EXCL, 0600);
    if (File >= 0)
      break;
    if (errno != EEXIST)
      return fileError("cannot create temporary file",
                       {errno, std::generic_category()});
  }
  if (File < 0)
    return makeError("tengine: cannot allocate a unique temporary file");

  // Continue until all bytes are written; a write can be partial.
  size_t Written = 0;
  while (Written < Contents.size()) {
    const auto Count =
        std::min(Contents.size() - Written,
                 static_cast<size_t>(std::numeric_limits<ssize_t>::max()));
    const auto Actual = ::write(File, Contents.data() + Written, Count);

    // Retry the write if interrupted.
    if (Actual < 0 && errno == EINTR)
      continue;
    if (Actual <= 0) {
      const auto Failure = Actual == 0 ? EIO : errno;
      ::close(File);
      removeTemporary(Temporary);
      return fileError("cannot write temporary file",
                       {Failure, std::generic_category()});
    }
    Written += static_cast<size_t>(Actual);
  }

  if (::close(File) != 0) {
    const auto Failure = errno;
    removeTemporary(Temporary);
    return fileError("cannot close temporary file",
                     {Failure, std::generic_category()});
  }

  // Replace the destination after writing and closing the temporary file.
  std::filesystem::rename(Temporary, Path, Code);
  if (Code) {
    removeTemporary(Temporary);
    return fileError("cannot replace destination file", Code);
  }
#endif
  return Error::success();
}
} // namespace tengine::platform::storage

#include "PersistenceInternal.h"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <fstream>
#include <iomanip>
#include <locale>
#include <random>
#include <sstream>
#include <system_error>

namespace tengine::persistence {
namespace io = tengine::detail::binary;

static void fileError(const std::string &Operation,
                      const std::error_code &Code) {
  if (Code)
    io::fail(Operation + ": " + Code.message());
}

static void slotID(const std::string &ID) {
  if (ID.empty() || ID.size() > 96)
    io::fail("save slot ID must contain 1 to 96 safe filename characters");
  std::string Upper;
  for (const unsigned char C : ID) {
    if (!((C >= 'a' && C <= 'z') || (C >= 'A' && C <= 'Z') ||
          (C >= '0' && C <= '9') || C == '_' || C == '-'))
      io::fail(
          "save slot ID cannot contain paths or unsafe filename characters");
    Upper.push_back(C >= 'a' && C <= 'z' ? char(C - 'a' + 'A') : char(C));
  }
  if (Upper == "CON" || Upper == "PRN" || Upper == "AUX" || Upper == "NUL" ||
      (Upper.size() == 4 &&
       (Upper.starts_with("COM") || Upper.starts_with("LPT")) &&
       Upper[3] >= '1' && Upper[3] <= '9'))
    io::fail("save slot ID is a reserved filename");
}

static bool regular(const std::filesystem::path &Path) {
  std::error_code Code;
  const auto Status = std::filesystem::symlink_status(Path, Code);
  if (Status.type() == std::filesystem::file_type::not_found)
    return false;
  fileError("cannot inspect save slot", Code);
  if (!std::filesystem::is_regular_file(Status) ||
      std::filesystem::is_symlink(Status))
    io::fail("save slot must be a regular file");
  return true;
}

static std::vector<std::byte> readFile(const std::filesystem::path &Path) {
  if (!regular(Path))
    io::fail("save slot does not exist");
  std::ifstream File(Path, std::ios::binary | std::ios::ate);
  if (!File)
    io::fail("cannot open save slot");
  const auto Size = File.tellg();
  if (Size < 0 || static_cast<uint64_t>(Size) > detail::SaveLimit)
    io::fail("save slot exceeds the 64 MiB size limit");
  std::vector<std::byte> Bytes(static_cast<size_t>(Size));
  File.seekg(0);
  if (!File.read(reinterpret_cast<char *>(Bytes.data()),
                 static_cast<std::streamsize>(Bytes.size())))
    io::fail("cannot read complete save slot");
  if (File.peek() != std::char_traits<char>::eof() || File.bad())
    io::fail("save slot changed while being read");
  return Bytes;
}

static Checkpoint stamped(const Checkpoint &Checkpoint, const std::string &Name,
                          const ContentIdentity &Content) {
  io::require(validateCompatibility(Checkpoint.metadata(), Content));
  auto Metadata = Checkpoint.metadata();
  if (!Name.empty())
    Metadata.Name = Name;
  Metadata.SavedAtUnixSeconds =
      std::chrono::duration_cast<std::chrono::seconds>(
          std::chrono::system_clock::now().time_since_epoch())
          .count();
  return io::take(
      Checkpoint::capture(std::move(Metadata), Checkpoint.entryBank()));
}

static bool newer(const SaveInfo &A, const SaveInfo &B) {
  if (A.Metadata.has_value() != B.Metadata.has_value())
    return A.Metadata.has_value();
  const auto TimeA = A.Metadata ? A.Metadata->SavedAtUnixSeconds : 0;
  const auto TimeB = B.Metadata ? B.Metadata->SavedAtUnixSeconds : 0;
  return TimeA != TimeB ? TimeA > TimeB : A.Slot.ID < B.Slot.ID;
}

static std::string newID() {
  static std::atomic<uint64_t> Serial{0};
  std::random_device Random;
  std::uniform_int_distribution<uint64_t> Bits;
  std::ostringstream Text;
  Text.imbue(std::locale::classic());
  Text << "save-" << std::hex << std::setfill('0') << std::setw(16)
       << Bits(Random) << std::setw(16) << Bits(Random) << '-' << ++Serial;
  return Text.str();
}

struct SaveStore::Impl {
  std::filesystem::path Directory;
  ContentIdentity Content;

  std::filesystem::path path(const SaveSlot &Slot) const {
    slotID(Slot.ID);
    return Directory / (Slot.ID + ".sav");
  }
};

SaveStore::SaveStore(std::unique_ptr<Impl> State) : State(std::move(State)) {}

SaveStore::~SaveStore() = default;

Expected<std::unique_ptr<SaveStore>> SaveStore::open(const Options &Options) {
  return io::guard([&]() -> Expected<std::unique_ptr<SaveStore>> {
    io::identifier(Options.Content.GameID);
    io::identifier(Options.Content.ContentVersion);
    auto State = std::make_unique<Impl>();
    State->Content = Options.Content;
    State->Directory =
        Options.OverrideDirectory.empty()
            ? io::take(platform::storage::savesDirectory(Options.Identity))
            : Options.OverrideDirectory;
    std::error_code Code;
    std::filesystem::create_directories(State->Directory, Code);
    fileError("cannot create save directory", Code);
    State->Directory = std::filesystem::canonical(State->Directory, Code);
    fileError("cannot resolve save directory", Code);
    return std::unique_ptr<SaveStore>(new SaveStore(std::move(State)));
  });
}

const std::filesystem::path &SaveStore::directory() const {
  return State->Directory;
}

Expected<std::vector<SaveInfo>> SaveStore::list() const {
  return io::guard([&]() -> Expected<std::vector<SaveInfo>> {
    std::vector<SaveInfo> Saves;
    std::error_code Code;
    std::filesystem::directory_iterator I(State->Directory, Code);
    std::filesystem::directory_iterator End;
    fileError("cannot enumerate saves", Code);
    for (; I != End; I.increment(Code)) {
      fileError("cannot enumerate saves", Code);
      const auto Path = I->path();
      if (Path.extension() != ".sav")
        continue;
      SaveSlot Slot;
      try {
        Slot.ID = Path.stem().string();
        slotID(Slot.ID);
      } catch (const io::Failure &) {
        continue;
      } catch (const std::filesystem::filesystem_error &) {
        continue;
      }

      // Keep unusable saves in the list so the menu can show their status.
      SaveInfo Info;
      Info.Slot = Slot;
      try {
        const auto Bytes = readFile(Path);
        Info.Metadata = io::take(readSaveMetadata(Bytes));
        if (Info.Metadata->FormatVersion == SaveFormatVersion) {
          auto Checkpoint = decodeCheckpoint(Bytes, Info.Metadata->Content);
          if (!Checkpoint) {
            Info.Availability = SaveAvailability::Unreadable;
            Info.Failure = Checkpoint.takeError();
          }
        }
        if (Info.Availability != SaveAvailability::Unreadable) {
          Info.Failure = validateCompatibility(*Info.Metadata, State->Content);
          if (Info.Failure)
            Info.Availability = SaveAvailability::Incompatible;
        }
      } catch (const io::Failure &Failure) {
        Info.Availability = SaveAvailability::Unreadable;
        Info.Failure = Failure.Value;
      }
      Saves.push_back(std::move(Info));
    }
    fileError("cannot finish enumerating saves", Code);

    // List the newest saves first; Continue uses the first compatible entry.
    std::sort(Saves.begin(), Saves.end(), newer);
    return Saves;
  });
}

Expected<std::optional<SaveInfo>> SaveStore::latestCompatible() const {
  return io::guard([&]() -> Expected<std::optional<SaveInfo>> {
    auto Saves = io::take(list());
    for (auto &Save : Saves)
      if (Save.Availability == SaveAvailability::Compatible)
        return std::optional<SaveInfo>{std::move(Save)};
    return std::optional<SaveInfo>{};
  });
}

Expected<SaveMetadata> SaveStore::metadata(const SaveSlot &Slot) const {
  return io::guard([&]() -> Expected<SaveMetadata> {
    return readSaveMetadata(readFile(State->path(Slot)));
  });
}

Expected<Checkpoint> SaveStore::read(const SaveSlot &Slot) const {
  return io::guard([&]() -> Expected<Checkpoint> {
    return decodeCheckpoint(readFile(State->path(Slot)), State->Content);
  });
}

Expected<SaveSlot> SaveStore::create(const Checkpoint &Checkpoint,
                                     const std::string &DisplayName) {
  return io::guard([&]() -> Expected<SaveSlot> {
    const auto Bytes = io::take(
        encodeCheckpoint(stamped(Checkpoint, DisplayName, State->Content)));
    for (unsigned Attempt = 0; Attempt < 128; ++Attempt) {
      SaveSlot Slot{newID()};
      const auto Path = State->path(Slot);
      if (regular(Path))
        continue;
      io::require(platform::storage::replaceFileAtomically(Path, Bytes));
      return Slot;
    }
    return makeError("tengine: cannot allocate a new save slot");
  });
}

Error SaveStore::write(const SaveSlot &Slot, const Checkpoint &Checkpoint,
                       const std::string &DisplayName) {
  return io::guard([&]() -> Error {
    const auto Path = State->path(Slot);
    if (!regular(Path))
      return makeError("tengine: replacing a save requires an existing slot");
    const auto Bytes = io::take(
        encodeCheckpoint(stamped(Checkpoint, DisplayName, State->Content)));
    return platform::storage::replaceFileAtomically(Path, Bytes);
  });
}

Error SaveStore::erase(const SaveSlot &Slot) {
  return io::guard([&]() -> Error {
    const auto Path = State->path(Slot);
    if (!regular(Path))
      return Error::success();
    std::error_code Code;
    std::filesystem::remove(Path, Code);
    fileError("cannot erase save slot", Code);
    return Error::success();
  });
}
} // namespace tengine::persistence

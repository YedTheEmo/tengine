//==------------------- Persistence.h - Game persistence -------------------==//
//
// Typed game data, node-entry checkpoints, and save files.
//
//==------------------------------------------------------------------------==//

#ifndef TENGINE_PERSISTENCE_PERSISTENCE_H
#define TENGINE_PERSISTENCE_PERSISTENCE_H

#include "tengine/Platform/Storage/Storage.h"
#include "tengine/Support/Error.h"

#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <map>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <variant>
#include <vector>

namespace tengine::persistence {
using Value = std::variant<bool, int64_t, double, std::string>;
class Bank;

class BankSnapshot {
public:
  BankSnapshot();
  bool contains(const std::string &Key) const;
  Expected<Value> get(const std::string &Key) const;
  const std::map<std::string, Value> &values() const;

private:
  friend class Bank;
  explicit BankSnapshot(std::map<std::string, Value> Values);
  std::map<std::string, Value> Data;
};

class Bank {
public:
  Bank();
  bool contains(const std::string &Key) const;
  Expected<Value> get(const std::string &Key) const;
  Error set(const std::string &Key, Value Value);
  Error add(const std::string &Key, Value Amount);
  Error erase(const std::string &Key);

  BankSnapshot snapshot() const;
  Error restore(const BankSnapshot &Snapshot);

private:
  std::map<std::string, Value> Data;
};

inline constexpr uint32_t SaveFormatVersion = 1;

struct ContentIdentity {
  std::string GameID;
  std::string ContentVersion;
  bool operator==(const ContentIdentity &) const = default;
};

struct StoryPosition {
  std::string StoryID;
  std::string NodeID;
  bool operator==(const StoryPosition &) const = default;
};

struct SaveMetadata {
  uint32_t FormatVersion = SaveFormatVersion;
  ContentIdentity Content;
  StoryPosition Position;
  std::string Name;
  std::string ChapterName;
  std::string NodeName;
  int64_t SavedAtUnixSeconds = 0;
};

class Checkpoint {
public:
  static Expected<Checkpoint> capture(SaveMetadata Metadata,
                                      BankSnapshot EntryBank);
  const SaveMetadata &metadata() const;
  const BankSnapshot &entryBank() const;

private:
  Checkpoint(SaveMetadata Metadata, BankSnapshot EntryBank);
  SaveMetadata Metadata;
  BankSnapshot EntryBank;
};

Error validateCompatibility(const SaveMetadata &Metadata,
                            const ContentIdentity &ExpectedContent);

struct Options {
  platform::storage::Identity Identity = {"TEngine", "Game"};
  ContentIdentity Content;
  std::filesystem::path OverrideDirectory;
};

Expected<std::vector<std::byte>> encodeCheckpoint(const Checkpoint &Checkpoint);
Expected<SaveMetadata> readSaveMetadata(std::span<const std::byte> Bytes);
Expected<Checkpoint> decodeCheckpoint(std::span<const std::byte> Bytes,
                                      const ContentIdentity &ExpectedContent);

struct SaveSlot {
  std::string ID;
  bool operator==(const SaveSlot &) const = default;
};
enum class SaveAvailability { Compatible, Incompatible, Unreadable };

struct SaveInfo {
  SaveSlot Slot;
  std::optional<SaveMetadata> Metadata;
  SaveAvailability Availability = SaveAvailability::Compatible;
  Error Failure;
};

class SaveStore {
public:
  static Expected<std::unique_ptr<SaveStore>> open(const Options &Options);
  ~SaveStore();
  SaveStore(const SaveStore &) = delete;
  SaveStore &operator=(const SaveStore &) = delete;

  const std::filesystem::path &directory() const;
  Expected<std::vector<SaveInfo>> list() const;
  Expected<std::optional<SaveInfo>> latestCompatible() const;
  Expected<SaveMetadata> metadata(const SaveSlot &Slot) const;
  Expected<Checkpoint> read(const SaveSlot &Slot) const;

  Expected<SaveSlot> create(const Checkpoint &Checkpoint,
                            const std::string &DisplayName = {});
  Error write(const SaveSlot &Slot, const Checkpoint &Checkpoint,
              const std::string &DisplayName = {});
  Error erase(const SaveSlot &Slot);

private:
  struct Impl;
  explicit SaveStore(std::unique_ptr<Impl> State);
  std::unique_ptr<Impl> State;
};
} // namespace tengine::persistence

#endif // TENGINE_PERSISTENCE_PERSISTENCE_H

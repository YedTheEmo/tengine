#include "PersistenceInternal.h"

#include <cmath>
#include <limits>
#include <type_traits>

namespace tengine::persistence {
namespace io = tengine::detail::binary;

namespace detail {
void validateValue(const Value &Value) {
  if (Value.valueless_by_exception())
    io::fail("bank value has no active type");
  std::visit(
      [](const auto &Item) {
        using T = std::decay_t<decltype(Item)>;
        if constexpr (std::is_same_v<T, double>) {
          if (!std::isfinite(Item))
            io::fail("bank doubles must be finite");
        } else if constexpr (std::is_same_v<T, std::string>) {
          io::text(Item);
        }
      },
      Value);
}

void validateMetadata(const SaveMetadata &Metadata, bool RequireVersion) {
  if (RequireVersion && Metadata.FormatVersion != SaveFormatVersion)
    io::fail("unsupported save format version");
  io::identifier(Metadata.Content.GameID);
  io::identifier(Metadata.Content.ContentVersion);
  io::identifier(Metadata.Position.StoryID);
  io::identifier(Metadata.Position.NodeID);
  io::text(Metadata.Name);
  io::text(Metadata.ChapterName);
  io::text(Metadata.NodeName);
}
} // namespace detail

BankSnapshot::BankSnapshot() = default;

BankSnapshot::BankSnapshot(std::map<std::string, Value> Values)
    : Data(std::move(Values)) {}

bool BankSnapshot::contains(const std::string &Key) const {
  return Data.contains(Key);
}

const std::map<std::string, Value> &BankSnapshot::values() const {
  return Data;
}

Expected<Value> BankSnapshot::get(const std::string &Key) const {
  return io::guard([&]() -> Expected<Value> {
    io::identifier(Key);
    const auto Found = Data.find(Key);
    if (Found == Data.end())
      return makeError("tengine: missing bank key: " + Key);
    return Found->second;
  });
}

Bank::Bank() = default;

bool Bank::contains(const std::string &Key) const { return Data.contains(Key); }

Expected<Value> Bank::get(const std::string &Key) const {
  return io::guard([&]() -> Expected<Value> {
    io::identifier(Key);
    const auto Found = Data.find(Key);
    if (Found == Data.end())
      return makeError("tengine: missing bank key: " + Key);
    return Found->second;
  });
}

Error Bank::set(const std::string &Key, Value Value) {
  return io::guard([&]() -> Error {
    io::identifier(Key);
    detail::validateValue(Value);
    Data.insert_or_assign(Key, std::move(Value));
    return Error::success();
  });
}

Error Bank::add(const std::string &Key, Value Amount) {
  return io::guard([&]() -> Error {
    io::identifier(Key);
    detail::validateValue(Amount);
    const auto Found = Data.find(Key);
    if (Found == Data.end())
      return makeError("tengine: arithmetic requires an existing bank key: " +
                       Key);
    if (Found->second.index() != Amount.index() ||
        (Amount.index() != 1 && Amount.index() != 2))
      return makeError(
          "tengine: bank arithmetic requires matching numeric types: " + Key);

    // Check overflow before changing the stored value.
    if (auto *const IntegerAmount = std::get_if<int64_t>(&Amount)) {
      const auto CurrentValue = std::get<int64_t>(Found->second);
      if ((*IntegerAmount > 0 &&
           CurrentValue >
               std::numeric_limits<int64_t>::max() - *IntegerAmount) ||
          (*IntegerAmount < 0 &&
           CurrentValue < std::numeric_limits<int64_t>::min() - *IntegerAmount))
        return makeError("tengine: integer bank arithmetic overflow: " + Key);
      Found->second = CurrentValue + *IntegerAmount;
    } else {
      const double Result =
          std::get<double>(Found->second) + std::get<double>(Amount);
      if (!std::isfinite(Result))
        return makeError("tengine: double bank arithmetic overflow: " + Key);
      Found->second = Result;
    }
    return Error::success();
  });
}

Error Bank::erase(const std::string &Key) {
  return io::guard([&]() -> Error {
    io::identifier(Key);
    Data.erase(Key);
    return Error::success();
  });
}

BankSnapshot Bank::snapshot() const { return BankSnapshot(Data); }

Error Bank::restore(const BankSnapshot &Snapshot) {
  return io::guard([&]() -> Error {
    for (const auto &[Key, Value] : Snapshot.values()) {
      io::identifier(Key);
      detail::validateValue(Value);
    }

    // Replace the bank only after every snapshot entry has been validated.
    auto Replacement = Snapshot.values();
    Data.swap(Replacement);
    return Error::success();
  });
}

Checkpoint::Checkpoint(SaveMetadata Metadata, BankSnapshot EntryBank)
    : Metadata(std::move(Metadata)), EntryBank(std::move(EntryBank)) {}

Expected<Checkpoint> Checkpoint::capture(SaveMetadata Metadata,
                                         BankSnapshot EntryBank) {
  return io::guard([&]() -> Expected<Checkpoint> {
    detail::validateMetadata(Metadata, true);
    for (const auto &[Key, Value] : EntryBank.values()) {
      io::identifier(Key);
      detail::validateValue(Value);
    }
    return Checkpoint(std::move(Metadata), std::move(EntryBank));
  });
}

const SaveMetadata &Checkpoint::metadata() const { return Metadata; }

const BankSnapshot &Checkpoint::entryBank() const { return EntryBank; }

Error validateCompatibility(const SaveMetadata &Metadata,
                            const ContentIdentity &ExpectedContent) {
  return io::guard([&]() -> Error {
    detail::validateMetadata(Metadata, false);
    io::identifier(ExpectedContent.GameID);
    io::identifier(ExpectedContent.ContentVersion);
    if (Metadata.FormatVersion != SaveFormatVersion)
      return makeError("tengine: unsupported save format version");
    if (Metadata.Content.GameID != ExpectedContent.GameID)
      return makeError("tengine: save belongs to a different game");
    if (Metadata.Content.ContentVersion != ExpectedContent.ContentVersion)
      return makeError(
          "tengine: save content version does not match this game");
    return Error::success();
  });
}
} // namespace tengine::persistence

#include "PersistenceInternal.h"

namespace tengine::persistence {
namespace io = tengine::detail::binary;

namespace detail {
void writeValue(io::Writer &Output, const Value &Value) {
  validateValue(Value);

  // Variant ordering defines the stored type tags.
  Output.scalar(static_cast<uint32_t>(Value.index()));
  std::visit(
      [&](const auto &Item) {
        using T = std::decay_t<decltype(Item)>;
        if constexpr (std::is_same_v<T, std::string>)
          Output.string(Item);
        else
          Output.scalar(Item);
      },
      Value);
}

Value readValue(io::Reader &Input) {
  switch (Input.scalar<uint32_t>()) {
  case 0:
    return Input.scalar<bool>();
  case 1:
    return Input.scalar<int64_t>();
  case 2:
    return Input.scalar<double>();
  case 3:
    return Input.string();
  default:
    io::fail("invalid bank value tag");
  }
  return false;
}

void writeBank(io::Writer &Output, const BankSnapshot &Bank) {
  Output.count(Bank.values().size());
  for (const auto &[Key, Value] : Bank.values()) {
    io::identifier(Key);
    Output.string(Key);
    writeValue(Output, Value);
  }
}

BankSnapshot readBank(io::Reader &Input) {
  const auto Count = Input.count(10);
  Bank Bank;
  for (size_t I = 0; I < Count; ++I) {
    auto Key = Input.string();
    if (Bank.contains(Key))
      io::fail("duplicate bank key in checkpoint");
    auto Value = readValue(Input);
    io::require(Bank.set(Key, std::move(Value)));
  }
  return Bank.snapshot();
}

void writeContent(io::Writer &Output, const ContentIdentity &Content) {
  Output.string(Content.GameID);
  Output.string(Content.ContentVersion);
}

ContentIdentity readContent(io::Reader &Input) {
  ContentIdentity Value;
  Value.GameID = Input.string();
  Value.ContentVersion = Input.string();
  return Value;
}

void writePosition(io::Writer &Output, const StoryPosition &Position) {
  Output.string(Position.StoryID);
  Output.string(Position.NodeID);
}

StoryPosition readPosition(io::Reader &Input) {
  StoryPosition Value;
  Value.StoryID = Input.string();
  Value.NodeID = Input.string();
  return Value;
}
} // namespace detail

static void writeMetadata(io::Writer &Output, const SaveMetadata &Metadata) {
  detail::writeContent(Output, Metadata.Content);
  detail::writePosition(Output, Metadata.Position);
  Output.string(Metadata.Name);
  Output.string(Metadata.ChapterName);
  Output.string(Metadata.NodeName);
  Output.scalar(Metadata.SavedAtUnixSeconds);
}

static SaveMetadata readMetadata(io::Reader &Input, uint32_t Version) {
  SaveMetadata Metadata;
  Metadata.FormatVersion = Version;
  Metadata.Content = detail::readContent(Input);
  Metadata.Position = detail::readPosition(Input);
  Metadata.Name = Input.string();
  Metadata.ChapterName = Input.string();
  Metadata.NodeName = Input.string();
  Metadata.SavedAtUnixSeconds = Input.scalar<int64_t>();
  detail::validateMetadata(Metadata, false);
  return Metadata;
}

Expected<std::vector<std::byte>>
encodeCheckpoint(const Checkpoint &Checkpoint) {
  return io::guard([&]() -> Expected<std::vector<std::byte>> {
    detail::validateMetadata(Checkpoint.metadata(), true);
    io::Writer Output(detail::SaveLimit - io::HeaderSize);
    writeMetadata(Output, Checkpoint.metadata());
    detail::writeBank(Output, Checkpoint.entryBank());
    return io::packet(detail::SaveMagic, SaveFormatVersion, Output,
                      detail::SaveLimit);
  });
}

Expected<SaveMetadata> readSaveMetadata(std::span<const std::byte> Bytes) {
  return io::guard([&]() -> Expected<SaveMetadata> {
    const auto Packet = io::unpack(Bytes, detail::SaveMagic, detail::SaveLimit);
    if (Packet.Version != SaveFormatVersion)
      io::fail("unsupported save format version");
    io::Reader Input(Packet.Payload);
    return readMetadata(Input, Packet.Version);
  });
}

Expected<Checkpoint> decodeCheckpoint(std::span<const std::byte> Bytes,
                                      const ContentIdentity &ExpectedContent) {
  return io::guard([&]() -> Expected<Checkpoint> {
    const auto Packet = io::unpack(Bytes, detail::SaveMagic, detail::SaveLimit);
    if (Packet.Version != SaveFormatVersion)
      io::fail("unsupported save format version");
    io::Reader Input(Packet.Payload);
    auto Metadata = readMetadata(Input, Packet.Version);
    io::require(validateCompatibility(Metadata, ExpectedContent));

    // Read the bank only after checking save compatibility.
    auto Bank = detail::readBank(Input);
    Input.finish();
    return Checkpoint::capture(std::move(Metadata), std::move(Bank));
  });
}
} // namespace tengine::persistence

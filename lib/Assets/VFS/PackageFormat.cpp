#include "PackageFormat.h"

#include <algorithm>
#include <cstring>
#include <limits>
#include <set>
#include <utility>

namespace tengine::assets::vfs {

static bool validType(ResourceType Type) {
  switch (Type) {
  case ResourceType::Binary:
  case ResourceType::Text:
  case ResourceType::Image:
  case ResourceType::Model:
  case ResourceType::Font:
  case ResourceType::Audio:
  case ResourceType::Shader:
  case ResourceType::Story:
  case ResourceType::Scene:
    return true;
  }
  return false;
}

namespace {
struct Reader {
  std::span<const std::byte> Bytes;
  size_t Cursor = 0;

  template <typename T> Expected<T> integer() {
    if (Bytes.size() - Cursor < sizeof(T))
      return makeError("tengine: truncated package index");
    T Value = 0;
    for (size_t I = 0; I < sizeof(T); ++I)
      Value |= static_cast<T>(std::to_integer<uint8_t>(Bytes[Cursor++]))
               << (I * 8);
    return Value;
  }
};
} // namespace

template <typename T>
static void append(std::vector<std::byte> &Bytes, T Value) {
  for (size_t I = 0; I < sizeof(T); ++I)
    Bytes.push_back(static_cast<std::byte>((Value >> (I * 8)) & 0xff));
}

Error validate(const PackageIndex &Index, uint64_t PackageSize) {
  if (Index.FormatVersion != PackageFormatVersion ||
      Index.Entries.size() > std::numeric_limits<uint32_t>::max())
    return makeError("tengine: unsupported package version or entry count");
  std::set<std::string> Names;
  std::vector<std::pair<uint64_t, uint64_t>> Ranges;
  for (const auto &Entry : Index.Entries) {
    const auto &Name = Entry.LogicalPath.string();
    auto Parsed = Path::parse(Name);
    if (!Parsed || Name.empty() || Parsed->string() != Name ||
        Name.size() > std::numeric_limits<uint32_t>::max() ||
        !Names.insert(Name).second || !validType(Entry.Type))
      return makeError("tengine: invalid or duplicate package entry");
    if (Entry.Offset > PackageSize || Entry.Size > PackageSize - Entry.Offset)
      return makeError("tengine: package entry exceeds file bounds");
    if (Entry.Size)
      Ranges.emplace_back(Entry.Offset, Entry.Offset + Entry.Size);
  }
  for (const auto &Name : Names) {
    size_t Position = Name.find('/');
    while (Position != std::string::npos) {
      if (Names.contains(Name.substr(0, Position)))
        return makeError("tengine: package file conflicts with a directory");
      Position = Name.find('/', Position + 1);
    }
  }

  // Check sorted byte ranges so package entries cannot overlap.
  std::sort(Ranges.begin(), Ranges.end());
  for (size_t I = 1; I < Ranges.size(); ++I)
    if (Ranges[I].first < Ranges[I - 1].second)
      return makeError("tengine: overlapping package payloads");
  return Error::success();
}

namespace detail {
bool validUTF8(std::string_view Text) {
  size_t I = 0;
  while (I < Text.size()) {
    const auto First = static_cast<unsigned char>(Text[I++]);
    if (First < 0x80)
      continue;
    unsigned Count;
    uint32_t Value;
    uint32_t Minimum;
    if (First >= 0xc2 && First <= 0xdf) {
      Count = 1;
      Value = First & 0x1f;
      Minimum = 0x80;
    } else if (First >= 0xe0 && First <= 0xef) {
      Count = 2;
      Value = First & 0x0f;
      Minimum = 0x800;
    } else if (First >= 0xf0 && First <= 0xf4) {
      Count = 3;
      Value = First & 0x07;
      Minimum = 0x10000;
    } else {
      return false;
    }
    if (Text.size() - I < Count)
      return false;
    for (unsigned J = 0; J < Count; ++J) {
      const auto Next = static_cast<unsigned char>(Text[I++]);
      if ((Next & 0xc0) != 0x80)
        return false;
      Value = (Value << 6) | (Next & 0x3f);
    }
    if (Value < Minimum || Value > 0x10ffff ||
        (Value >= 0xd800 && Value <= 0xdfff))
      return false;
  }
  return true;
}

Expected<PackageHeader> decodePackageHeader(std::span<const std::byte> Bytes,
                                            uint64_t PackageSize) {
  if (Bytes.size() < PackageHeaderSize || PackageSize < PackageHeaderSize ||
      std::memcmp(Bytes.data(), PackageMagic.data(), PackageMagic.size()) != 0)
    return makeError("tengine: invalid package header");
  Reader Input{Bytes, PackageMagic.size()};
  auto Version = Input.integer<uint32_t>();
  auto Count = Input.integer<uint32_t>();
  auto IndexSize = Input.integer<uint64_t>();
  if (!Version || !Count || !IndexSize)
    return makeError("tengine: truncated package header");
  if (*Version != PackageFormatVersion ||
      *IndexSize > PackageSize - PackageHeaderSize ||
      *IndexSize > std::numeric_limits<size_t>::max() - PackageHeaderSize ||
      *Count > *IndexSize / (PackageEntrySize + 1))
    return makeError("tengine: unsupported or inconsistent package header");
  return PackageHeader{*Count, *IndexSize};
}

Expected<PackageIndex> decodePackageIndex(std::span<const std::byte> Bytes,
                                          uint64_t PackageSize) {
  auto Header = decodePackageHeader(Bytes, PackageSize);
  if (!Header)
    return Header.takeError();
  if (Bytes.size() != PackageHeaderSize + Header->IndexSize)
    return makeError("tengine: package index length mismatch");
  Reader Input{Bytes, static_cast<size_t>(PackageHeaderSize)};
  PackageIndex Result;
  Result.Entries.reserve(Header->EntryCount);
  for (uint32_t I = 0; I < Header->EntryCount; ++I) {
    auto Length = Input.integer<uint32_t>();
    auto Type = Input.integer<uint32_t>();
    auto Offset = Input.integer<uint64_t>();
    auto Size = Input.integer<uint64_t>();
    if (!Length || !Type || !Offset || !Size ||
        *Length > Bytes.size() - Input.Cursor)
      return makeError("tengine: truncated package entry");
    const std::string Name(
        reinterpret_cast<const char *>(Bytes.data() + Input.Cursor), *Length);
    Input.Cursor += *Length;
    auto LogicalPath = Path::parse(Name);
    if (!LogicalPath || LogicalPath->empty() || LogicalPath->string() != Name ||
        *Type > 8 || *Offset < Bytes.size())
      return makeError("tengine: invalid package path, type or payload offset");
    Result.Entries.push_back(
        {*LogicalPath, static_cast<ResourceType>(*Type), *Offset, *Size});
  }
  if (Input.Cursor != Bytes.size())
    return makeError("tengine: trailing bytes in package index");
  if (auto Failure = validate(Result, PackageSize))
    return Failure;
  return Result;
}

Expected<std::vector<std::byte>> encodePackageIndex(const PackageIndex &Index) {
  uint64_t IndexSize = 0;
  uint64_t PackageSize = PackageHeaderSize;
  for (const auto &Entry : Index.Entries) {
    const auto Length = Entry.LogicalPath.string().size();
    if (Length > std::numeric_limits<uint32_t>::max() ||
        IndexSize >
            std::numeric_limits<uint64_t>::max() - PackageEntrySize - Length ||
        Entry.Size > std::numeric_limits<uint64_t>::max() - Entry.Offset)
      return makeError("tengine: package index size overflow");
    IndexSize += PackageEntrySize + Length;
    PackageSize = std::max(PackageSize, Entry.Offset + Entry.Size);
  }
  if (IndexSize > std::numeric_limits<size_t>::max() - PackageHeaderSize)
    return makeError("tengine: package index exceeds addressable memory");
  if (auto Failure = validate(Index, PackageSize))
    return Failure;
  const uint64_t PayloadStart = PackageHeaderSize + IndexSize;
  std::vector<std::byte> Result;
  Result.reserve(static_cast<size_t>(PayloadStart));
  for (const auto Character : PackageMagic)
    Result.push_back(static_cast<std::byte>(Character));
  append(Result, PackageFormatVersion);
  append(Result, static_cast<uint32_t>(Index.Entries.size()));
  append(Result, IndexSize);
  for (const auto &Entry : Index.Entries) {
    if (Entry.Offset < PayloadStart)
      return makeError("tengine: package payload overlaps the header or index");
    append(Result, static_cast<uint32_t>(Entry.LogicalPath.string().size()));
    append(Result, static_cast<uint32_t>(Entry.Type));
    append(Result, Entry.Offset);
    append(Result, Entry.Size);
    for (const auto Character : Entry.LogicalPath.string())
      Result.push_back(
          static_cast<std::byte>(static_cast<unsigned char>(Character)));
  }
  return Result;
}
} // namespace detail
} // namespace tengine::assets::vfs

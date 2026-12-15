#ifndef TENGINE_LIB_PERSISTENCE_PERSISTENCEINTERNAL_H
#define TENGINE_LIB_PERSISTENCE_PERSISTENCEINTERNAL_H

#include "BinaryIO.h"
#include "tengine/Persistence/Persistence.h"

namespace tengine::persistence::detail {
inline constexpr size_t SaveLimit = 64 * 1024 * 1024;
inline constexpr std::string_view SaveMagic{"TENGSAV\0", 8};
void validateValue(const Value &Value);
void validateMetadata(const SaveMetadata &Metadata, bool RequireVersion);
void writeValue(tengine::detail::binary::Writer &Output, const Value &Value);
Value readValue(tengine::detail::binary::Reader &Input);
void writeBank(tengine::detail::binary::Writer &Output,
               const BankSnapshot &Bank);
BankSnapshot readBank(tengine::detail::binary::Reader &Input);
void writeContent(tengine::detail::binary::Writer &Output,
                  const ContentIdentity &Content);
ContentIdentity readContent(tengine::detail::binary::Reader &Input);
void writePosition(tengine::detail::binary::Writer &Output,
                   const StoryPosition &Position);
StoryPosition readPosition(tengine::detail::binary::Reader &Input);
} // namespace tengine::persistence::detail

#endif // TENGINE_LIB_PERSISTENCE_PERSISTENCEINTERNAL_H

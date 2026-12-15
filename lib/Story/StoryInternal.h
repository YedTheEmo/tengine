#ifndef TENGINE_LIB_STORY_STORYINTERNAL_H
#define TENGINE_LIB_STORY_STORYINTERNAL_H

#include "PersistenceInternal.h"
#include "tengine/Story/StoryRuntime.h"

namespace tengine::story::detail {
inline constexpr size_t ProgramLimit = 256 * 1024 * 1024;
inline constexpr std::string_view ProgramMagic{"TENGSTR\0", 8};
void validateOperand(const Operand &Operand);
void validateCondition(const Condition &Condition);
void validateManifest(const assets::AssetManifest &Manifest);
persistence::Value resolve(const Operand &Operand,
                           const persistence::Bank &Bank);
bool evaluate(const Condition &Condition, const persistence::Bank &Bank);
Error sourceError(const SourceLocation &Source, const std::string &NodeID,
                  const Error &Failure);
} // namespace tengine::story::detail

#endif // TENGINE_LIB_STORY_STORYINTERNAL_H

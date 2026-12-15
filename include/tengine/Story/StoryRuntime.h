//==------------------- StoryRuntime.h - Story execution -------------------==//
//
// Story instructions, branching nodes, and their execution.
//
//==------------------------------------------------------------------------==//

#ifndef TENGINE_STORY_STORYRUNTIME_H
#define TENGINE_STORY_STORYRUNTIME_H

#include "tengine/Assets/Manifest.h"
#include "tengine/Assets/VFS/VirtualFileSystem.h"
#include "tengine/Persistence/Persistence.h"

#include <cstddef>
#include <cstdint>
#include <map>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <variant>
#include <vector>

namespace tengine::story {
namespace detail {
class Access;
} // namespace detail

struct SourceLocation {
  std::string Path;
  uint32_t Line = 0;
  uint32_t Column = 0;
};

struct BankReference {
  std::string Key;
};

using Operand = std::variant<persistence::Value, BankReference>;
enum class Comparison {
  Equal,
  NotEqual,
  Less,
  LessEqual,
  Greater,
  GreaterEqual
};

struct Condition {
  Operand Left;
  Comparison Operator = Comparison::Equal;
  Operand Right;
};

struct Say {
  std::string Speaker;
  std::string Text;
};

struct ChoiceOption {
  std::string ID;
  std::string Text;
  std::string TargetNodeID;
  std::optional<Condition> AvailableWhen;
};

struct Choose {
  std::string Speaker;
  std::string Text;
  std::vector<ChoiceOption> Options;
};

struct Set {
  std::string Key;
  Operand Value;
};

struct Add {
  std::string Key;
  Operand Amount;
};

struct Branch {
  Condition Test;
  uint32_t IfTrue = 0;
  uint32_t IfFalse = 0;
};

struct Jump {
  uint32_t Instruction = 0;
};

struct WaitEvent {
  std::string EventID;
};

struct Emit {
  std::string ActionID;
  std::map<std::string, Operand> Arguments;
};

struct GoTo {
  std::string NodeID;
};

struct Complete {};

using Operation = std::variant<Say, Choose, Set, Add, Branch, Jump, WaitEvent,
                               Emit, GoTo, Complete>;

struct Instruction {
  Operation Operation;
  SourceLocation Source;
};

inline constexpr uint32_t ProgramFormatVersion = 1;

struct Chapter {
  std::string ID;
  std::string Title;
  std::vector<std::string> NodeIDs;
};

struct Node {
  std::string ID;
  std::string DisplayName;
  std::string ChapterID;
  std::string SceneID;
  assets::AssetManifest Resources;
  std::vector<Instruction> Instructions;
};

struct Program {
  uint32_t FormatVersion = ProgramFormatVersion;
  persistence::ContentIdentity Content;
  std::string StoryID;
  std::string StartNodeID;
  std::vector<Chapter> Chapters;
  std::vector<Node> Nodes;
};

Error validate(const Program &Program);
Expected<const Node *> findNode(const Program &Program,
                                const std::string &NodeID);

enum class ExecutionState {
  Inactive,
  Loading,
  Running,
  WaitingForEvent,
  Dialogue,
  Choice,
  Completed,
  Failed
};

struct PromptID {
  uint64_t Value = 0;
  bool operator==(const PromptID &) const = default;
};

struct DialoguePrompt {
  PromptID ID;
  std::string Speaker;
  std::string Text;
};

struct AvailableChoice {
  std::string ID;
  std::string Text;
};

struct ChoicePrompt {
  PromptID ID;
  std::string Speaker;
  std::string Text;
  std::vector<AvailableChoice> Options;
};

using Prompt = std::variant<std::monostate, DialoguePrompt, ChoicePrompt>;

struct Status {
  ExecutionState State = ExecutionState::Inactive;
  persistence::StoryPosition Position;
  std::optional<persistence::StoryPosition> PendingPosition;
  Prompt Presentation;
  std::string WaitingForEvent;
  Error Failure;
};

struct Event {
  std::string ID;
  std::map<std::string, persistence::Value> Values;
};

struct ActionInvocation {
  std::string ID;
  std::map<std::string, persistence::Value> Arguments;
};

struct NodeEntry {
  persistence::StoryPosition Position;
  std::string ChapterName;
  std::string NodeName;
  std::string SceneID;
  assets::AssetManifest Resources;
  persistence::BankSnapshot EntryBank;
};

class Host {
public:
  virtual ~Host() = default;
  virtual Error requestNodeEntry(const NodeEntry &Entry) = 0;
  virtual Error invoke(const ActionInvocation &Action) = 0;
};

class Interpreter {
public:
  static Expected<std::unique_ptr<Interpreter>>
  create(std::shared_ptr<const Program> Program, persistence::Bank &Bank,
         Host &Host);
  ~Interpreter();
  Interpreter(const Interpreter &) = delete;
  Interpreter &operator=(const Interpreter &) = delete;

  Error start();
  Error restore(const persistence::Checkpoint &Checkpoint);

  Error activateNode(const NodeEntry &Entry);
  void failNodeEntry(Error Failure);

  Error advance();
  Error publish(Event Event);

  Error continueDialogue(PromptID Prompt);
  Error choose(PromptID Prompt, const std::string &OptionID);

  const Status &status() const;

private:
  friend class detail::Access;
  struct Impl;
  explicit Interpreter(std::unique_ptr<Impl> State);
  std::unique_ptr<Impl> State;
};

Expected<std::vector<std::byte>> encodeProgram(const Program &Program);
Expected<Program> decodeProgram(std::span<const std::byte> Bytes);
Expected<Program> loadProgram(const assets::vfs::FileSystem &Content,
                              const assets::vfs::Path &Path);
} // namespace tengine::story

#endif // TENGINE_STORY_STORYRUNTIME_H

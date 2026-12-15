#include "StoryAccess.h"
#include "StoryInternal.h"

#include <exception>
#include <limits>
#include <type_traits>

namespace tengine::story {
namespace io = tengine::detail::binary;

static bool sameManifest(const assets::AssetManifest &A,
                         const assets::AssetManifest &B) {
  if (A.Resources.size() != B.Resources.size())
    return false;
  for (size_t I = 0; I < A.Resources.size(); ++I) {
    if (A.Resources[I].index() != B.Resources[I].index())
      return false;
    const bool Same = std::visit(
        [&](const auto &Left) {
          using T = std::decay_t<decltype(Left)>;
          const auto &Right = std::get<T>(B.Resources[I]);
          if constexpr (std::is_same_v<T, assets::DefaultFontRequest>) {
            if (Left.Face != Right.Face)
              return false;
          } else if (Left.Path != Right.Path) {
            return false;
          }
          if constexpr (std::is_same_v<T, assets::TextureRequest>) {
            return Left.Options.Minification == Right.Options.Minification &&
                   Left.Options.Magnification == Right.Options.Magnification &&
                   Left.Options.U == Right.Options.U &&
                   Left.Options.V == Right.Options.V;
          } else if constexpr (std::is_same_v<T, assets::FontRequest> ||
                               std::is_same_v<T, assets::DefaultFontRequest>) {
            return Left.Options.RasterSize == Right.Options.RasterSize &&
                   Left.Options.Smooth == Right.Options.Smooth;
          } else if constexpr (std::is_same_v<T, assets::ShaderRequest>) {
            return Left.Stage == Right.Stage;
          } else {
            return true;
          }
        },
        A.Resources[I]);
    if (!Same)
      return false;
  }
  return true;
}

static bool sameEntry(const NodeEntry &A, const NodeEntry &B) {
  return A.Position == B.Position && A.ChapterName == B.ChapterName &&
         A.NodeName == B.NodeName && A.SceneID == B.SceneID &&
         A.EntryBank.values() == B.EntryBank.values() &&
         sameManifest(A.Resources, B.Resources);
}

namespace {
struct Flag {
  bool &Value;

  explicit Flag(bool &Value) : Value(Value) { Value = true; }

  ~Flag() { Value = false; }
};
} // namespace

struct Interpreter::Impl {
  std::shared_ptr<const story::Program> Program;
  persistence::Bank *Bank = nullptr;
  Host *Owner = nullptr;
  story::Status Current;
  const Node *Active = nullptr;
  size_t Cursor = 0;
  std::optional<NodeEntry> Pending;
  std::map<std::string, std::string> ChoiceTargets;
  uint64_t PromptCounter = 0;
  bool Advancing = false;
  bool InCallback = false;
  Error CallbackFailure;

  struct Recovery {
    Status Current;
    const Node *Active;
    size_t Cursor;
    std::map<std::string, std::string> ChoiceTargets;
    persistence::BankSnapshot Bank;
  };

  std::optional<Recovery> Previous;

  bool busy() const { return Advancing || InCallback; }

  Error fail(Error Failure) {
    if (!Failure)
      Failure = makeError("tengine: story node entry failed");
    Current.State = ExecutionState::Failed;
    Current.Failure = Failure;
    Current.PendingPosition.reset();
    Current.Presentation = std::monostate{};
    Current.WaitingForEvent.clear();
    Pending.reset();
    ChoiceTargets.clear();
    return Failure;
  }

  PromptID promptID() {
    if (PromptCounter == std::numeric_limits<uint64_t>::max())
      io::fail("story prompt ID capacity exhausted");
    return {++PromptCounter};
  }

  Error requestEntry(const std::string &ID,
                     persistence::BankSnapshot EntryBank) {
    auto Result = io::guard([&]() -> Error {
      const auto *const Node = io::take(findNode(*Program, ID));
      const Chapter *Chapter = nullptr;
      for (const auto &Candidate : Program->Chapters)
        if (Candidate.ID == Node->ChapterID) {
          Chapter = &Candidate;
          break;
        }
      if (!Node->ChapterID.empty() && !Chapter)
        io::fail("story node chapter no longer exists");
      NodeEntry Entry{{Program->StoryID, Node->ID},
                      Chapter ? Chapter->Title : std::string{},
                      Node->DisplayName,
                      Node->SceneID,
                      Node->Resources,
                      std::move(EntryBank)};

      // Keep interpreter and bank state for recovery if this entry fails.
      Previous.emplace(
          Recovery{Current, Active, Cursor, ChoiceTargets, Bank->snapshot()});
      auto Next = Current;
      Next.State = ExecutionState::Loading;
      Next.PendingPosition = Entry.Position;
      Next.Presentation = std::monostate{};
      Next.WaitingForEvent.clear();
      Next.Failure = Error::success();
      Pending.emplace(std::move(Entry));
      Current = std::move(Next);
      ChoiceTargets.clear();
      CallbackFailure = Error::success();
      Error Failure;
      {
        Flag Callback(InCallback);
        Failure = Owner->requestNodeEntry(*Pending);
      }
      if (CallbackFailure)
        return CallbackFailure;
      return Failure;
    });
    return Result ? fail(Result) : Error::success();
  }

  void execute(const Operation &Operation) {
    std::visit(
        [&](const auto &InstructionOperation) {
          using T = std::decay_t<decltype(InstructionOperation)>;
          if constexpr (std::is_same_v<T, Say>) {
            DialoguePrompt Prompt{promptID(), InstructionOperation.Speaker,
                                  InstructionOperation.Text};
            Current.Presentation = std::move(Prompt);
            ++Cursor;
            Current.State = ExecutionState::Dialogue;
          } else if constexpr (std::is_same_v<T, Choose>) {
            ChoicePrompt Prompt;
            Prompt.Speaker = InstructionOperation.Speaker;
            Prompt.Text = InstructionOperation.Text;
            std::map<std::string, std::string> Targets;
            for (const auto &Option : InstructionOperation.Options)
              if (!Option.AvailableWhen ||
                  detail::evaluate(*Option.AvailableWhen, *Bank)) {
                Prompt.Options.push_back({Option.ID, Option.Text});
                Targets.emplace(Option.ID, Option.TargetNodeID);
              }
            if (Prompt.Options.empty())
              io::fail("story choice has no available options");
            Prompt.ID = promptID();
            Current.Presentation = std::move(Prompt);
            ChoiceTargets = std::move(Targets);
            Current.State = ExecutionState::Choice;
          } else if constexpr (std::is_same_v<T, Set>) {
            io::require(
                Bank->set(InstructionOperation.Key,
                          detail::resolve(InstructionOperation.Value, *Bank)));
            ++Cursor;
          } else if constexpr (std::is_same_v<T, Add>) {
            io::require(
                Bank->add(InstructionOperation.Key,
                          detail::resolve(InstructionOperation.Amount, *Bank)));
            ++Cursor;
          } else if constexpr (std::is_same_v<T, Branch>) {
            Cursor = detail::evaluate(InstructionOperation.Test, *Bank)
                         ? InstructionOperation.IfTrue
                         : InstructionOperation.IfFalse;
          } else if constexpr (std::is_same_v<T, Jump>) {
            Cursor = InstructionOperation.Instruction;
          } else if constexpr (std::is_same_v<T, WaitEvent>) {
            Current.WaitingForEvent = InstructionOperation.EventID;
            ++Cursor;
            Current.State = ExecutionState::WaitingForEvent;
          } else if constexpr (std::is_same_v<T, Emit>) {
            ActionInvocation Invocation;
            Invocation.ID = InstructionOperation.ActionID;
            for (const auto &[Name, Operand] : InstructionOperation.Arguments)
              Invocation.Arguments.emplace(Name,
                                           detail::resolve(Operand, *Bank));
            Error Failure;
            {
              Flag Callback(InCallback);
              Failure = Owner->invoke(Invocation);
            }
            io::require(Failure);
            ++Cursor;
          } else if constexpr (std::is_same_v<T, GoTo>) {
            io::require(
                requestEntry(InstructionOperation.NodeID, Bank->snapshot()));
          } else {
            Current.State = ExecutionState::Completed;
            Current.Presentation = std::monostate{};
            Current.WaitingForEvent.clear();
            ChoiceTargets.clear();
            ++Cursor;
          }
        },
        Operation);
  }
};

Interpreter::Interpreter(std::unique_ptr<Impl> State)
    : State(std::move(State)) {}

Interpreter::~Interpreter() = default;

Expected<std::unique_ptr<Interpreter>>
Interpreter::create(std::shared_ptr<const Program> Program,
                    persistence::Bank &Bank, Host &Host) {
  return io::guard([&]() -> Expected<std::unique_ptr<Interpreter>> {
    if (!Program)
      return makeError("tengine: story interpreter requires a program");
    io::require(validate(*Program));
    auto State = std::make_unique<Impl>();
    State->Program = std::move(Program);
    State->Bank = &Bank;
    State->Owner = &Host;
    return std::unique_ptr<Interpreter>(new Interpreter(std::move(State)));
  });
}

Error Interpreter::start() {
  return io::guard([&]() -> Error {
    if (State->busy())
      return makeError(
          "tengine: story control changes must be deferred until callbacks finish");
    if (State->Current.State != ExecutionState::Inactive &&
        State->Current.State != ExecutionState::Completed &&
        State->Current.State != ExecutionState::Failed)
      return makeError("tengine: story interpreter is already active");
    return State->requestEntry(State->Program->StartNodeID,
                               State->Bank->snapshot());
  });
}

Error Interpreter::restore(const persistence::Checkpoint &Checkpoint) {
  return io::guard([&]() -> Error {
    if (State->busy() || State->Current.State == ExecutionState::Loading)
      return makeError(
          "tengine: cannot restore during story execution or node loading");
    io::require(persistence::validateCompatibility(Checkpoint.metadata(),
                                                   State->Program->Content));
    const auto &Position = Checkpoint.metadata().Position;
    if (Position.StoryID != State->Program->StoryID)
      return makeError("tengine: checkpoint belongs to another story");
    const auto *const Node =
        io::take(findNode(*State->Program, Position.NodeID));
    return State->requestEntry(Node->ID, Checkpoint.entryBank());
  });
}

Error Interpreter::activateNode(const NodeEntry &Entry) {
  return io::guard([&]() -> Error {
    if (State->busy())
      return makeError(
          "tengine: node activation must be deferred until callbacks finish");
    if (State->Current.State != ExecutionState::Loading || !State->Pending ||
        !sameEntry(Entry, *State->Pending))
      return makeError(
          "tengine: node activation does not match the outstanding entry");
    const auto *const Node =
        io::take(findNode(*State->Program, Entry.Position.NodeID));
    auto Current = State->Current;
    Current.Position = State->Pending->Position;
    Current.PendingPosition.reset();
    Current.Presentation = std::monostate{};
    Current.WaitingForEvent.clear();
    Current.Failure = Error::success();
    Current.State = ExecutionState::Running;
    if (auto Failure = State->Bank->restore(State->Pending->EntryBank))
      return State->fail(Failure);
    State->Current = std::move(Current);
    State->Active = Node;

    // Restart from the node-entry bank and first instruction.
    State->Cursor = 0;
    State->Pending.reset();
    State->ChoiceTargets.clear();
    State->Previous.reset();
    return Error::success();
  });
}

Error detail::Access::recover(Interpreter &Interpreter) {
  auto &InterpreterState = *Interpreter.State;
  if (InterpreterState.busy() || !InterpreterState.Previous)
    return makeError("tengine: no recoverable story transition");
  return io::guard([&]() -> Error {
    auto Restored = InterpreterState.Previous->Current;

    // Give restored prompts fresh IDs so old replies cannot be accepted.
    std::visit(
        [&](auto &Prompt) {
          using T = std::decay_t<decltype(Prompt)>;
          if constexpr (!std::is_same_v<T, std::monostate>)
            Prompt.ID = InterpreterState.promptID();
        },
        Restored.Presentation);
    if (auto Failure =
            InterpreterState.Bank->restore(InterpreterState.Previous->Bank))
      return Failure;
    InterpreterState.Current = std::move(Restored);
    InterpreterState.Active = InterpreterState.Previous->Active;
    InterpreterState.Cursor = InterpreterState.Previous->Cursor;
    InterpreterState.ChoiceTargets =
        std::move(InterpreterState.Previous->ChoiceTargets);
    InterpreterState.Pending.reset();
    InterpreterState.CallbackFailure = {};
    InterpreterState.Previous.reset();
    return Error::success();
  });
}

void Interpreter::failNodeEntry(Error Failure) {
  if (State->Current.State != ExecutionState::Loading)
    return;
  if (!Failure)
    Failure = makeError("tengine: story node entry failed");
  if (State->InCallback)
    State->CallbackFailure = std::move(Failure);
  else
    State->fail(std::move(Failure));
}

Error Interpreter::advance() {
  if (State->busy())
    return makeError("tengine: recursive story execution is not supported");
  if (State->Current.State == ExecutionState::Failed)
    return State->Current.Failure;
  if (State->Current.State != ExecutionState::Running)
    return Error::success();
  Flag Advancing(State->Advancing);
  const Instruction *CurrentInstruction = nullptr;
  try {
    // Bound instruction loops; prompts and waits suspend execution.
    constexpr size_t MaxInstructionsPerAdvance = 10000;
    size_t ExecutedInstructionCount = 0;
    while (State->Current.State == ExecutionState::Running) {
      if (!State->Active ||
          State->Cursor >= State->Active->Instructions.size()) {
        CurrentInstruction = nullptr;
        io::fail("story execution exceeded node instruction bounds");
      }
      CurrentInstruction = &State->Active->Instructions[State->Cursor];
      if (ExecutedInstructionCount == MaxInstructionsPerAdvance)
        io::fail("story instruction budget exceeded");
      ++ExecutedInstructionCount;
      State->execute(CurrentInstruction->Operation);
    }
    return Error::success();
  } catch (const io::Failure &Failure) {
    return State->fail(detail::sourceError(
        CurrentInstruction ? CurrentInstruction->Source : SourceLocation{},
        State->Active ? State->Active->ID : State->Program->StoryID,
        Failure.Value));
  } catch (const std::exception &Failure) {
    return State->fail(detail::sourceError(
        CurrentInstruction ? CurrentInstruction->Source : SourceLocation{},
        State->Active ? State->Active->ID : State->Program->StoryID,
        makeError(Failure.what())));
  } catch (...) {
    return State->fail(
        makeError("tengine: story host raised an unknown exception"));
  }
}

Error Interpreter::publish(Event Event) {
  return io::guard([&]() -> Error {
    io::identifier(Event.ID);
    for (const auto &[Key, Value] : Event.Values) {
      io::identifier(Key);
      persistence::detail::validateValue(Value);
    }
    if (State->Current.State == ExecutionState::WaitingForEvent &&
        State->Current.WaitingForEvent == Event.ID) {
      State->Current.WaitingForEvent.clear();
      State->Current.State = ExecutionState::Running;
    }
    return Error::success();
  });
}

Error Interpreter::continueDialogue(PromptID Prompt) {
  if (State->busy())
    return makeError(
        "tengine: dialogue replies must be deferred until callbacks finish");
  auto *const Current =
      std::get_if<DialoguePrompt>(&State->Current.Presentation);
  if (State->Current.State != ExecutionState::Dialogue || !Current ||
      Current->ID != Prompt)
    return makeError("tengine: dialogue reply references a stale prompt");
  State->Current.Presentation = std::monostate{};
  State->Current.State = ExecutionState::Running;
  return Error::success();
}

Error Interpreter::choose(PromptID Prompt, const std::string &OptionID) {
  return io::guard([&]() -> Error {
    if (State->busy())
      return makeError(
          "tengine: choice replies must be deferred until callbacks finish");
    auto *const Current =
        std::get_if<ChoicePrompt>(&State->Current.Presentation);
    if (State->Current.State != ExecutionState::Choice || !Current ||
        Current->ID != Prompt)
      return makeError("tengine: choice reply references a stale prompt");
    const auto Target = State->ChoiceTargets.find(OptionID);
    if (Target == State->ChoiceTargets.end())
      return makeError(
          "tengine: choice reply references an unavailable option");
    const auto NodeID = Target->second;
    const auto Failure = State->requestEntry(NodeID, State->Bank->snapshot());
    if (Failure && State->Active &&
        State->Cursor < State->Active->Instructions.size())
      return State->fail(
          detail::sourceError(State->Active->Instructions[State->Cursor].Source,
                              State->Active->ID, Failure));
    return Failure;
  });
}

const Status &Interpreter::status() const { return State->Current; }
} // namespace tengine::story

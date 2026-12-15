#include "StoryInternal.h"

#include <algorithm>
#include <cmath>
#include <limits>
#include <map>
#include <set>
#include <type_traits>

namespace tengine::story {
namespace io = tengine::detail::binary;

namespace detail {
void validateOperand(const Operand &Operand) {
  if (Operand.valueless_by_exception())
    io::fail("story operand has no active type");
  if (const auto *const Literal = std::get_if<persistence::Value>(&Operand))
    persistence::detail::validateValue(*Literal);
  else
    io::identifier(std::get<BankReference>(Operand).Key);
}

void validateCondition(const Condition &Condition) {
  validateOperand(Condition.Left);
  validateOperand(Condition.Right);
  if (Condition.Operator != Comparison::Equal &&
      Condition.Operator != Comparison::NotEqual &&
      Condition.Operator != Comparison::Less &&
      Condition.Operator != Comparison::LessEqual &&
      Condition.Operator != Comparison::Greater &&
      Condition.Operator != Comparison::GreaterEqual)
    io::fail("invalid story comparison");
  const auto *const Left = std::get_if<persistence::Value>(&Condition.Left);
  const auto *const Right = std::get_if<persistence::Value>(&Condition.Right);
  if (Left && Right && Left->index() != Right->index())
    io::fail("story comparisons require matching value types");
  if (((Left && std::holds_alternative<bool>(*Left)) ||
       (Right && std::holds_alternative<bool>(*Right))) &&
      Condition.Operator != Comparison::Equal &&
      Condition.Operator != Comparison::NotEqual)
    io::fail("boolean story comparisons support only equality and inequality");
}

void validateManifest(const assets::AssetManifest &Manifest) {
  for (const auto &Request : Manifest.Resources) {
    if (Request.valueless_by_exception())
      io::fail("story resource request has no active type");
    std::visit(
        [](const auto &Value) {
          using T = std::decay_t<decltype(Value)>;
          if constexpr (std::is_same_v<T, assets::DefaultFontRequest>) {
            if (Value.Face != assets::BuiltinFontFace::LexendRegular &&
                Value.Face != assets::BuiltinFontFace::LexendSemibold)
              io::fail("invalid story built-in font face");
          } else {
            if (Value.Path.empty())
              io::fail("story resource needs a logical path");
            const auto Path =
                io::take(assets::vfs::Path::parse(Value.Path.string()));
            if (Path.string() != Value.Path.string())
              io::fail("story resource path must be canonical");
          }
          if constexpr (std::is_same_v<T, assets::TextureRequest>) {
            const auto &S = Value.Options;
            auto Filter = [](assets::TextureFilter F) {
              return F == assets::TextureFilter::Nearest ||
                     F == assets::TextureFilter::Linear;
            };
            auto Wrap = [](assets::TextureWrap W) {
              return W == assets::TextureWrap::Repeat ||
                     W == assets::TextureWrap::ClampToEdge ||
                     W == assets::TextureWrap::MirroredRepeat;
            };
            if (!Filter(S.Minification) || !Filter(S.Magnification) ||
                !Wrap(S.U) || !Wrap(S.V))
              io::fail("invalid story texture sampling options");
          } else if constexpr (std::is_same_v<T, assets::FontRequest> ||
                               std::is_same_v<T, assets::DefaultFontRequest>) {
            io::require(assets::validate(Value.Options));
          } else if constexpr (std::is_same_v<T, assets::ShaderRequest>) {
            if (Value.Stage != assets::ShaderStage::Vertex &&
                Value.Stage != assets::ShaderStage::Fragment)
              io::fail("invalid story shader stage");
          }
        },
        Request);
  }
}

persistence::Value resolve(const Operand &Operand,
                           const persistence::Bank &Bank) {
  validateOperand(Operand);
  if (const auto *const Literal = std::get_if<persistence::Value>(&Operand))
    return *Literal;
  return io::take(Bank.get(std::get<BankReference>(Operand).Key));
}

bool evaluate(const Condition &Condition, const persistence::Bank &Bank) {
  validateCondition(Condition);
  const auto Left = resolve(Condition.Left, Bank);
  const auto Right = resolve(Condition.Right, Bank);
  if (Left.index() != Right.index())
    io::fail("story comparisons require matching value types");
  if (std::holds_alternative<bool>(Left) &&
      Condition.Operator != Comparison::Equal &&
      Condition.Operator != Comparison::NotEqual)
    io::fail("boolean story comparisons support only equality and inequality");
  switch (Condition.Operator) {
  case Comparison::Equal:
    return Left == Right;
  case Comparison::NotEqual:
    return Left != Right;
  case Comparison::Less:
    return Left < Right;
  case Comparison::LessEqual:
    return Left <= Right;
  case Comparison::Greater:
    return Left > Right;
  case Comparison::GreaterEqual:
    return Left >= Right;
  }
  io::fail("invalid story comparison");
  return false;
}

Error sourceError(const SourceLocation &Source, const std::string &NodeID,
                  const Error &Failure) {
  std::string Prefix = Source.Path.empty() ? NodeID : Source.Path;
  if (Source.Line)
    Prefix += ":" + std::to_string(Source.Line);
  if (Source.Column)
    Prefix += ":" + std::to_string(Source.Column);
  return makeError(Prefix + ": " + Failure.toString());
}
} // namespace detail

Expected<const Node *> findNode(const Program &Program,
                                const std::string &NodeID) {
  for (const auto &Node : Program.Nodes)
    if (Node.ID == NodeID)
      return &Node;
  return makeError("tengine: story node does not exist: " + NodeID);
}

Error validate(const Program &Program) {
  return io::guard([&]() -> Error {
    if (Program.FormatVersion != ProgramFormatVersion)
      io::fail("unsupported story program version");
    io::identifier(Program.Content.GameID);
    io::identifier(Program.Content.ContentVersion);
    io::identifier(Program.StoryID);
    io::identifier(Program.StartNodeID);
    if (Program.Nodes.empty())
      io::fail("story program requires nodes");
    std::map<std::string, const Chapter *> Chapters;
    std::map<std::string, const Node *> Nodes;
    for (const auto &Chapter : Program.Chapters) {
      io::identifier(Chapter.ID);
      io::text(Chapter.Title);
      if (!Chapters.emplace(Chapter.ID, &Chapter).second)
        io::fail("duplicate story chapter ID: " + Chapter.ID);
    }
    for (const auto &Node : Program.Nodes) {
      io::identifier(Node.ID);
      if (!Node.ChapterID.empty())
        io::identifier(Node.ChapterID);
      io::identifier(Node.SceneID);
      io::text(Node.DisplayName);
      if (!Nodes.emplace(Node.ID, &Node).second)
        io::fail("duplicate story node ID: " + Node.ID);
      if (!Node.ChapterID.empty() && !Chapters.contains(Node.ChapterID))
        io::fail("story node references an unknown chapter: " + Node.ID);
      if (Node.Instructions.empty() ||
          Node.Instructions.size() > std::numeric_limits<uint32_t>::max())
        io::fail("story node requires instructions within 32-bit bounds");
      detail::validateManifest(Node.Resources);
    }
    if (!Nodes.contains(Program.StartNodeID))
      io::fail("story start node does not exist");

    // Check chapter membership before validating instruction targets.
    std::set<std::string> Membership;
    for (const auto &Chapter : Program.Chapters)
      for (const auto &ID : Chapter.NodeIDs) {
        io::identifier(ID);
        const auto Found = Nodes.find(ID);
        if (Found == Nodes.end() || Found->second->ChapterID != Chapter.ID ||
            !Membership.insert(ID).second)
          io::fail("invalid or duplicate story chapter membership: " + ID);
      }
    const auto AssignedNodes =
        std::count_if(Program.Nodes.begin(), Program.Nodes.end(),
                      [](const Node &Node) { return !Node.ChapterID.empty(); });
    if (Membership.size() != static_cast<size_t>(AssignedNodes))
      io::fail("every assigned story node must appear in its chapter");
    for (const auto &Node : Program.Nodes) {
      auto Target = [&](const std::string &ID) {
        io::identifier(ID);
        if (!Nodes.contains(ID))
          io::fail("unknown story target node: " + ID);
      };
      auto Jump = [&](uint32_t Index) {
        if (Index >= Node.Instructions.size())
          io::fail("story instruction target exceeds node bounds");
      };
      for (size_t Index = 0; Index < Node.Instructions.size(); ++Index) {
        const auto &Instruction = Node.Instructions[Index];
        try {
          io::text(Instruction.Source.Path);
          if (Instruction.Operation.valueless_by_exception())
            io::fail("story instruction has no active operation");
          bool FallsThrough = true;
          std::visit(
              [&](const auto &Op) {
                using T = std::decay_t<decltype(Op)>;
                if constexpr (std::is_same_v<T, Say>) {
                  io::text(Op.Speaker);
                  io::text(Op.Text);
                } else if constexpr (std::is_same_v<T, Choose>) {
                  io::text(Op.Speaker);
                  io::text(Op.Text);
                  if (Op.Options.empty())
                    io::fail("story choice requires options");
                  std::set<std::string> IDs;
                  for (const auto &Option : Op.Options) {
                    io::identifier(Option.ID);
                    io::text(Option.Text);
                    if (!IDs.insert(Option.ID).second)
                      io::fail("duplicate story choice option");
                    Target(Option.TargetNodeID);
                    if (Option.AvailableWhen)
                      detail::validateCondition(*Option.AvailableWhen);
                  }
                  FallsThrough = false;
                } else if constexpr (std::is_same_v<T, Set>) {
                  io::identifier(Op.Key);
                  detail::validateOperand(Op.Value);
                } else if constexpr (std::is_same_v<T, Add>) {
                  io::identifier(Op.Key);
                  detail::validateOperand(Op.Amount);
                  if (const auto Literal =
                          std::get_if<persistence::Value>(&Op.Amount))
                    if (Literal->index() != 1 && Literal->index() != 2)
                      io::fail("story addition requires a numeric operand");
                } else if constexpr (std::is_same_v<T, Branch>) {
                  detail::validateCondition(Op.Test);
                  Jump(Op.IfTrue);
                  Jump(Op.IfFalse);
                  FallsThrough = false;
                } else if constexpr (std::is_same_v<T, story::Jump>) {
                  Jump(Op.Instruction);
                  FallsThrough = false;
                } else if constexpr (std::is_same_v<T, WaitEvent>) {
                  io::identifier(Op.EventID);
                } else if constexpr (std::is_same_v<T, Emit>) {
                  io::identifier(Op.ActionID);
                  for (const auto &[Key, Operand] : Op.Arguments) {
                    io::identifier(Key);
                    detail::validateOperand(Operand);
                  }
                } else if constexpr (std::is_same_v<T, GoTo>) {
                  Target(Op.NodeID);
                  FallsThrough = false;
                } else {
                  FallsThrough = false;
                }
              },
              Instruction.Operation);
          if (FallsThrough && Index + 1 == Node.Instructions.size())
            io::fail(
                "story node requires explicit completion, transfer or jump");
        } catch (const io::Failure &Failure) {
          return detail::sourceError(Instruction.Source, Node.ID,
                                     Failure.Value);
        }
      }
    }
    return Error::success();
  });
}
} // namespace tengine::story

#include "StoryInternal.h"

#include <type_traits>

namespace tengine::story {
namespace io = tengine::detail::binary;

static void writeOperand(io::Writer &Output, const Operand &Value) {
  Output.scalar(static_cast<uint32_t>(Value.index()));
  if (const auto *const Literal = std::get_if<persistence::Value>(&Value))
    persistence::detail::writeValue(Output, *Literal);
  else
    Output.string(std::get<BankReference>(Value).Key);
}

static Operand readOperand(io::Reader &Input) {
  switch (Input.scalar<uint32_t>()) {
  case 0:
    return persistence::detail::readValue(Input);
  case 1:
    return BankReference{Input.string()};
  default:
    io::fail("invalid story operand tag");
  }
  return persistence::Value{false};
}

static void writeCondition(io::Writer &Output, const Condition &Value) {
  writeOperand(Output, Value.Left);
  Output.scalar(Value.Operator);
  writeOperand(Output, Value.Right);
}

static Condition readCondition(io::Reader &Input) {
  Condition Value;
  Value.Left = readOperand(Input);
  Value.Operator = Input.scalar<Comparison>();
  Value.Right = readOperand(Input);
  return Value;
}

static void writeFont(io::Writer &Output, const assets::FontOptions &Value) {
  Output.scalar(Value.RasterSize);
  Output.scalar(Value.Smooth);
}

static assets::FontOptions readFont(io::Reader &Input) {
  return {Input.scalar<float>(), Input.scalar<bool>()};
}

static assets::vfs::Path readPath(io::Reader &Input) {
  const auto Text = Input.string();
  auto Path = io::take(assets::vfs::Path::parse(Text));
  if (Path.string() != Text)
    io::fail("noncanonical story resource path");
  return Path;
}

static void writeManifest(io::Writer &Output,
                          const assets::AssetManifest &Manifest) {
  Output.sequence(Manifest.Resources, [&](const auto &Request) {
    Output.scalar(static_cast<uint32_t>(Request.index()));
    std::visit(
        [&](const auto &Value) {
          using T = std::decay_t<decltype(Value)>;
          if constexpr (std::is_same_v<T, assets::DefaultFontRequest>)
            Output.scalar(Value.Face);
          else
            Output.string(Value.Path.string());
          if constexpr (std::is_same_v<T, assets::TextureRequest>) {
            Output.scalar(Value.Options.Minification);
            Output.scalar(Value.Options.Magnification);
            Output.scalar(Value.Options.U);
            Output.scalar(Value.Options.V);
          } else if constexpr (std::is_same_v<T, assets::FontRequest> ||
                               std::is_same_v<T, assets::DefaultFontRequest>) {
            writeFont(Output, Value.Options);
          } else if constexpr (std::is_same_v<T, assets::ShaderRequest>) {
            Output.scalar(Value.Stage);
          }
        },
        Request);
  });
}

static assets::AssetManifest readManifest(io::Reader &Input) {
  assets::AssetManifest Result;
  Result.Resources =
      Input.sequence<assets::AssetRequest>(8, [&]() -> assets::AssetRequest {
        switch (Input.scalar<uint32_t>()) {
        case 0:
          return assets::ImageRequest{readPath(Input)};
        case 1:
          return assets::ModelRequest{readPath(Input)};
        case 2: {
          assets::TextureRequest Value;
          Value.Path = readPath(Input);
          Value.Options.Minification = Input.scalar<assets::TextureFilter>();
          Value.Options.Magnification = Input.scalar<assets::TextureFilter>();
          Value.Options.U = Input.scalar<assets::TextureWrap>();
          Value.Options.V = Input.scalar<assets::TextureWrap>();
          return Value;
        }
        case 3:
          return assets::FontRequest{readPath(Input), readFont(Input)};
        case 4:
          return assets::DefaultFontRequest{
              Input.scalar<assets::BuiltinFontFace>(), readFont(Input)};
        case 5:
          return assets::AudioRequest{readPath(Input)};
        case 7:
          return assets::SpriteRequest{readPath(Input)};
        case 6:
          return assets::ShaderRequest{readPath(Input),
                                       Input.scalar<assets::ShaderStage>()};
        default:
          io::fail("invalid story resource request tag");
        }
        return assets::ImageRequest{};
      });
  return Result;
}

static void writeOperation(io::Writer &Output, const Operation &Operation) {
  Output.scalar(static_cast<uint32_t>(Operation.index()));
  std::visit(
      [&](const auto &Op) {
        using T = std::decay_t<decltype(Op)>;
        if constexpr (std::is_same_v<T, Say>) {
          Output.string(Op.Speaker);
          Output.string(Op.Text);
        } else if constexpr (std::is_same_v<T, Choose>) {
          Output.string(Op.Speaker);
          Output.string(Op.Text);
          Output.sequence(Op.Options, [&](const ChoiceOption &Option) {
            Output.string(Option.ID);
            Output.string(Option.Text);
            Output.string(Option.TargetNodeID);
            Output.scalar(Option.AvailableWhen.has_value());
            if (Option.AvailableWhen)
              writeCondition(Output, *Option.AvailableWhen);
          });
        } else if constexpr (std::is_same_v<T, Set>) {
          Output.string(Op.Key);
          writeOperand(Output, Op.Value);
        } else if constexpr (std::is_same_v<T, Add>) {
          Output.string(Op.Key);
          writeOperand(Output, Op.Amount);
        } else if constexpr (std::is_same_v<T, Branch>) {
          writeCondition(Output, Op.Test);
          Output.scalar(Op.IfTrue);
          Output.scalar(Op.IfFalse);
        } else if constexpr (std::is_same_v<T, Jump>) {
          Output.scalar(Op.Instruction);
        } else if constexpr (std::is_same_v<T, WaitEvent>) {
          Output.string(Op.EventID);
        } else if constexpr (std::is_same_v<T, Emit>) {
          Output.string(Op.ActionID);
          Output.count(Op.Arguments.size());
          for (const auto &[Key, Value] : Op.Arguments) {
            Output.string(Key);
            writeOperand(Output, Value);
          }
        } else if constexpr (std::is_same_v<T, GoTo>) {
          Output.string(Op.NodeID);
        }
      },
      Operation);
}

static Operation readOperation(io::Reader &Input) {
  switch (Input.scalar<uint32_t>()) {
  case 0:
    return Say{Input.string(), Input.string()};
  case 1: {
    Choose Value;
    Value.Speaker = Input.string();
    Value.Text = Input.string();
    Value.Options = Input.sequence<ChoiceOption>(13, [&] {
      ChoiceOption Option;
      Option.ID = Input.string();
      Option.Text = Input.string();
      Option.TargetNodeID = Input.string();
      if (Input.scalar<bool>())
        Option.AvailableWhen = readCondition(Input);
      return Option;
    });
    return Value;
  }
  case 2:
    return Set{Input.string(), readOperand(Input)};
  case 3:
    return Add{Input.string(), readOperand(Input)};
  case 4: {
    Branch Value;
    Value.Test = readCondition(Input);
    Value.IfTrue = Input.scalar<uint32_t>();
    Value.IfFalse = Input.scalar<uint32_t>();
    return Value;
  }
  case 5:
    return Jump{Input.scalar<uint32_t>()};
  case 6:
    return WaitEvent{Input.string()};
  case 7: {
    Emit Value;
    Value.ActionID = Input.string();
    const auto Count = Input.count(9);
    for (size_t I = 0; I < Count; ++I) {
      auto Key = Input.string();
      auto Operand = readOperand(Input);
      if (!Value.Arguments.emplace(std::move(Key), std::move(Operand)).second)
        io::fail("duplicate story action argument");
    }
    return Value;
  }
  case 8:
    return GoTo{Input.string()};
  case 9:
    return Complete{};
  default:
    io::fail("invalid story operation tag");
  }
  return Complete{};
}

static void writeProgram(io::Writer &Output, const Program &Program) {
  persistence::detail::writeContent(Output, Program.Content);
  Output.string(Program.StoryID);
  Output.string(Program.StartNodeID);
  Output.sequence(Program.Chapters, [&](const Chapter &Chapter) {
    Output.string(Chapter.ID);
    Output.string(Chapter.Title);
    Output.sequence(Chapter.NodeIDs,
                    [&](const auto &ID) { Output.string(ID); });
  });
  Output.sequence(Program.Nodes, [&](const Node &Node) {
    Output.string(Node.ID);
    Output.string(Node.DisplayName);
    Output.string(Node.ChapterID);
    Output.string(Node.SceneID);
    writeManifest(Output, Node.Resources);
    Output.sequence(Node.Instructions, [&](const Instruction &Instruction) {
      writeOperation(Output, Instruction.Operation);
      Output.string(Instruction.Source.Path);
      Output.scalar(Instruction.Source.Line);
      Output.scalar(Instruction.Source.Column);
    });
  });
}

static Program readProgram(io::Reader &Input) {
  Program Program;
  Program.Content = persistence::detail::readContent(Input);
  Program.StoryID = Input.string();
  Program.StartNodeID = Input.string();
  Program.Chapters = Input.sequence<Chapter>(12, [&] {
    Chapter Value;
    Value.ID = Input.string();
    Value.Title = Input.string();
    Value.NodeIDs =
        Input.sequence<std::string>(4, [&] { return Input.string(); });
    return Value;
  });
  Program.Nodes = Input.sequence<Node>(24, [&] {
    Node Value;
    Value.ID = Input.string();
    Value.DisplayName = Input.string();
    Value.ChapterID = Input.string();
    Value.SceneID = Input.string();
    Value.Resources = readManifest(Input);
    Value.Instructions = Input.sequence<Instruction>(16, [&] {
      Instruction Value;
      Value.Operation = readOperation(Input);
      Value.Source.Path = Input.string();
      Value.Source.Line = Input.scalar<uint32_t>();
      Value.Source.Column = Input.scalar<uint32_t>();
      return Value;
    });
    return Value;
  });
  return Program;
}

Expected<std::vector<std::byte>> encodeProgram(const Program &Program) {
  return io::guard([&]() -> Expected<std::vector<std::byte>> {
    io::require(validate(Program));
    io::Writer Output(detail::ProgramLimit - io::HeaderSize);
    writeProgram(Output, Program);
    return io::packet(detail::ProgramMagic, ProgramFormatVersion, Output,
                      detail::ProgramLimit);
  });
}

Expected<Program> decodeProgram(std::span<const std::byte> Bytes) {
  return io::guard([&]() -> Expected<Program> {
    const auto Packet =
        io::unpack(Bytes, detail::ProgramMagic, detail::ProgramLimit);
    if (Packet.Version != ProgramFormatVersion)
      io::fail("unsupported story program version");
    io::Reader Input(Packet.Payload);

    // Decode the complete payload, then validate its cross-references.
    auto Program = readProgram(Input);
    Input.finish();
    io::require(validate(Program));
    return Program;
  });
}

Expected<Program> loadProgram(const assets::vfs::FileSystem &Content,
                              const assets::vfs::Path &Path) {
  return io::guard([&]() -> Expected<Program> {
    auto File = io::take(Content.open(Path));
    if (File.size() > detail::ProgramLimit)
      io::fail("story program exceeds the 256 MiB size limit");
    const auto Bytes = io::take(File.readRange(0, File.size()));
    return decodeProgram(Bytes);
  });
}
} // namespace tengine::story

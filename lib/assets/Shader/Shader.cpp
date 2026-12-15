#include "tengine/Assets/Shader/Shader.h"

#include <string>

namespace tengine::assets {
Error validate(const ShaderData &Shader) {
  const auto &Words = Shader.Spirv;
  if ((Shader.Stage != ShaderStage::Vertex &&
       Shader.Stage != ShaderStage::Fragment) ||
      Words.size() < 5 || Words[0] != 0x07230203 || Words[1] < 0x00010000 ||
      Words[1] > 0x00010600 || (Words[1] & 0xff0000ff) != 0 || Words[3] == 0 ||
      Words[4] != 0)
    return makeError("tengine: invalid SPIR-V header or shader stage");

  // Walk instruction boundaries and require a main entry matching the stage.
  bool HasEntry = false;
  size_t Cursor = 5;
  while (Cursor < Words.size()) {
    const size_t Count = Words[Cursor] >> 16;
    const uint32_t Opcode = Words[Cursor] & 0xffff;
    if (!Count || Count > Words.size() - Cursor)
      return makeError("tengine: invalid SPIR-V instruction bounds");
    if (Opcode == 15) {
      if (Count < 4 || Words[Cursor + 2] == 0 || Words[Cursor + 2] >= Words[3])
        return makeError("tengine: invalid SPIR-V entry point");
      std::string Name;
      bool Terminated = false;
      for (size_t I = 3; I < Count && !Terminated; ++I)
        for (unsigned Byte = 0; Byte < 4; ++Byte) {
          const char Character =
              static_cast<char>((Words[Cursor + I] >> (Byte * 8)) & 0xff);
          if (!Character) {
            Terminated = true;
            break;
          }
          Name += Character;
        }
      if (!Terminated)
        return makeError("tengine: unterminated SPIR-V entry point name");
      const uint32_t Model = Shader.Stage == ShaderStage::Vertex ? 0 : 4;
      HasEntry |= Name == "main" && Words[Cursor + 1] == Model;
    }
    Cursor += Count;
  }
  if (!HasEntry)
    return makeError(
        "tengine: SPIR-V needs a main entry point matching its stage");
  return Error::success();
}

Expected<ShaderData> loadShader(const vfs::FileSystem &Content,
                                const vfs::Path &Path, ShaderStage Stage) {
  auto Bytes = Content.read(Path);
  if (!Bytes)
    return Bytes.takeError();
  if (Bytes->size() < 20 || Bytes->size() % 4)
    return makeError("tengine: SPIR-V file size must contain complete words");
  ShaderData Result;
  Result.Stage = Stage;
  Result.Spirv.resize(Bytes->size() / 4);
  for (size_t I = 0; I < Result.Spirv.size(); ++I) {
    uint32_t Word = 0;
    for (unsigned J = 0; J < 4; ++J)
      Word |= uint32_t(std::to_integer<uint8_t>((*Bytes)[I * 4 + J]))
              << (J * 8);
    Result.Spirv[I] = Word;
  }

  // Swap every word when the file uses the opposite byte order.
  if (Result.Spirv[0] == 0x03022307)
    for (auto &Word : Result.Spirv)
      Word = (Word >> 24) | ((Word >> 8) & 0x0000ff00) |
             ((Word << 8) & 0x00ff0000) | (Word << 24);
  if (auto Failure = validate(Result))
    return Failure;
  return Result;
}
} // namespace tengine::assets

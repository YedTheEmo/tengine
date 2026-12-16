#include "tengine/Renderer/ShaderInterface.h"

#include "spirv_reflect.h"

#include <array>
#include <cstring>
#include <limits>
#include <map>

namespace tengine::renderer {

namespace {
struct Reflection {
  SpvReflectShaderModule Module{};
  bool Valid = false;

  ~Reflection() {
    if (Valid)
      spvReflectDestroyShaderModule(&Module);
  }

  Error create(const assets::ShaderData &Shader) {
    if (auto Failure = assets::validate(Shader))
      return Failure;
    Valid = spvReflectCreateShaderModule(Shader.Spirv.size() * sizeof(uint32_t),
                                         Shader.Spirv.data(),
                                         &Module) == SPV_REFLECT_RESULT_SUCCESS;
    if (!Valid || Module.entry_point_count != 1 ||
        std::strcmp(Module.entry_point_name, "main") != 0)
      return makeError(
          "tengine: quad reflection requires one main entry point");
    return Error::success();
  }
};
} // namespace

static bool builtin(const SpvReflectInterfaceVariable &Value) {
  return (Value.decoration_flags & SPV_REFLECT_DECORATION_BUILT_IN) != 0;
}

static bool usesFirstComponent(const SpvReflectInterfaceVariable &Variable) {
  return Variable.component == 0 ||
         Variable.component == std::numeric_limits<uint32_t>::max();
}

static Error checkEnvironmentBlock(const SpvReflectBlockVariable &Block) {
  constexpr std::array<uint32_t, 5> Offsets{0, 8, 12, 16, 24};
  constexpr std::array<uint32_t, 5> Sizes{8, 4, 4, 8, 8};
  if (Block.member_count != 5 || Block.size > 32 || Block.padded_size != 32)
    return makeError(
        "tengine: environment block requires its fixed 32-byte layout");
  for (size_t J = 0; J < Offsets.size(); ++J) {
    const auto &M = Block.members[J];
    const auto Type = M.type_description ? M.type_description->type_flags : 0;
    if (M.offset != Offsets[J] || M.size != Sizes[J] || M.member_count ||
        M.array.dims_count || M.numeric.scalar.width != 32 ||
        (J == 2 ? !(Type & SPV_REFLECT_TYPE_FLAG_INT) ||
                      M.numeric.scalar.signedness
                : !(Type & SPV_REFLECT_TYPE_FLAG_FLOAT)) ||
        M.numeric.vector.component_count != (J == 0 || J >= 3 ? 2u : 0u))
      return makeError("tengine: incompatible environment block member");
  }
  return Error::success();
}

static Error resources(const SpvReflectShaderModule &Module, bool Sky) {
  if (Module.push_constant_block_count || Module.spec_constant_count)
    return makeError("tengine: custom shaders cannot declare push or "
                     "specialization constants");
  for (uint32_t I = 0; I < Module.descriptor_binding_count; ++I) {
    const auto &Descriptor = Module.descriptor_bindings[I];
    if (Descriptor.count != 1 || Descriptor.array.dims_count)
      return makeError("tengine: custom shader descriptors cannot be arrays");
    if (Sky && Descriptor.set == 0 && Descriptor.binding == 0 &&
        Descriptor.descriptor_type ==
            SPV_REFLECT_DESCRIPTOR_TYPE_UNIFORM_BUFFER)
      continue;
    if (Descriptor.set == 0 && Descriptor.binding == (Sky ? 1u : 0u) &&
        Descriptor.descriptor_type ==
            SPV_REFLECT_DESCRIPTOR_TYPE_UNIFORM_BUFFER) {
      if (auto Failure = checkEnvironmentBlock(Descriptor.block))
        return Failure;
      continue;
    }
    if (Descriptor.set == 1 && Descriptor.binding == 0 &&
        Descriptor.descriptor_type ==
            SPV_REFLECT_DESCRIPTOR_TYPE_SAMPLED_IMAGE &&
        Descriptor.image.dim == SpvDim2D && !Descriptor.image.arrayed &&
        !Descriptor.image.ms && Descriptor.image.sampled == 1)
      continue;
    if (Descriptor.set == 1 && Descriptor.binding == 1 &&
        Descriptor.descriptor_type == SPV_REFLECT_DESCRIPTOR_TYPE_SAMPLER)
      continue;
    return makeError(
        "tengine: custom shader declares an unsupported descriptor");
  }
  return Error::success();
}

ProgramInterface defaultQuadInterface() {
  return {32, {{0, 0, 8}, {1, 8, 8}, {2, 16, 16}}, {0, 0, 32}};
}

ProgramInterface defaultSkyInterface() { return {0, {}, {0, 1, 32}}; }

ProgramInterface defaultPostInterface() { return {0, {}, {0, 0, 32}}; }

Error validateInterface(const assets::ShaderData &Vertex,
                        const assets::ShaderData &Fragment,
                        const ProgramInterface &Interface) {
  const bool Sky =
      Interface.VertexStrideBytes == 0 && Interface.Attributes.empty() &&
      Interface.Environment.Set == 0 && Interface.Environment.Binding == 1 &&
      Interface.Environment.SizeBytes == 32;
  const bool Post =
      Interface.VertexStrideBytes == 0 && Interface.Attributes.empty() &&
      Interface.Environment.Set == 0 && Interface.Environment.Binding == 0 &&
      Interface.Environment.SizeBytes == 32;
  if (!Sky && !Post) {
    const auto Default = defaultQuadInterface();
    if (Interface.VertexStrideBytes != 32 || Interface.Environment.Set != 0 ||
        Interface.Environment.Binding != 0 ||
        Interface.Environment.SizeBytes != 32 ||
        Interface.Attributes.size() != 3)
      return makeError(
          "tengine: quad interface must match defaultQuadInterface()");
    std::map<uint32_t, VertexAttribute> Attributes;
    for (const auto &A : Interface.Attributes)
      if (!Attributes.emplace(A.Location, A).second)
        return makeError("tengine: duplicate quad vertex attribute");
    for (const auto &A : Default.Attributes) {
      const auto Found = Attributes.find(A.Location);
      if (Found == Attributes.end() ||
          Found->second.OffsetBytes != A.OffsetBytes ||
          Found->second.SizeBytes != A.SizeBytes)
        return makeError("tengine: incompatible quad vertex attribute");
    }
  }
  if (Vertex.Stage != assets::ShaderStage::Vertex ||
      Fragment.Stage != assets::ShaderStage::Fragment)
    return makeError("tengine: custom program stages are reversed or invalid");

  Reflection VertexReflection;
  Reflection FragmentReflection;
  if (auto Failure = VertexReflection.create(Vertex))
    return Failure;
  if (auto Failure = FragmentReflection.create(Fragment))
    return Failure;
  if (auto Failure = resources(VertexReflection.Module, Sky))
    return Failure;
  if (auto Failure = resources(FragmentReflection.Module, Sky))
    return Failure;
  constexpr std::array<SpvReflectFormat, 3> Formats{
      SPV_REFLECT_FORMAT_R32G32_SFLOAT, SPV_REFLECT_FORMAT_R32G32_SFLOAT,
      SPV_REFLECT_FORMAT_R32G32B32A32_SFLOAT};
  for (uint32_t I = 0; I < VertexReflection.Module.input_variable_count; ++I) {
    const auto &Input = *VertexReflection.Module.input_variables[I];
    if (builtin(Input))
      continue;
    if (Sky || Post || Input.location >= Formats.size() ||
        Input.format != Formats[Input.location] || Input.array.dims_count ||
        Input.member_count || !usesFirstComponent(Input))
      return makeError("tengine: incompatible custom shader vertex input");
  }

  std::map<uint32_t, const SpvReflectInterfaceVariable *> Outputs;
  bool Position = false;
  for (uint32_t I = 0; I < VertexReflection.Module.output_variable_count; ++I) {
    const auto &Output = *VertexReflection.Module.output_variables[I];
    if (builtin(Output))
      Position |= Output.built_in == SpvBuiltInPosition;
    else if (!Outputs.emplace(Output.location, &Output).second)
      return makeError("tengine: duplicate quad vertex output");
  }
  if (!Position)
    return makeError("tengine: quad vertex shader must output position");
  for (uint32_t I = 0; I < FragmentReflection.Module.input_variable_count;
       ++I) {
    const auto &Input = *FragmentReflection.Module.input_variables[I];
    if (builtin(Input))
      continue;
    const auto Found = Outputs.find(Input.location);
    constexpr unsigned Interpolation =
        SPV_REFLECT_DECORATION_FLAT | SPV_REFLECT_DECORATION_NOPERSPECTIVE;
    if (Found == Outputs.end() || Found->second->format != Input.format ||
        Found->second->array.dims_count || Input.array.dims_count ||
        Input.member_count || Found->second->member_count ||
        !usesFirstComponent(Input) || !usesFirstComponent(*Found->second) ||
        ((Found->second->decoration_flags ^ Input.decoration_flags) &
         Interpolation))
      return makeError("tengine: quad shader stage linkage is incompatible");
  }
  unsigned Colors = 0;
  for (uint32_t I = 0; I < FragmentReflection.Module.output_variable_count;
       ++I) {
    const auto &Output = *FragmentReflection.Module.output_variables[I];
    if (builtin(Output) || Output.location != 0 ||
        !usesFirstComponent(Output) ||
        Output.format != SPV_REFLECT_FORMAT_R32G32B32A32_SFLOAT ||
        Output.array.dims_count || Output.member_count)
      return makeError(
          "tengine: quad fragment shader requires one float4 color output");
    ++Colors;
  }
  if (Colors != 1)
    return makeError("tengine: quad fragment shader requires one color output");
  return Error::success();
}
} // namespace tengine::renderer

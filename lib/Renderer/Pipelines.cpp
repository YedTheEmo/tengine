#include "RendererInternal.h"

#include <cstddef>

namespace tengine::renderer::detail {
Pipelines::~Pipelines() {
  clear();
  for (auto *Layout :
       {SurfaceLayout, ShadowLayout, OverlayLayout, CompositeLayout, SkyLayout})
    if (Layout)
      vkDestroyPipelineLayout(GPU.Device, Layout, nullptr);
}

void Pipelines::clear() {
  for (auto &[Key, Pipeline] : Custom)
    vkDestroyPipeline(GPU.Device, Pipeline, nullptr);
  Custom.clear();
  for (auto &[Key, Pipeline] : CustomComposite)
    vkDestroyPipeline(GPU.Device, Pipeline, nullptr);
  CustomComposite.clear();
  for (auto &[Key, Pipeline] : CustomSky)
    vkDestroyPipeline(GPU.Device, Pipeline, nullptr);
  CustomSky.clear();
  for (auto &[Key, Pipeline] : CustomPost)
    vkDestroyPipeline(GPU.Device, Pipeline, nullptr);
  CustomPost.clear();
  for (auto *Pipeline : {Surface, SurfaceBlend, Shadow, Composite, Quad,
                         QuadComposite, Sky, Post})
    if (Pipeline)
      vkDestroyPipeline(GPU.Device, Pipeline, nullptr);
  Post = VK_NULL_HANDLE;
  Sky = VK_NULL_HANDLE;
  QuadComposite = VK_NULL_HANDLE;
  Quad = VK_NULL_HANDLE;
  Composite = VK_NULL_HANDLE;
  Shadow = VK_NULL_HANDLE;
  SurfaceBlend = VK_NULL_HANDLE;
  Surface = VK_NULL_HANDLE;
}

void Pipelines::initialize() {
  const std::array<std::span<const uint32_t>, 12> Words{
      surfaceVertex(),     surfaceFragment(), compositeVertex(),
      compositeFragment(), quadVertex(),      quadFragment(),
      shadowVertex(),      shadowFragment(),  skyVertex(),
      skyFragment(),       postVertex(),      postFragment()};
  for (size_t I = 0; I < Words.size(); ++I) {
    assets::ShaderData Data{I % 2 == 0 ? assets::ShaderStage::Vertex
                                       : assets::ShaderStage::Fragment,
                            {Words[I].begin(), Words[I].end()}};
    require(assets::validate(Data));
    Builtin[I] = GPU.shader(Words[I]);
  }
  require(validateInterface(
      {assets::ShaderStage::Vertex, {Words[4].begin(), Words[4].end()}},
      {assets::ShaderStage::Fragment, {Words[5].begin(), Words[5].end()}},
      defaultQuadInterface()));
  auto Layout = [&](std::span<const VkDescriptorSetLayout> Sets,
                    VkPipelineLayout &Out, bool Push) {
    const VkPushConstantRange Range{VK_SHADER_STAGE_VERTEX_BIT, 0,
                                    sizeof(detail::DrawPushData)};
    VkPipelineLayoutCreateInfo Info{
        VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO};
    Info.setLayoutCount = static_cast<uint32_t>(Sets.size());
    Info.pSetLayouts = Sets.data();
    Info.pushConstantRangeCount = Push ? 1u : 0u;
    Info.pPushConstantRanges = Push ? &Range : nullptr;
    check(vkCreatePipelineLayout(GPU.Device, &Info, nullptr, &Out),
          "vkCreatePipelineLayout");
  };
  const VkDescriptorSetLayout SurfaceSets[]{GPU.SceneLayout, GPU.TextureLayout};
  const VkDescriptorSetLayout ShadowSets[]{GPU.SceneLayout, GPU.TextureLayout};
  const VkDescriptorSetLayout OverlaySets[]{GPU.QuadLayout, GPU.TextureLayout};
  const VkDescriptorSetLayout CompositeSets[]{GPU.SceneLayout,
                                              GPU.CompositeLayout};
  const VkDescriptorSetLayout SkySets[]{GPU.SkySetLayout, GPU.TextureLayout};
  Layout(SurfaceSets, SurfaceLayout, true);
  Layout(ShadowSets, ShadowLayout, true);
  Layout(OverlaySets, OverlayLayout, false);
  Layout(CompositeSets, CompositeLayout, false);
  Layout(SkySets, SkyLayout, false);
  refresh();
}

VkPipeline Pipelines::pipeline(VkShaderModule Vertex, VkShaderModule Fragment,
                               VkPipelineLayout Layout, VkRenderPass Pass,
                               unsigned Kind) {
  std::array<VkPipelineShaderStageCreateInfo, 2> Stages{};
  for (unsigned I = 0; I < 2; ++I) {
    Stages[I].sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO;
    Stages[I].stage =
        I == 0 ? VK_SHADER_STAGE_VERTEX_BIT : VK_SHADER_STAGE_FRAGMENT_BIT;
    Stages[I].module = I == 0 ? Vertex : Fragment;
    Stages[I].pName = "main";
  }
  VkVertexInputBindingDescription Binding{0, 32, VK_VERTEX_INPUT_RATE_VERTEX};
  const std::array<VkVertexInputAttributeDescription, 3> WorldAttributes{
      {{0, 0, VK_FORMAT_R32G32B32_SFLOAT, offsetof(assets::Vertex, Position)},
       {1, 0, VK_FORMAT_R32G32_SFLOAT, offsetof(assets::Vertex, UV)},
       {2, 0, VK_FORMAT_R32G32B32_SFLOAT, offsetof(assets::Vertex, Normal)}}};
  const std::array<VkVertexInputAttributeDescription, 3> QuadAttributes{
      {{0, 0, VK_FORMAT_R32G32_SFLOAT, 0},
       {1, 0, VK_FORMAT_R32G32_SFLOAT, 8},
       {2, 0, VK_FORMAT_R32G32B32A32_SFLOAT, 16}}};
  VkPipelineVertexInputStateCreateInfo Input{
      VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO};
  if (Kind != 1) {
    Input.vertexBindingDescriptionCount = 1;
    Input.pVertexBindingDescriptions = &Binding;
    Input.vertexAttributeDescriptionCount = 3;
    Input.pVertexAttributeDescriptions = (Kind == 0 || Kind == 3)
                                             ? WorldAttributes.data()
                                             : QuadAttributes.data();
  }
  VkPipelineInputAssemblyStateCreateInfo Assembly{
      VK_STRUCTURE_TYPE_PIPELINE_INPUT_ASSEMBLY_STATE_CREATE_INFO};
  Assembly.topology = VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST;
  VkPipelineViewportStateCreateInfo Viewport{
      VK_STRUCTURE_TYPE_PIPELINE_VIEWPORT_STATE_CREATE_INFO};
  Viewport.viewportCount = Viewport.scissorCount = 1;
  VkPipelineRasterizationStateCreateInfo Raster{
      VK_STRUCTURE_TYPE_PIPELINE_RASTERIZATION_STATE_CREATE_INFO};
  Raster.polygonMode = VK_POLYGON_MODE_FILL;
  Raster.cullMode = VK_CULL_MODE_NONE;
  Raster.frontFace = VK_FRONT_FACE_COUNTER_CLOCKWISE;
  Raster.lineWidth = 1;
  VkPipelineMultisampleStateCreateInfo Samples{
      VK_STRUCTURE_TYPE_PIPELINE_MULTISAMPLE_STATE_CREATE_INFO};
  Samples.rasterizationSamples = VK_SAMPLE_COUNT_1_BIT;
  VkPipelineDepthStencilStateCreateInfo Depth{
      VK_STRUCTURE_TYPE_PIPELINE_DEPTH_STENCIL_STATE_CREATE_INFO};
  Depth.depthTestEnable = (Kind == 0 || Kind == 3 || Kind == 4);
  Depth.depthWriteEnable = (Kind == 0 || Kind == 3);
  Depth.depthCompareOp = VK_COMPARE_OP_LESS_OR_EQUAL;
  std::array<VkPipelineColorBlendAttachmentState, 3> Attachments{};
  for (auto &Attachment : Attachments)
    Attachment.colorWriteMask =
        VK_COLOR_COMPONENT_R_BIT | VK_COLOR_COMPONENT_G_BIT |
        VK_COLOR_COMPONENT_B_BIT | VK_COLOR_COMPONENT_A_BIT;
  if (Kind == 2 || Kind == 4) {
    auto &A = Attachments[0];
    A.blendEnable = VK_TRUE;
    A.srcColorBlendFactor = VK_BLEND_FACTOR_SRC_ALPHA;
    A.dstColorBlendFactor = VK_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA;
    A.colorBlendOp = VK_BLEND_OP_ADD;
    A.srcAlphaBlendFactor = VK_BLEND_FACTOR_ONE;
    A.dstAlphaBlendFactor = VK_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA;
    A.alphaBlendOp = VK_BLEND_OP_ADD;
  }
  if (Kind == 4) {
    Attachments[1].colorWriteMask = 0;
    Attachments[2].colorWriteMask = 0;
  }
  VkPipelineColorBlendStateCreateInfo Blend{
      VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO};
  Blend.attachmentCount = (Kind == 0 || Kind == 4) ? 3u : (Kind == 3 ? 0u : 1u);
  Blend.pAttachments = Attachments.data();
  const VkDynamicState States[]{VK_DYNAMIC_STATE_VIEWPORT,
                                VK_DYNAMIC_STATE_SCISSOR};
  VkPipelineDynamicStateCreateInfo Dynamic{
      VK_STRUCTURE_TYPE_PIPELINE_DYNAMIC_STATE_CREATE_INFO};
  Dynamic.dynamicStateCount = 2;
  Dynamic.pDynamicStates = States;
  VkGraphicsPipelineCreateInfo Info{
      VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO};
  Info.stageCount = 2;
  Info.pStages = Stages.data();
  Info.pVertexInputState = &Input;
  Info.pInputAssemblyState = &Assembly;
  Info.pViewportState = &Viewport;
  Info.pRasterizationState = &Raster;
  Info.pMultisampleState = &Samples;
  Info.pDepthStencilState = &Depth;
  Info.pColorBlendState = &Blend;
  Info.pDynamicState = &Dynamic;
  Info.layout = Layout;
  Info.renderPass = Pass;
  VkPipeline Out = VK_NULL_HANDLE;
  const auto Result = vkCreateGraphicsPipelines(GPU.Device, VK_NULL_HANDLE, 1,
                                                &Info, nullptr, &Out);
  if (Result != VK_SUCCESS) {
    if (Out)
      vkDestroyPipeline(GPU.Device, Out, nullptr);
    check(Result, "vkCreateGraphicsPipelines");
  }
  return Out;
}

void Pipelines::refresh() {
  if (!GPU.OutputPass || Generation == GPU.Generation)
    return;

  // Rebuild pipelines when the swapchain render pass changes.
  GPU.idle();
  clear();
  Surface = pipeline(Builtin[0]->Module, Builtin[1]->Module, SurfaceLayout,
                     GPU.CelPass, 0);
  SurfaceBlend = pipeline(Builtin[0]->Module, Builtin[1]->Module, SurfaceLayout,
                          GPU.CelPass, 4);
  Shadow = pipeline(Builtin[6]->Module, Builtin[7]->Module, ShadowLayout,
                    GPU.ShadowPass, 3);
  Composite = pipeline(Builtin[2]->Module, Builtin[3]->Module, CompositeLayout,
                       GPU.CompositePass, 1);
  Quad = pipeline(Builtin[4]->Module, Builtin[5]->Module, OverlayLayout,
                  GPU.OutputPass, 2);
  QuadComposite = pipeline(Builtin[4]->Module, Builtin[5]->Module,
                           OverlayLayout, GPU.CompositePass, 2);
  Sky = pipeline(Builtin[8]->Module, Builtin[9]->Module, SkyLayout,
                 GPU.CompositePass, 1);
  Post = pipeline(Builtin[10]->Module, Builtin[11]->Module, OverlayLayout,
                  GPU.OutputPass, 1);
  Generation = GPU.Generation;
}

VkPipeline Pipelines::program(const ShaderProgram &Program, bool Composite) {
  auto &Vertex = Assets.shader(Program.Vertex);
  auto &Fragment = Assets.shader(Program.Fragment);

  // Cache custom pipelines by both shader identities.
  const ProgramKey Key{AssetAccess::identity(Program.Vertex),
                       AssetAccess::identity(Program.Fragment)};
  auto &Cache = Composite ? CustomComposite : Custom;
  if (const auto Found = Cache.find(Key); Found != Cache.end())
    return Found->second;
  const auto VertexShader = take(Assets.Assets.shader(Program.Vertex));
  const auto FragmentShader = take(Assets.Assets.shader(Program.Fragment));
  require(validateInterface(*VertexShader, *FragmentShader,
                            defaultQuadInterface()));
  auto *const Value =
      pipeline(Vertex.Module, Fragment.Module, OverlayLayout,
               Composite ? GPU.CompositePass : GPU.OutputPass, 2);
  try {
    Cache.emplace(Key, Value);
  } catch (...) {
    vkDestroyPipeline(GPU.Device, Value, nullptr);
    throw;
  }
  return Value;
}

VkPipeline Pipelines::skyProgram(const ShaderProgram &Program) {
  auto &Vertex = Assets.shader(Program.Vertex);
  auto &Fragment = Assets.shader(Program.Fragment);
  const ProgramKey Key{AssetAccess::identity(Program.Vertex),
                       AssetAccess::identity(Program.Fragment)};
  if (const auto Found = CustomSky.find(Key); Found != CustomSky.end())
    return Found->second;
  const auto VertexShader = take(Assets.Assets.shader(Program.Vertex));
  const auto FragmentShader = take(Assets.Assets.shader(Program.Fragment));
  require(
      validateInterface(*VertexShader, *FragmentShader, defaultSkyInterface()));
  auto *const Value =
      pipeline(Vertex.Module, Fragment.Module, SkyLayout, GPU.CompositePass, 1);
  try {
    CustomSky.emplace(Key, Value);
  } catch (...) {
    vkDestroyPipeline(GPU.Device, Value, nullptr);
    throw;
  }
  return Value;
}

VkPipeline Pipelines::postProgram(const ShaderProgram &Program) {
  auto &Vertex = Assets.shader(Program.Vertex);
  auto &Fragment = Assets.shader(Program.Fragment);
  const ProgramKey Key{AssetAccess::identity(Program.Vertex),
                       AssetAccess::identity(Program.Fragment)};
  if (const auto Found = CustomPost.find(Key); Found != CustomPost.end())
    return Found->second;
  const auto VertexShader = take(Assets.Assets.shader(Program.Vertex));
  const auto FragmentShader = take(Assets.Assets.shader(Program.Fragment));
  require(validateInterface(*VertexShader, *FragmentShader,
                            defaultPostInterface()));
  auto *const Value = pipeline(Vertex.Module, Fragment.Module, OverlayLayout,
                               GPU.OutputPass, 1);
  try {
    CustomPost.emplace(Key, Value);
  } catch (...) {
    vkDestroyPipeline(GPU.Device, Value, nullptr);
    throw;
  }
  return Value;
}

void Pipelines::release(assets::ScopeID Scope) {
  auto Prune = [&](std::map<ProgramKey, VkPipeline> &Cache) {
    for (auto PipelineEntry = Cache.begin(); PipelineEntry != Cache.end();) {
      if (PipelineEntry->first[0][1] == Scope.Value ||
          PipelineEntry->first[1][1] == Scope.Value) {
        vkDestroyPipeline(GPU.Device, PipelineEntry->second, nullptr);
        PipelineEntry = Cache.erase(PipelineEntry);
      } else {
        ++PipelineEntry;
      }
    }
  };
  Prune(Custom);
  Prune(CustomComposite);
  Prune(CustomSky);
  Prune(CustomPost);
}
} // namespace tengine::renderer::detail

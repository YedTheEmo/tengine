#include "PlatformAccess.h"
#include "RendererInternal.h"

#include <SDL3/SDL.h>
#include <SDL3/SDL_vulkan.h>

#include <algorithm>
#include <cstring>
#include <iostream>
#include <limits>
#include <set>

namespace tengine::renderer::detail {

VKAPI_ATTR static VkBool32 VKAPI_CALL debugMessage(
    VkDebugUtilsMessageSeverityFlagBitsEXT, VkDebugUtilsMessageTypeFlagsEXT,
    const VkDebugUtilsMessengerCallbackDataEXT *Data, void *) {
  std::cerr << "tengine: Vulkan: "
            << (Data && Data->pMessage ? Data->pMessage : "") << '\n';
  return VK_FALSE;
}

static bool formatSupports(VkPhysicalDevice Device, VkFormat Format,
                           VkFormatFeatureFlags Features) {
  VkFormatProperties Properties{};
  vkGetPhysicalDeviceFormatProperties(Device, Format, &Properties);
  return (Properties.optimalTilingFeatures & Features) == Features;
}

Backend::~Backend() {
  if (Device)
    vkDeviceWaitIdle(Device);
  destroySwapchain();
  if (Device) {
    for (auto &Slot : Slots) {
      Slot.GlobalBuffer.reset();
      Slot.Records.reset();
      Slot.PointLightBuffer.reset();
      Slot.SpotLightBuffer.reset();
      Slot.LocalShadowBuffer.reset();
      Slot.EnvironmentBuffer.reset();
      Slot.QuadVertices.reset();
      if (Slot.ShadowFramebuffer)
        vkDestroyFramebuffer(Device, Slot.ShadowFramebuffer, nullptr);
      Slot.ShadowFramebuffer = VK_NULL_HANDLE;
      Slot.ShadowImage.reset();
      if (Slot.LocalShadowFramebuffer)
        vkDestroyFramebuffer(Device, Slot.LocalShadowFramebuffer, nullptr);
      Slot.LocalShadowFramebuffer = VK_NULL_HANDLE;
      Slot.LocalShadowImage.reset();
      if (Slot.Descriptors)
        vkDestroyDescriptorPool(Device, Slot.Descriptors, nullptr);
      if (Slot.Fence)
        vkDestroyFence(Device, Slot.Fence, nullptr);
      if (Slot.Acquired)
        vkDestroySemaphore(Device, Slot.Acquired, nullptr);
      if (Slot.Pool)
        vkDestroyCommandPool(Device, Slot.Pool, nullptr);
    }
    if (ShadowSampler)
      vkDestroySampler(Device, ShadowSampler, nullptr);
    ShadowSampler = VK_NULL_HANDLE;
    if (PostSampler)
      vkDestroySampler(Device, PostSampler, nullptr);
    PostSampler = VK_NULL_HANDLE;
    for (auto *Layout : {SceneLayout, QuadLayout, TextureLayout,
                         CompositeLayout, SkySetLayout})
      if (Layout)
        vkDestroyDescriptorSetLayout(Device, Layout, nullptr);
    if (OutputPass)
      vkDestroyRenderPass(Device, OutputPass, nullptr);
    if (CompositePass)
      vkDestroyRenderPass(Device, CompositePass, nullptr);
    if (ShadowPass)
      vkDestroyRenderPass(Device, ShadowPass, nullptr);
    if (CelPass)
      vkDestroyRenderPass(Device, CelPass, nullptr);
    if (UploadPool)
      vkDestroyCommandPool(Device, UploadPool, nullptr);
    vkDestroyDevice(Device, nullptr);
  }
  if (Surface)
    vkDestroySurfaceKHR(Instance, Surface, nullptr);
  if (Debug) {
    auto Destroy = reinterpret_cast<PFN_vkDestroyDebugUtilsMessengerEXT>(
        vkGetInstanceProcAddr(Instance, "vkDestroyDebugUtilsMessengerEXT"));
    if (Destroy)
      Destroy(Instance, Debug, nullptr);
  }
  if (Instance)
    vkDestroyInstance(Instance, nullptr);
}

void Backend::initialize(bool Validation) {
  if (!SDL_IsMainThread())
    throw Failure{
        makeError("tengine: renderer requires the platform main thread")};
  createInstance(Validation);
  if (!SDL_Vulkan_CreateSurface(platform::detail::Access::nativeWindow(Window),
                                Instance, nullptr, &Surface))
    throw Failure{
        makeError(std::string("tengine: cannot create Vulkan surface: ") +
                  SDL_GetError())};
  selectDevice();
  createDevice();
  createLayouts();
  createSlots();
  if (Window.drawableSize().Width && Window.drawableSize().Height)
    createSwapchain();
}

void Backend::createInstance(bool Validation) {
  uint32_t Count = 0;
  const auto *const Extensions = SDL_Vulkan_GetInstanceExtensions(&Count);
  if (!Extensions)
    throw Failure{
        makeError(std::string("tengine: cannot query Vulkan extensions: ") +
                  SDL_GetError())};
  std::vector<const char *> Enabled(Extensions, Extensions + Count);
  const char *Layer = "VK_LAYER_KHRONOS_validation";
  if (Validation) {
    check(vkEnumerateInstanceLayerProperties(&Count, nullptr),
          "vkEnumerateInstanceLayerProperties");
    std::vector<VkLayerProperties> Layers(Count);
    check(vkEnumerateInstanceLayerProperties(&Count, Layers.data()),
          "vkEnumerateInstanceLayerProperties");
    if (std::none_of(Layers.begin(), Layers.end(), [&](const auto &Value) {
          return std::strcmp(Value.layerName, Layer) == 0;
        }))
      throw Failure{makeError(
          "tengine: requested Vulkan validation layer is unavailable")};
    Enabled.push_back(VK_EXT_DEBUG_UTILS_EXTENSION_NAME);
  }
  VkApplicationInfo Application{VK_STRUCTURE_TYPE_APPLICATION_INFO};
  Application.pApplicationName = "TEngine";
  Application.pEngineName = "TEngine";
  Application.apiVersion = VK_API_VERSION_1_3;
  VkDebugUtilsMessengerCreateInfoEXT DebugInfo{
      VK_STRUCTURE_TYPE_DEBUG_UTILS_MESSENGER_CREATE_INFO_EXT};
  DebugInfo.messageSeverity = VK_DEBUG_UTILS_MESSAGE_SEVERITY_WARNING_BIT_EXT |
                              VK_DEBUG_UTILS_MESSAGE_SEVERITY_ERROR_BIT_EXT;
  DebugInfo.messageType = VK_DEBUG_UTILS_MESSAGE_TYPE_GENERAL_BIT_EXT |
                          VK_DEBUG_UTILS_MESSAGE_TYPE_VALIDATION_BIT_EXT |
                          VK_DEBUG_UTILS_MESSAGE_TYPE_PERFORMANCE_BIT_EXT;
  DebugInfo.pfnUserCallback = debugMessage;
  VkInstanceCreateInfo Info{VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO};
  Info.pApplicationInfo = &Application;
  Info.enabledExtensionCount = static_cast<uint32_t>(Enabled.size());
  Info.ppEnabledExtensionNames = Enabled.data();
  Info.enabledLayerCount = Validation ? 1u : 0u;
  Info.ppEnabledLayerNames = Validation ? &Layer : nullptr;
  Info.pNext = Validation ? &DebugInfo : nullptr;
  check(vkCreateInstance(&Info, nullptr, &Instance), "vkCreateInstance");
  if (Validation) {
    auto Create = reinterpret_cast<PFN_vkCreateDebugUtilsMessengerEXT>(
        vkGetInstanceProcAddr(Instance, "vkCreateDebugUtilsMessengerEXT"));
    if (!Create)
      throw Failure{makeError(
          "tengine: Vulkan debug messenger extension is unavailable")};
    check(Create(Instance, &DebugInfo, nullptr, &Debug),
          "vkCreateDebugUtilsMessengerEXT");
  }
}

void Backend::selectDevice() {
  uint32_t Count = 0;
  check(vkEnumeratePhysicalDevices(Instance, &Count, nullptr),
        "vkEnumeratePhysicalDevices");
  std::vector<VkPhysicalDevice> Devices(Count);
  check(vkEnumeratePhysicalDevices(Instance, &Count, Devices.data()),
        "vkEnumeratePhysicalDevices");
  int Best = -1;
  for (auto *Candidate : Devices) {
    VkPhysicalDeviceProperties Properties{};
    vkGetPhysicalDeviceProperties(Candidate, &Properties);
    const auto &Limits = Properties.limits;
    if (Properties.apiVersion < VK_API_VERSION_1_3 ||
        Limits.maxColorAttachments < 3 ||
        Limits.maxUniformBufferRange < sizeof(Globals) ||
        Limits.maxPushConstantsSize < 4 || Limits.maxBoundDescriptorSets < 2 ||
        Limits.maxStorageBufferRange < sizeof(Record))
      continue;
    uint32_t ExtensionCount = 0;
    check(vkEnumerateDeviceExtensionProperties(Candidate, nullptr,
                                               &ExtensionCount, nullptr),
          "vkEnumerateDeviceExtensionProperties");
    std::vector<VkExtensionProperties> Extensions(ExtensionCount);
    check(vkEnumerateDeviceExtensionProperties(
              Candidate, nullptr, &ExtensionCount, Extensions.data()),
          "vkEnumerateDeviceExtensionProperties");
    if (std::none_of(Extensions.begin(), Extensions.end(), [](const auto &E) {
          return std::strcmp(E.extensionName,
                             VK_KHR_SWAPCHAIN_EXTENSION_NAME) == 0;
        }))
      continue;
    const auto ColorFeatures = VK_FORMAT_FEATURE_COLOR_ATTACHMENT_BIT |
                               VK_FORMAT_FEATURE_SAMPLED_IMAGE_BIT;
    if (!formatSupports(Candidate, VK_FORMAT_R16G16B16A16_SFLOAT,
                        ColorFeatures) ||
        !formatSupports(Candidate, VK_FORMAT_R32_UINT, ColorFeatures) ||
        !formatSupports(Candidate, VK_FORMAT_R8G8B8A8_SRGB,
                        VK_FORMAT_FEATURE_SAMPLED_IMAGE_BIT |
                            VK_FORMAT_FEATURE_TRANSFER_DST_BIT |
                            VK_FORMAT_FEATURE_SAMPLED_IMAGE_FILTER_LINEAR_BIT))
      continue;
    VkFormat Depth = VK_FORMAT_UNDEFINED;
    for (auto Format : {VK_FORMAT_D32_SFLOAT, VK_FORMAT_D16_UNORM})
      if (formatSupports(Candidate, Format,
                         VK_FORMAT_FEATURE_DEPTH_STENCIL_ATTACHMENT_BIT |
                             VK_FORMAT_FEATURE_SAMPLED_IMAGE_BIT)) {
        Depth = Format;
        break;
      }
    if (Depth == VK_FORMAT_UNDEFINED)
      continue;
    uint32_t QueueCount = 0;
    vkGetPhysicalDeviceQueueFamilyProperties(Candidate, &QueueCount, nullptr);
    std::vector<VkQueueFamilyProperties> Queues(QueueCount);
    vkGetPhysicalDeviceQueueFamilyProperties(Candidate, &QueueCount,
                                             Queues.data());
    std::optional<uint32_t> GraphicsQueueFamily;
    std::optional<uint32_t> PresentQueueFamily;
    for (uint32_t I = 0; I < QueueCount; ++I) {
      VkBool32 Supported = VK_FALSE;
      check(vkGetPhysicalDeviceSurfaceSupportKHR(Candidate, I, Surface,
                                                 &Supported),
            "vkGetPhysicalDeviceSurfaceSupportKHR");
      if (Queues[I].queueCount &&
          (Queues[I].queueFlags & VK_QUEUE_GRAPHICS_BIT))
        GraphicsQueueFamily = I;
      if (Queues[I].queueCount && Supported)
        PresentQueueFamily = I;
      if (Queues[I].queueCount && Supported &&
          (Queues[I].queueFlags & VK_QUEUE_GRAPHICS_BIT)) {
        PresentQueueFamily = I;
        GraphicsQueueFamily = I;
        break;
      }
    }
    uint32_t SurfaceFormatCount = 0;
    uint32_t PresentModeCount = 0;
    check(vkGetPhysicalDeviceSurfaceFormatsKHR(Candidate, Surface,
                                               &SurfaceFormatCount, nullptr),
          "vkGetPhysicalDeviceSurfaceFormatsKHR");
    check(vkGetPhysicalDeviceSurfacePresentModesKHR(Candidate, Surface,
                                                    &PresentModeCount, nullptr),
          "vkGetPhysicalDeviceSurfacePresentModesKHR");
    if (!GraphicsQueueFamily || !PresentQueueFamily || !SurfaceFormatCount ||
        !PresentModeCount)
      continue;
    const int Score =
        Properties.deviceType == VK_PHYSICAL_DEVICE_TYPE_DISCRETE_GPU ? 2 : 1;
    if (Score > Best) {
      Best = Score;
      Physical = Candidate;
      GraphicsFamily = *GraphicsQueueFamily;
      PresentFamily = *PresentQueueFamily;
      DepthFormat = Depth;
    }
  }
  if (!Physical)
    throw Failure{makeError(
        "tengine: no Vulkan 1.3 device supports the renderer requirements")};
}

void Backend::createDevice() {
  const float Priority = 1;
  std::vector<VkDeviceQueueCreateInfo> Queues;
  for (const auto Family : std::set<uint32_t>{GraphicsFamily, PresentFamily}) {
    VkDeviceQueueCreateInfo Info{VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO};
    Info.queueFamilyIndex = Family;
    Info.queueCount = 1;
    Info.pQueuePriorities = &Priority;
    Queues.push_back(Info);
  }
  const char *Extension = VK_KHR_SWAPCHAIN_EXTENSION_NAME;
  VkDeviceCreateInfo Info{VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO};
  Info.queueCreateInfoCount = static_cast<uint32_t>(Queues.size());
  Info.pQueueCreateInfos = Queues.data();
  Info.enabledExtensionCount = 1;
  Info.ppEnabledExtensionNames = &Extension;
  check(vkCreateDevice(Physical, &Info, nullptr, &Device), "vkCreateDevice");
  vkGetDeviceQueue(Device, GraphicsFamily, 0, &Graphics);
  vkGetDeviceQueue(Device, PresentFamily, 0, &Present);
  VkCommandPoolCreateInfo Pool{VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO};
  Pool.queueFamilyIndex = GraphicsFamily;
  Pool.flags = VK_COMMAND_POOL_CREATE_TRANSIENT_BIT;
  check(vkCreateCommandPool(Device, &Pool, nullptr, &UploadPool),
        "vkCreateCommandPool");
}

void Backend::createLayouts() {
  auto Create = [&](std::span<const VkDescriptorSetLayoutBinding> Bindings,
                    VkDescriptorSetLayout &Layout) {
    VkDescriptorSetLayoutCreateInfo Info{
        VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO};
    Info.bindingCount = static_cast<uint32_t>(Bindings.size());
    Info.pBindings = Bindings.data();
    check(vkCreateDescriptorSetLayout(Device, &Info, nullptr, &Layout),
          "vkCreateDescriptorSetLayout");
  };
  const VkShaderStageFlags Stages =
      VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT;
  const std::array<VkDescriptorSetLayoutBinding, 8> Scene{
      {{0, VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER, 1, Stages, nullptr},
       {1, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 1, Stages, nullptr},
       {2, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 1, VK_SHADER_STAGE_FRAGMENT_BIT,
        nullptr},
       {3, VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE, 1, VK_SHADER_STAGE_FRAGMENT_BIT,
        nullptr},
       {4, VK_DESCRIPTOR_TYPE_SAMPLER, 1, VK_SHADER_STAGE_FRAGMENT_BIT,
        nullptr},
       {5, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 1, VK_SHADER_STAGE_FRAGMENT_BIT,
        nullptr},
       {6, VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE, 1, VK_SHADER_STAGE_FRAGMENT_BIT,
        nullptr},
       {7, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 1, Stages, nullptr}}};
  Create(Scene, SceneLayout);
  Create(std::span(Scene).first(1), QuadLayout);
  const std::array<VkDescriptorSetLayoutBinding, 2> Texture{
      {{0, VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE, 1, Stages, nullptr},
       {1, VK_DESCRIPTOR_TYPE_SAMPLER, 1, Stages, nullptr}}};
  Create(Texture, TextureLayout);
  std::array<VkDescriptorSetLayoutBinding, 4> Composite{};
  for (uint32_t I = 0; I < 4; ++I)
    Composite[I] = {I, VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE, 1,
                    VK_SHADER_STAGE_FRAGMENT_BIT, nullptr};
  Create(Composite, CompositeLayout);
  const std::array<VkDescriptorSetLayoutBinding, 2> Sky{
      {{0, VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER, 1, Stages, nullptr},
       {1, VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER, 1, Stages, nullptr}}};
  Create(Sky, SkySetLayout);
}

void Backend::createSlots() {
  for (auto &Slot : Slots) {
    VkCommandPoolCreateInfo Pool{VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO};
    Pool.flags = VK_COMMAND_POOL_CREATE_RESET_COMMAND_BUFFER_BIT;
    Pool.queueFamilyIndex = GraphicsFamily;
    check(vkCreateCommandPool(Device, &Pool, nullptr, &Slot.Pool),
          "vkCreateCommandPool");
    VkCommandBufferAllocateInfo Commands{
        VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO};
    Commands.commandPool = Slot.Pool;
    Commands.commandBufferCount = 1;
    Commands.level = VK_COMMAND_BUFFER_LEVEL_PRIMARY;
    check(vkAllocateCommandBuffers(Device, &Commands, &Slot.Command),
          "vkAllocateCommandBuffers");
    VkFenceCreateInfo Fence{VK_STRUCTURE_TYPE_FENCE_CREATE_INFO};
    Fence.flags = VK_FENCE_CREATE_SIGNALED_BIT;
    check(vkCreateFence(Device, &Fence, nullptr, &Slot.Fence), "vkCreateFence");
    VkSemaphoreCreateInfo Semaphore{VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO};
    check(vkCreateSemaphore(Device, &Semaphore, nullptr, &Slot.Acquired),
          "vkCreateSemaphore");
    const VkDescriptorPoolSize Sizes[]{{VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER, 4},
                                       {VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 4},
                                       {VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE, 7},
                                       {VK_DESCRIPTOR_TYPE_SAMPLER, 2}};
    VkDescriptorPoolCreateInfo Descriptors{
        VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO};
    Descriptors.maxSets = 5;
    Descriptors.poolSizeCount = 4;
    Descriptors.pPoolSizes = Sizes;
    check(vkCreateDescriptorPool(Device, &Descriptors, nullptr,
                                 &Slot.Descriptors),
          "vkCreateDescriptorPool");
    const VkDescriptorSetLayout Layouts[]{
        SceneLayout, QuadLayout, CompositeLayout, SkySetLayout, TextureLayout};
    VkDescriptorSet Sets[5]{};
    VkDescriptorSetAllocateInfo Allocate{
        VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO};
    Allocate.descriptorPool = Slot.Descriptors;
    Allocate.descriptorSetCount = 5;
    Allocate.pSetLayouts = Layouts;
    check(vkAllocateDescriptorSets(Device, &Allocate, Sets),
          "vkAllocateDescriptorSets");
    Slot.SceneSet = Sets[0];
    Slot.QuadSet = Sets[1];
    Slot.CompositeSet = Sets[2];
    Slot.SkySet = Sets[3];
    Slot.PostSet = Sets[4];
    Slot.ShadowImage =
        image(ShadowMapResolution, ShadowMapResolution, DepthFormat,
              VK_IMAGE_USAGE_SAMPLED_BIT |
                  VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT,
              VK_IMAGE_ASPECT_DEPTH_BIT);
    Slot.LocalShadowImage =
        image(ShadowMapResolution, ShadowMapResolution, DepthFormat,
              VK_IMAGE_USAGE_SAMPLED_BIT |
                  VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT,
              VK_IMAGE_ASPECT_DEPTH_BIT);
  }
  if (!ShadowSampler) {
    VkSamplerCreateInfo Sampler{VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO};
    Sampler.magFilter = VK_FILTER_NEAREST;
    Sampler.minFilter = VK_FILTER_NEAREST;
    Sampler.addressModeU = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_BORDER;
    Sampler.addressModeV = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_BORDER;
    Sampler.addressModeW = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_BORDER;
    Sampler.borderColor = VK_BORDER_COLOR_FLOAT_OPAQUE_WHITE;
    Sampler.maxLod = 1;
    check(vkCreateSampler(Device, &Sampler, nullptr, &ShadowSampler),
          "vkCreateSampler(shadow)");
  }
  if (!PostSampler) {
    VkSamplerCreateInfo Sampler{VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO};
    Sampler.magFilter = VK_FILTER_LINEAR;
    Sampler.minFilter = VK_FILTER_LINEAR;
    Sampler.addressModeU = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
    Sampler.addressModeV = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
    Sampler.addressModeW = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
    Sampler.maxLod = 1;
    check(vkCreateSampler(Device, &Sampler, nullptr, &PostSampler),
          "vkCreateSampler(post)");
  }
}

void Backend::createPasses() {
  if (!CelPass) {
    std::array<VkAttachmentDescription, 4> Attachments{};
    const VkFormat Formats[]{VK_FORMAT_R16G16B16A16_SFLOAT,
                             VK_FORMAT_R16G16B16A16_SFLOAT, VK_FORMAT_R32_UINT,
                             DepthFormat};
    for (unsigned I = 0; I < 4; ++I) {
      auto &Attachment = Attachments[I];
      Attachment.format = Formats[I];
      Attachment.samples = VK_SAMPLE_COUNT_1_BIT;
      Attachment.loadOp = VK_ATTACHMENT_LOAD_OP_CLEAR;
      Attachment.storeOp = VK_ATTACHMENT_STORE_OP_STORE;
      Attachment.stencilLoadOp = VK_ATTACHMENT_LOAD_OP_DONT_CARE;
      Attachment.stencilStoreOp = VK_ATTACHMENT_STORE_OP_DONT_CARE;
      Attachment.initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;
      Attachment.finalLayout =
          I == 3 ? VK_IMAGE_LAYOUT_DEPTH_STENCIL_READ_ONLY_OPTIMAL
                 : VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
    }
    const VkAttachmentReference Colors[]{
        {0, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL},
        {1, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL},
        {2, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL}};
    const VkAttachmentReference Depth{
        3, VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL};
    VkSubpassDescription Subpass{};
    Subpass.pipelineBindPoint = VK_PIPELINE_BIND_POINT_GRAPHICS;
    Subpass.colorAttachmentCount = 3;
    Subpass.pColorAttachments = Colors;
    Subpass.pDepthStencilAttachment = &Depth;
    std::array<VkSubpassDependency, 2> Dependencies{};
    Dependencies[0].srcSubpass = VK_SUBPASS_EXTERNAL;
    Dependencies[0].dstSubpass = 0;
    Dependencies[0].srcStageMask = VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT;
    Dependencies[0].dstStageMask =
        VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT |
        VK_PIPELINE_STAGE_EARLY_FRAGMENT_TESTS_BIT;
    Dependencies[0].srcAccessMask = VK_ACCESS_SHADER_READ_BIT;
    Dependencies[0].dstAccessMask =
        VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT |
        VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT;
    Dependencies[1].srcSubpass = 0;
    Dependencies[1].dstSubpass = VK_SUBPASS_EXTERNAL;
    Dependencies[1].srcStageMask =
        VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT |
        VK_PIPELINE_STAGE_LATE_FRAGMENT_TESTS_BIT |
        VK_PIPELINE_STAGE_EARLY_FRAGMENT_TESTS_BIT;
    Dependencies[1].dstStageMask = VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT;
    Dependencies[1].srcAccessMask =
        VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT |
        VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT;
    Dependencies[1].dstAccessMask = VK_ACCESS_SHADER_READ_BIT;
    VkRenderPassCreateInfo Info{VK_STRUCTURE_TYPE_RENDER_PASS_CREATE_INFO};
    Info.attachmentCount = 4;
    Info.pAttachments = Attachments.data();
    Info.subpassCount = 1;
    Info.pSubpasses = &Subpass;
    Info.dependencyCount = 2;
    Info.pDependencies = Dependencies.data();
    check(vkCreateRenderPass(Device, &Info, nullptr, &CelPass),
          "vkCreateRenderPass(cel)");
  }
  if (!ShadowPass) {
    VkAttachmentDescription Depth{};
    Depth.format = DepthFormat;
    Depth.samples = VK_SAMPLE_COUNT_1_BIT;
    Depth.loadOp = VK_ATTACHMENT_LOAD_OP_CLEAR;
    Depth.storeOp = VK_ATTACHMENT_STORE_OP_STORE;
    Depth.stencilLoadOp = VK_ATTACHMENT_LOAD_OP_DONT_CARE;
    Depth.stencilStoreOp = VK_ATTACHMENT_STORE_OP_DONT_CARE;
    Depth.initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;
    Depth.finalLayout = VK_IMAGE_LAYOUT_DEPTH_STENCIL_READ_ONLY_OPTIMAL;
    const VkAttachmentReference Reference{
        0, VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL};
    VkSubpassDescription Subpass{};
    Subpass.pipelineBindPoint = VK_PIPELINE_BIND_POINT_GRAPHICS;
    Subpass.pDepthStencilAttachment = &Reference;
    std::array<VkSubpassDependency, 2> Dependencies{};
    Dependencies[0].srcSubpass = VK_SUBPASS_EXTERNAL;
    Dependencies[0].dstSubpass = 0;
    Dependencies[0].srcStageMask = VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT;
    Dependencies[0].dstStageMask = VK_PIPELINE_STAGE_EARLY_FRAGMENT_TESTS_BIT;
    Dependencies[0].srcAccessMask = VK_ACCESS_SHADER_READ_BIT;
    Dependencies[0].dstAccessMask =
        VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT;
    Dependencies[1].srcSubpass = 0;
    Dependencies[1].dstSubpass = VK_SUBPASS_EXTERNAL;
    Dependencies[1].srcStageMask = VK_PIPELINE_STAGE_LATE_FRAGMENT_TESTS_BIT |
                                   VK_PIPELINE_STAGE_EARLY_FRAGMENT_TESTS_BIT;
    Dependencies[1].dstStageMask = VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT;
    Dependencies[1].srcAccessMask =
        VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT;
    Dependencies[1].dstAccessMask = VK_ACCESS_SHADER_READ_BIT;
    VkRenderPassCreateInfo Info{VK_STRUCTURE_TYPE_RENDER_PASS_CREATE_INFO};
    Info.attachmentCount = 1;
    Info.pAttachments = &Depth;
    Info.subpassCount = 1;
    Info.pSubpasses = &Subpass;
    Info.dependencyCount = 2;
    Info.pDependencies = Dependencies.data();
    check(vkCreateRenderPass(Device, &Info, nullptr, &ShadowPass),
          "vkCreateRenderPass(shadow)");
    for (auto &Slot : Slots) {
      VkFramebufferCreateInfo Framebuffer{
          VK_STRUCTURE_TYPE_FRAMEBUFFER_CREATE_INFO};
      Framebuffer.renderPass = ShadowPass;
      Framebuffer.attachmentCount = 1;
      Framebuffer.pAttachments = &Slot.ShadowImage->View;
      Framebuffer.width = ShadowMapResolution;
      Framebuffer.height = ShadowMapResolution;
      Framebuffer.layers = 1;
      check(vkCreateFramebuffer(Device, &Framebuffer, nullptr,
                                &Slot.ShadowFramebuffer),
            "vkCreateFramebuffer(shadow)");
      Framebuffer.pAttachments = &Slot.LocalShadowImage->View;
      check(vkCreateFramebuffer(Device, &Framebuffer, nullptr,
                                &Slot.LocalShadowFramebuffer),
            "vkCreateFramebuffer(local shadow)");
    }
  }
  if (!CompositePass) {
    VkAttachmentDescription Color{};
    Color.format = VK_FORMAT_R16G16B16A16_SFLOAT;
    Color.samples = VK_SAMPLE_COUNT_1_BIT;
    Color.loadOp = VK_ATTACHMENT_LOAD_OP_CLEAR;
    Color.storeOp = VK_ATTACHMENT_STORE_OP_STORE;
    Color.stencilLoadOp = VK_ATTACHMENT_LOAD_OP_DONT_CARE;
    Color.stencilStoreOp = VK_ATTACHMENT_STORE_OP_DONT_CARE;
    Color.initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;
    Color.finalLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
    const VkAttachmentReference Reference{
        0, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL};
    VkSubpassDescription Subpass{};
    Subpass.pipelineBindPoint = VK_PIPELINE_BIND_POINT_GRAPHICS;
    Subpass.colorAttachmentCount = 1;
    Subpass.pColorAttachments = &Reference;
    std::array<VkSubpassDependency, 2> Dependencies{};
    Dependencies[0].srcSubpass = VK_SUBPASS_EXTERNAL;
    Dependencies[0].dstSubpass = 0;
    Dependencies[0].srcStageMask = VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT;
    Dependencies[0].dstStageMask =
        VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT;
    Dependencies[0].srcAccessMask = VK_ACCESS_SHADER_READ_BIT;
    Dependencies[0].dstAccessMask = VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT;
    Dependencies[1].srcSubpass = 0;
    Dependencies[1].dstSubpass = VK_SUBPASS_EXTERNAL;
    Dependencies[1].srcStageMask =
        VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT;
    Dependencies[1].dstStageMask = VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT;
    Dependencies[1].srcAccessMask = VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT;
    Dependencies[1].dstAccessMask = VK_ACCESS_SHADER_READ_BIT;
    VkRenderPassCreateInfo Info{VK_STRUCTURE_TYPE_RENDER_PASS_CREATE_INFO};
    Info.attachmentCount = 1;
    Info.pAttachments = &Color;
    Info.subpassCount = 1;
    Info.pSubpasses = &Subpass;
    Info.dependencyCount = 2;
    Info.pDependencies = Dependencies.data();
    check(vkCreateRenderPass(Device, &Info, nullptr, &CompositePass),
          "vkCreateRenderPass(composite)");
  }
  VkAttachmentDescription Color{};
  Color.format = Format;
  Color.samples = VK_SAMPLE_COUNT_1_BIT;
  Color.loadOp = VK_ATTACHMENT_LOAD_OP_CLEAR;
  Color.storeOp = VK_ATTACHMENT_STORE_OP_STORE;
  Color.stencilLoadOp = VK_ATTACHMENT_LOAD_OP_DONT_CARE;
  Color.stencilStoreOp = VK_ATTACHMENT_STORE_OP_DONT_CARE;
  Color.initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;
  Color.finalLayout = VK_IMAGE_LAYOUT_PRESENT_SRC_KHR;
  const VkAttachmentReference Reference{
      0, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL};
  VkSubpassDescription Subpass{};
  Subpass.pipelineBindPoint = VK_PIPELINE_BIND_POINT_GRAPHICS;
  Subpass.colorAttachmentCount = 1;
  Subpass.pColorAttachments = &Reference;
  VkSubpassDependency Dependency{};
  Dependency.srcSubpass = VK_SUBPASS_EXTERNAL;
  Dependency.dstSubpass = 0;
  Dependency.srcStageMask = VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT;
  Dependency.dstStageMask = VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT;
  Dependency.dstAccessMask = VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT;
  VkRenderPassCreateInfo Info{VK_STRUCTURE_TYPE_RENDER_PASS_CREATE_INFO};
  Info.attachmentCount = 1;
  Info.pAttachments = &Color;
  Info.subpassCount = 1;
  Info.pSubpasses = &Subpass;
  Info.dependencyCount = 1;
  Info.pDependencies = &Dependency;
  check(vkCreateRenderPass(Device, &Info, nullptr, &OutputPass),
        "vkCreateRenderPass(output)");
}

void Backend::destroyAttachments(Slot &Slot) {
  if (Slot.CompositeFramebuffer)
    vkDestroyFramebuffer(Device, Slot.CompositeFramebuffer, nullptr);
  Slot.CompositeFramebuffer = VK_NULL_HANDLE;
  Slot.PostImage.reset();
  if (Slot.CelFramebuffer)
    vkDestroyFramebuffer(Device, Slot.CelFramebuffer, nullptr);
  Slot.CelFramebuffer = VK_NULL_HANDLE;
  for (auto &Image : Slot.Attachments)
    Image.reset();
}

void Backend::destroySwapchain() {
  if (!Device)
    return;
  for (auto &Slot : Slots)
    destroyAttachments(Slot);
  for (auto *Framebuffer : Framebuffers)
    vkDestroyFramebuffer(Device, Framebuffer, nullptr);
  Framebuffers.clear();
  for (auto *View : SwapViews)
    vkDestroyImageView(Device, View, nullptr);
  SwapViews.clear();
  for (auto *Semaphore : Finished)
    vkDestroySemaphore(Device, Semaphore, nullptr);
  Finished.clear();
  ImageFences.clear();
  SwapImages.clear();
  if (Swapchain)
    vkDestroySwapchainKHR(Device, Swapchain, nullptr);
  Swapchain = VK_NULL_HANDLE;
}

void Backend::createSwapchain() {
  // Wait for GPU work before replacing swapchain resources.
  idle();
  destroySwapchain();
  if (OutputPass)
    vkDestroyRenderPass(Device, OutputPass, nullptr);
  OutputPass = VK_NULL_HANDLE;
  VkSurfaceCapabilitiesKHR Caps{};
  check(vkGetPhysicalDeviceSurfaceCapabilitiesKHR(Physical, Surface, &Caps),
        "vkGetPhysicalDeviceSurfaceCapabilitiesKHR");
  uint32_t Count = 0;
  check(
      vkGetPhysicalDeviceSurfaceFormatsKHR(Physical, Surface, &Count, nullptr),
      "vkGetPhysicalDeviceSurfaceFormatsKHR");
  std::vector<VkSurfaceFormatKHR> Formats(Count);
  check(vkGetPhysicalDeviceSurfaceFormatsKHR(Physical, Surface, &Count,
                                             Formats.data()),
        "vkGetPhysicalDeviceSurfaceFormatsKHR");
  if (Formats.empty())
    throw Failure{makeError("tengine: surface offers no formats")};
  auto Chosen = Formats.front();
  if (Chosen.format == VK_FORMAT_UNDEFINED)
    Chosen.format = VK_FORMAT_B8G8R8A8_SRGB;
  for (const auto &Candidate : Formats)
    if ((Candidate.format == VK_FORMAT_B8G8R8A8_SRGB ||
         Candidate.format == VK_FORMAT_R8G8B8A8_SRGB) &&
        Candidate.colorSpace == VK_COLOR_SPACE_SRGB_NONLINEAR_KHR) {
      Chosen = Candidate;
      break;
    }
  Format = Chosen.format;
  if (!(Caps.supportedUsageFlags & VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT) ||
      !formatSupports(Physical, Format,
                      VK_FORMAT_FEATURE_COLOR_ATTACHMENT_BIT |
                          VK_FORMAT_FEATURE_COLOR_ATTACHMENT_BLEND_BIT))
    throw Failure{
        makeError("tengine: surface format cannot render blended overlays")};
  const auto Size = Window.drawableSize();
  Extent = Caps.currentExtent;
  if (Extent.width == std::numeric_limits<uint32_t>::max()) {
    Extent.width = std::clamp(Size.Width, Caps.minImageExtent.width,
                              Caps.maxImageExtent.width);
    Extent.height = std::clamp(Size.Height, Caps.minImageExtent.height,
                               Caps.maxImageExtent.height);
  }
  if (!Extent.width || !Extent.height) {
    Dirty = true;
    return;
  }
  check(vkGetPhysicalDeviceSurfacePresentModesKHR(Physical, Surface, &Count,
                                                  nullptr),
        "vkGetPhysicalDeviceSurfacePresentModesKHR");
  std::vector<VkPresentModeKHR> Modes(Count);
  check(vkGetPhysicalDeviceSurfacePresentModesKHR(Physical, Surface, &Count,
                                                  Modes.data()),
        "vkGetPhysicalDeviceSurfacePresentModesKHR");
  const auto Mode = std::find(Modes.begin(), Modes.end(),
                              VK_PRESENT_MODE_MAILBOX_KHR) != Modes.end()
                        ? VK_PRESENT_MODE_MAILBOX_KHR
                        : VK_PRESENT_MODE_FIFO_KHR;
  uint32_t Images = Caps.minImageCount + 1;
  if (Caps.maxImageCount)
    Images = std::min(Images, Caps.maxImageCount);
  VkCompositeAlphaFlagBitsKHR Alpha = VK_COMPOSITE_ALPHA_OPAQUE_BIT_KHR;
  for (auto Candidate : {VK_COMPOSITE_ALPHA_OPAQUE_BIT_KHR,
                         VK_COMPOSITE_ALPHA_PRE_MULTIPLIED_BIT_KHR,
                         VK_COMPOSITE_ALPHA_POST_MULTIPLIED_BIT_KHR,
                         VK_COMPOSITE_ALPHA_INHERIT_BIT_KHR})
    if (Caps.supportedCompositeAlpha & Candidate) {
      Alpha = Candidate;
      break;
    }
  const uint32_t Families[]{GraphicsFamily, PresentFamily};
  VkSwapchainCreateInfoKHR Info{VK_STRUCTURE_TYPE_SWAPCHAIN_CREATE_INFO_KHR};
  Info.surface = Surface;
  Info.minImageCount = Images;
  Info.imageFormat = Format;
  Info.imageColorSpace = Chosen.colorSpace;
  Info.imageExtent = Extent;
  Info.imageArrayLayers = 1;
  Info.imageUsage = VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT;
  Info.imageSharingMode = GraphicsFamily == PresentFamily
                              ? VK_SHARING_MODE_EXCLUSIVE
                              : VK_SHARING_MODE_CONCURRENT;
  Info.queueFamilyIndexCount = GraphicsFamily == PresentFamily ? 0u : 2u;
  Info.pQueueFamilyIndices =
      GraphicsFamily == PresentFamily ? nullptr : Families;
  Info.preTransform = Caps.currentTransform;
  Info.compositeAlpha = Alpha;
  Info.presentMode = Mode;
  Info.clipped = VK_TRUE;
  check(vkCreateSwapchainKHR(Device, &Info, nullptr, &Swapchain),
        "vkCreateSwapchainKHR");
  createPasses();
  check(vkGetSwapchainImagesKHR(Device, Swapchain, &Count, nullptr),
        "vkGetSwapchainImagesKHR");
  SwapImages.resize(Count);
  check(vkGetSwapchainImagesKHR(Device, Swapchain, &Count, SwapImages.data()),
        "vkGetSwapchainImagesKHR");
  ImageFences.assign(Count, VK_NULL_HANDLE);
  for (auto *Image : SwapImages) {
    VkImageViewCreateInfo View{VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO};
    View.image = Image;
    View.viewType = VK_IMAGE_VIEW_TYPE_2D;
    View.format = Format;
    View.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
    VkImageView Handle = VK_NULL_HANDLE;
    check(vkCreateImageView(Device, &View, nullptr, &Handle),
          "vkCreateImageView(swapchain)");
    SwapViews.push_back(Handle);
    VkFramebufferCreateInfo Framebuffer{
        VK_STRUCTURE_TYPE_FRAMEBUFFER_CREATE_INFO};
    Framebuffer.renderPass = OutputPass;
    Framebuffer.attachmentCount = 1;
    Framebuffer.pAttachments = &SwapViews.back();
    Framebuffer.width = Extent.width;
    Framebuffer.height = Extent.height;
    Framebuffer.layers = 1;
    VkFramebuffer Target = VK_NULL_HANDLE;
    check(vkCreateFramebuffer(Device, &Framebuffer, nullptr, &Target),
          "vkCreateFramebuffer(output)");
    Framebuffers.push_back(Target);
    VkSemaphoreCreateInfo Semaphore{VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO};
    VkSemaphore Done = VK_NULL_HANDLE;
    check(vkCreateSemaphore(Device, &Semaphore, nullptr, &Done),
          "vkCreateSemaphore(present)");
    Finished.push_back(Done);
  }
  for (auto &Slot : Slots) {
    std::array<VkImageView, 4> Views{};
    for (unsigned I = 0; I < 4; ++I) {
      const auto ImageFormat = I < 2    ? VK_FORMAT_R16G16B16A16_SFLOAT
                               : I == 2 ? VK_FORMAT_R32_UINT
                                        : DepthFormat;
      const auto Usage = VK_IMAGE_USAGE_SAMPLED_BIT |
                         (I == 3 ? VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT
                                 : VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT);
      Slot.Attachments[I] =
          image(Extent.width, Extent.height, ImageFormat, Usage,
                I == 3 ? VK_IMAGE_ASPECT_DEPTH_BIT : VK_IMAGE_ASPECT_COLOR_BIT);
      Views[I] = Slot.Attachments[I]->View;
    }
    VkFramebufferCreateInfo Framebuffer{
        VK_STRUCTURE_TYPE_FRAMEBUFFER_CREATE_INFO};
    Framebuffer.renderPass = CelPass;
    Framebuffer.attachmentCount = 4;
    Framebuffer.pAttachments = Views.data();
    Framebuffer.width = Extent.width;
    Framebuffer.height = Extent.height;
    Framebuffer.layers = 1;
    check(vkCreateFramebuffer(Device, &Framebuffer, nullptr,
                              &Slot.CelFramebuffer),
          "vkCreateFramebuffer(cel)");
    Slot.PostImage =
        image(Extent.width, Extent.height, VK_FORMAT_R16G16B16A16_SFLOAT,
              VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT,
              VK_IMAGE_ASPECT_COLOR_BIT);
    VkFramebufferCreateInfo CompositeInfo{
        VK_STRUCTURE_TYPE_FRAMEBUFFER_CREATE_INFO};
    CompositeInfo.renderPass = CompositePass;
    CompositeInfo.attachmentCount = 1;
    CompositeInfo.pAttachments = &Slot.PostImage->View;
    CompositeInfo.width = Extent.width;
    CompositeInfo.height = Extent.height;
    CompositeInfo.layers = 1;
    check(vkCreateFramebuffer(Device, &CompositeInfo, nullptr,
                              &Slot.CompositeFramebuffer),
          "vkCreateFramebuffer(composite)");
    const VkDescriptorImageInfo PostImageInfo{
        VK_NULL_HANDLE, Slot.PostImage->View,
        VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL};
    const VkDescriptorImageInfo PostSamplerInfo{PostSampler, VK_NULL_HANDLE,
                                                VK_IMAGE_LAYOUT_UNDEFINED};
    std::array<VkWriteDescriptorSet, 2> PostWrites{};
    PostWrites[0].sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
    PostWrites[0].dstSet = Slot.PostSet;
    PostWrites[0].dstBinding = 0;
    PostWrites[0].descriptorCount = 1;
    PostWrites[0].descriptorType = VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE;
    PostWrites[0].pImageInfo = &PostImageInfo;
    PostWrites[1].sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
    PostWrites[1].dstSet = Slot.PostSet;
    PostWrites[1].dstBinding = 1;
    PostWrites[1].descriptorCount = 1;
    PostWrites[1].descriptorType = VK_DESCRIPTOR_TYPE_SAMPLER;
    PostWrites[1].pImageInfo = &PostSamplerInfo;
    vkUpdateDescriptorSets(Device, 2, PostWrites.data(), 0, nullptr);
  }
  ++Generation;
  Dirty = false;
}

void Backend::idle() {
  if (Device)
    check(vkDeviceWaitIdle(Device), "vkDeviceWaitIdle");
}

bool Backend::prepare() {
  if (!SDL_IsMainThread())
    throw Failure{
        makeError("tengine: rendering requires the platform main thread")};
  if (Broken)
    throw Failure{makeError(
        "tengine: renderer is unavailable after a submission failure")};
  const auto Size = Window.drawableSize();
  if (!Size.Width || !Size.Height)
    return false;
  if (Dirty || !Swapchain || Size.Width != Extent.width ||
      Size.Height != Extent.height) {
    try {
      createSwapchain();
    } catch (...) {
      Broken = true;
      throw;
    }
  }
  return Swapchain && Extent.width && Extent.height;
}

void Backend::updateSlot(Slot &Slot) {
  const VkDescriptorBufferInfo Buffers[]{
      {Slot.GlobalBuffer->Handle, 0, sizeof(Globals)},
      {Slot.Records->Handle, 0, Slot.Records->Size},
      {Slot.PointLightBuffer->Handle, 0, Slot.PointLightBuffer->Size},
      {Slot.EnvironmentBuffer->Handle, 0, sizeof(Environment)},
      {Slot.SpotLightBuffer->Handle, 0, Slot.SpotLightBuffer->Size},
      {Slot.LocalShadowBuffer->Handle, 0, Slot.LocalShadowBuffer->Size}};
  std::array<VkWriteDescriptorSet, 15> Writes{};
  for (unsigned I = 0; I < 4; ++I) {
    auto &DescriptorWrite = Writes[I];
    DescriptorWrite.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
    DescriptorWrite.dstSet = I < 3 ? Slot.SceneSet : Slot.QuadSet;
    DescriptorWrite.dstBinding = I == 3 ? 0u : I;
    DescriptorWrite.descriptorCount = 1;
    DescriptorWrite.descriptorType = (I == 1 || I == 2)
                                         ? VK_DESCRIPTOR_TYPE_STORAGE_BUFFER
                                         : VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER;
    DescriptorWrite.pBufferInfo = &Buffers[I];
  }
  const VkDescriptorImageInfo ShadowInfo{
      VK_NULL_HANDLE, Slot.ShadowImage->View,
      VK_IMAGE_LAYOUT_DEPTH_STENCIL_READ_ONLY_OPTIMAL};
  Writes[4].sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
  Writes[4].dstSet = Slot.SceneSet;
  Writes[4].dstBinding = 3;
  Writes[4].descriptorCount = 1;
  Writes[4].descriptorType = VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE;
  Writes[4].pImageInfo = &ShadowInfo;
  const VkDescriptorImageInfo SamplerInfo{ShadowSampler, VK_NULL_HANDLE,
                                          VK_IMAGE_LAYOUT_UNDEFINED};
  Writes[5].sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
  Writes[5].dstSet = Slot.SceneSet;
  Writes[5].dstBinding = 4;
  Writes[5].descriptorCount = 1;
  Writes[5].descriptorType = VK_DESCRIPTOR_TYPE_SAMPLER;
  Writes[5].pImageInfo = &SamplerInfo;
  std::array<VkDescriptorImageInfo, 4> Images{};
  for (unsigned I = 0; I < 4; ++I) {
    Images[I].imageView = Slot.Attachments[I]->View;
    Images[I].imageLayout =
        I == 3 ? VK_IMAGE_LAYOUT_DEPTH_STENCIL_READ_ONLY_OPTIMAL
               : VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
    auto &DescriptorWrite = Writes[I + 6];
    DescriptorWrite.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
    DescriptorWrite.dstSet = Slot.CompositeSet;
    DescriptorWrite.dstBinding = I;
    DescriptorWrite.descriptorCount = 1;
    DescriptorWrite.descriptorType = VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE;
    DescriptorWrite.pImageInfo = &Images[I];
  }
  for (unsigned I = 0; I < 2; ++I) {
    auto &DescriptorWrite = Writes[I + 10];
    DescriptorWrite.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
    DescriptorWrite.dstSet = Slot.SkySet;
    DescriptorWrite.dstBinding = I;
    DescriptorWrite.descriptorCount = 1;
    DescriptorWrite.descriptorType = VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER;
    DescriptorWrite.pBufferInfo = I == 0 ? &Buffers[0] : &Buffers[3];
  }
  Writes[12].sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
  Writes[12].dstSet = Slot.SceneSet;
  Writes[12].dstBinding = 5;
  Writes[12].descriptorCount = 1;
  Writes[12].descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER;
  Writes[12].pBufferInfo = &Buffers[4];
  const VkDescriptorImageInfo LocalShadowInfo{
      VK_NULL_HANDLE, Slot.LocalShadowImage->View,
      VK_IMAGE_LAYOUT_DEPTH_STENCIL_READ_ONLY_OPTIMAL};
  Writes[13].sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
  Writes[13].dstSet = Slot.SceneSet;
  Writes[13].dstBinding = 6;
  Writes[13].descriptorCount = 1;
  Writes[13].descriptorType = VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE;
  Writes[13].pImageInfo = &LocalShadowInfo;
  Writes[14].sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
  Writes[14].dstSet = Slot.SceneSet;
  Writes[14].dstBinding = 7;
  Writes[14].descriptorCount = 1;
  Writes[14].descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER;
  Writes[14].pBufferInfo = &Buffers[5];
  vkUpdateDescriptorSets(Device, static_cast<uint32_t>(Writes.size()),
                         Writes.data(), 0, nullptr);
}

bool Backend::acquire(uint32_t &Index) {
  auto &Slot = Slots[Current];
  const auto Result = vkAcquireNextImageKHR(
      Device, Swapchain, UINT64_MAX, Slot.Acquired, VK_NULL_HANDLE, &Index);
  if (Result == VK_ERROR_OUT_OF_DATE_KHR) {
    Dirty = true;
    return false;
  }
  if (Result != VK_SUCCESS && Result != VK_SUBOPTIMAL_KHR) {
    Broken = true;
    check(Result, "vkAcquireNextImageKHR");
  }
  if (Result == VK_SUBOPTIMAL_KHR)
    Dirty = true;

  // An acquired image may still belong to an earlier frame slot.
  if (ImageFences[Index]) {
    const auto Wait =
        vkWaitForFences(Device, 1, &ImageFences[Index], VK_TRUE, UINT64_MAX);
    if (Wait != VK_SUCCESS) {
      Broken = true;
      check(Wait, "vkWaitForFences(image)");
    }
  }
  return true;
}

void Backend::submit(uint32_t ImageIndex) {
  auto &Slot = Slots[Current];
  const VkPipelineStageFlags WaitStage =
      VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT;
  VkSubmitInfo Submit{VK_STRUCTURE_TYPE_SUBMIT_INFO};
  Submit.waitSemaphoreCount = 1;
  Submit.pWaitSemaphores = &Slot.Acquired;
  Submit.pWaitDstStageMask = &WaitStage;
  Submit.commandBufferCount = 1;
  Submit.pCommandBuffers = &Slot.Command;
  Submit.signalSemaphoreCount = 1;
  Submit.pSignalSemaphores = &Finished[ImageIndex];
  check(vkResetFences(Device, 1, &Slot.Fence), "vkResetFences");
  check(vkQueueSubmit(Graphics, 1, &Submit, Slot.Fence), "vkQueueSubmit");
  ImageFences[ImageIndex] = Slot.Fence;
  VkPresentInfoKHR PresentInfo{VK_STRUCTURE_TYPE_PRESENT_INFO_KHR};
  PresentInfo.waitSemaphoreCount = 1;
  PresentInfo.pWaitSemaphores = &Finished[ImageIndex];
  PresentInfo.swapchainCount = 1;
  PresentInfo.pSwapchains = &Swapchain;
  PresentInfo.pImageIndices = &ImageIndex;
  const auto Result = vkQueuePresentKHR(Present, &PresentInfo);
  Current = (Current + 1) % static_cast<uint32_t>(Slots.size());
  if (Result == VK_ERROR_OUT_OF_DATE_KHR || Result == VK_SUBOPTIMAL_KHR)
    Dirty = true;
  else
    check(Result, "vkQueuePresentKHR");
}
} // namespace tengine::renderer::detail

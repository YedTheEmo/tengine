#include "RendererInternal.h"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <limits>

namespace tengine::renderer::detail {
void check(VkResult Result, const char *Operation) {
  if (Result != VK_SUCCESS)
    throw Failure{makeError(std::string("tengine: ") + Operation + " failed (" +
                            std::to_string(Result) + ")")};
}

bool finite(std::span<const float> Values) {
  return std::all_of(Values.begin(), Values.end(),
                     [](float Value) { return std::isfinite(Value); });
}

math::Matrix4 normalMatrix(const math::Matrix4 &Matrix) {
  const auto &M = Matrix.Elements;
  if (!math::isFinite(Matrix) || M[3] != 0 || M[7] != 0 || M[11] != 0 ||
      M[15] != 1)
    throw Failure{
        makeError("tengine: drawing requires a finite affine placement")};

  // Transform normals with transpose(inverse(M)), including nonuniform scale.
  const auto Inverse = take(math::inverse(Matrix));
  math::Matrix4 Result;
  for (unsigned Row = 0; Row < 4; ++Row)
    for (unsigned Column = 0; Column < 4; ++Column)
      Result.Elements[Column * 4 + Row] = Inverse.Elements[Row * 4 + Column];
  return Result;
}

Buffer::~Buffer() {
  if (Handle)
    vkDestroyBuffer(Device, Handle, nullptr);
  if (Memory)
    vkFreeMemory(Device, Memory, nullptr);
}

void Buffer::write(const void *Data, size_t Bytes) {
  if (Bytes > Size)
    throw Failure{makeError("tengine: GPU buffer write exceeds capacity")};
  if (!Bytes)
    return;
  void *Mapped = nullptr;
  check(vkMapMemory(Device, Memory, 0, Bytes, 0, &Mapped), "vkMapMemory");
  std::memcpy(Mapped, Data, Bytes);
  vkUnmapMemory(Device, Memory);
}

Image::~Image() {
  if (View)
    vkDestroyImageView(Device, View, nullptr);
  if (Handle)
    vkDestroyImage(Device, Handle, nullptr);
  if (Memory)
    vkFreeMemory(Device, Memory, nullptr);
}

Texture::~Texture() {
  if (Pool)
    vkDestroyDescriptorPool(Device, Pool, nullptr);
  if (Sampler)
    vkDestroySampler(Device, Sampler, nullptr);
}

Shader::~Shader() {
  if (Module)
    vkDestroyShaderModule(Device, Module, nullptr);
}

uint32_t Backend::memoryType(uint32_t Mask, VkMemoryPropertyFlags Flags) {
  VkPhysicalDeviceMemoryProperties Properties{};
  vkGetPhysicalDeviceMemoryProperties(Physical, &Properties);
  for (uint32_t I = 0; I < Properties.memoryTypeCount; ++I)
    if ((Mask & (1u << I)) &&
        (Properties.memoryTypes[I].propertyFlags & Flags) == Flags)
      return I;
  throw Failure{makeError("tengine: device lacks a required memory type")};
}

std::unique_ptr<Buffer> Backend::buffer(VkDeviceSize Size,
                                        VkBufferUsageFlags Usage,
                                        VkMemoryPropertyFlags Flags) {
  auto Value = std::make_unique<Buffer>();
  Value->Device = Device;
  Value->Size = std::max<VkDeviceSize>(Size, 16);
  VkBufferCreateInfo Info{VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO};
  Info.size = Value->Size;
  Info.usage = Usage;
  Info.sharingMode = VK_SHARING_MODE_EXCLUSIVE;
  check(vkCreateBuffer(Device, &Info, nullptr, &Value->Handle),
        "vkCreateBuffer");
  VkMemoryRequirements Requirements{};
  vkGetBufferMemoryRequirements(Device, Value->Handle, &Requirements);
  VkMemoryAllocateInfo Allocate{VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO};
  Allocate.allocationSize = Requirements.size;
  Allocate.memoryTypeIndex = memoryType(Requirements.memoryTypeBits, Flags);
  check(vkAllocateMemory(Device, &Allocate, nullptr, &Value->Memory),
        "vkAllocateMemory");
  check(vkBindBufferMemory(Device, Value->Handle, Value->Memory, 0),
        "vkBindBufferMemory");
  return Value;
}

std::unique_ptr<Image> Backend::image(uint32_t Width, uint32_t Height,
                                      VkFormat Format, VkImageUsageFlags Usage,
                                      VkImageAspectFlags Aspect,
                                      uint32_t MipLevels) {
  auto Value = std::make_unique<Image>();
  Value->Device = Device;
  Value->MipLevels = MipLevels;
  VkImageCreateInfo Info{VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO};
  Info.imageType = VK_IMAGE_TYPE_2D;
  Info.format = Format;
  Info.extent = {Width, Height, 1};
  Info.mipLevels = MipLevels;
  Info.arrayLayers = 1;
  Info.samples = VK_SAMPLE_COUNT_1_BIT;
  Info.tiling = VK_IMAGE_TILING_OPTIMAL;
  Info.usage = Usage;
  Info.sharingMode = VK_SHARING_MODE_EXCLUSIVE;
  check(vkCreateImage(Device, &Info, nullptr, &Value->Handle), "vkCreateImage");
  VkMemoryRequirements Requirements{};
  vkGetImageMemoryRequirements(Device, Value->Handle, &Requirements);
  VkMemoryAllocateInfo Allocate{VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO};
  Allocate.allocationSize = Requirements.size;
  Allocate.memoryTypeIndex = memoryType(Requirements.memoryTypeBits,
                                        VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT);
  check(vkAllocateMemory(Device, &Allocate, nullptr, &Value->Memory),
        "vkAllocateMemory");
  check(vkBindImageMemory(Device, Value->Handle, Value->Memory, 0),
        "vkBindImageMemory");
  VkImageViewCreateInfo View{VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO};
  View.image = Value->Handle;
  View.viewType = VK_IMAGE_VIEW_TYPE_2D;
  View.format = Format;
  View.subresourceRange = {Aspect, 0, MipLevels, 0, 1};
  check(vkCreateImageView(Device, &View, nullptr, &Value->View),
        "vkCreateImageView");
  return Value;
}

void Backend::immediate(const std::function<void(VkCommandBuffer)> &Record) {
  VkCommandBuffer Command = VK_NULL_HANDLE;
  VkFence Fence = VK_NULL_HANDLE;
  VkCommandBufferAllocateInfo Allocate{
      VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO};
  Allocate.commandPool = UploadPool;
  Allocate.level = VK_COMMAND_BUFFER_LEVEL_PRIMARY;
  Allocate.commandBufferCount = 1;
  check(vkAllocateCommandBuffers(Device, &Allocate, &Command),
        "vkAllocateCommandBuffers");
  try {
    VkFenceCreateInfo FenceInfo{VK_STRUCTURE_TYPE_FENCE_CREATE_INFO};
    check(vkCreateFence(Device, &FenceInfo, nullptr, &Fence), "vkCreateFence");
    VkCommandBufferBeginInfo Begin{VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO};
    Begin.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
    check(vkBeginCommandBuffer(Command, &Begin), "vkBeginCommandBuffer");
    Record(Command);
    check(vkEndCommandBuffer(Command), "vkEndCommandBuffer");
    VkSubmitInfo Submit{VK_STRUCTURE_TYPE_SUBMIT_INFO};
    Submit.commandBufferCount = 1;
    Submit.pCommandBuffers = &Command;
    check(vkQueueSubmit(Graphics, 1, &Submit, Fence), "vkQueueSubmit(upload)");
    check(vkWaitForFences(Device, 1, &Fence, VK_TRUE, UINT64_MAX),
          "vkWaitForFences(upload)");
  } catch (...) {
    if (Device)
      vkDeviceWaitIdle(Device);
    if (Fence)
      vkDestroyFence(Device, Fence, nullptr);
    vkFreeCommandBuffers(Device, UploadPool, 1, &Command);
    throw;
  }
  vkDestroyFence(Device, Fence, nullptr);
  vkFreeCommandBuffers(Device, UploadPool, 1, &Command);
}

std::unique_ptr<Image> Backend::upload(const assets::ImageData &Data) {
  require(assets::validate(Data));
  VkPhysicalDeviceProperties Properties{};
  vkGetPhysicalDeviceProperties(Physical, &Properties);
  if (Data.Width > Properties.limits.maxImageDimension2D ||
      Data.Height > Properties.limits.maxImageDimension2D)
    throw Failure{makeError("tengine: texture exceeds device dimensions")};
  auto Staging = buffer(Data.RGBA.size(), VK_BUFFER_USAGE_TRANSFER_SRC_BIT,
                        VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT |
                            VK_MEMORY_PROPERTY_HOST_COHERENT_BIT);
  Staging->write(Data.RGBA.data(), Data.RGBA.size());
  VkFormatProperties FormatProps{};
  vkGetPhysicalDeviceFormatProperties(Physical, VK_FORMAT_R8G8B8A8_SRGB,
                                      &FormatProps);
  constexpr VkFormatFeatureFlags BlitFeatures =
      VK_FORMAT_FEATURE_BLIT_SRC_BIT | VK_FORMAT_FEATURE_BLIT_DST_BIT |
      VK_FORMAT_FEATURE_SAMPLED_IMAGE_FILTER_LINEAR_BIT;
  const bool CanBlit =
      (FormatProps.optimalTilingFeatures & BlitFeatures) == BlitFeatures;
  const uint32_t MipLevels =
      CanBlit ? static_cast<uint32_t>(
                    std::floor(std::log2(std::max(Data.Width, Data.Height)))) +
                    1u
              : 1u;
  auto Value =
      image(Data.Width, Data.Height, VK_FORMAT_R8G8B8A8_SRGB,
            VK_IMAGE_USAGE_TRANSFER_SRC_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT |
                VK_IMAGE_USAGE_SAMPLED_BIT,
            VK_IMAGE_ASPECT_COLOR_BIT, MipLevels);
  immediate([&](VkCommandBuffer Command) {
    VkImageMemoryBarrier Barrier{VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER};
    Barrier.oldLayout = VK_IMAGE_LAYOUT_UNDEFINED;
    Barrier.newLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
    Barrier.srcQueueFamilyIndex = Barrier.dstQueueFamilyIndex =
        VK_QUEUE_FAMILY_IGNORED;
    Barrier.image = Value->Handle;
    Barrier.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, MipLevels, 0, 1};
    Barrier.dstAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
    vkCmdPipelineBarrier(Command, VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT,
                         VK_PIPELINE_STAGE_TRANSFER_BIT, 0, 0, nullptr, 0,
                         nullptr, 1, &Barrier);
    VkBufferImageCopy Copy{};
    Copy.imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
    Copy.imageExtent = {Data.Width, Data.Height, 1};
    vkCmdCopyBufferToImage(Command, Staging->Handle, Value->Handle,
                           VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &Copy);

    int32_t MipWidth = static_cast<int32_t>(Data.Width);
    int32_t MipHeight = static_cast<int32_t>(Data.Height);
    Barrier.subresourceRange.levelCount = 1;
    for (uint32_t I = 1; I < MipLevels; ++I) {
      Barrier.subresourceRange.baseMipLevel = I - 1;
      Barrier.oldLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
      Barrier.newLayout = VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL;
      Barrier.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
      Barrier.dstAccessMask = VK_ACCESS_TRANSFER_READ_BIT;
      vkCmdPipelineBarrier(Command, VK_PIPELINE_STAGE_TRANSFER_BIT,
                           VK_PIPELINE_STAGE_TRANSFER_BIT, 0, 0, nullptr, 0,
                           nullptr, 1, &Barrier);

      const int32_t NextWidth = std::max(1, MipWidth / 2);
      const int32_t NextHeight = std::max(1, MipHeight / 2);
      VkImageBlit Blit{};
      Blit.srcOffsets[0] = {0, 0, 0};
      Blit.srcOffsets[1] = {MipWidth, MipHeight, 1};
      Blit.srcSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, I - 1, 0, 1};
      Blit.dstOffsets[0] = {0, 0, 0};
      Blit.dstOffsets[1] = {NextWidth, NextHeight, 1};
      Blit.dstSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, I, 0, 1};
      vkCmdBlitImage(Command, Value->Handle,
                     VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, Value->Handle,
                     VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &Blit,
                     VK_FILTER_LINEAR);

      Barrier.oldLayout = VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL;
      Barrier.newLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
      Barrier.srcAccessMask = VK_ACCESS_TRANSFER_READ_BIT;
      Barrier.dstAccessMask = VK_ACCESS_SHADER_READ_BIT;
      vkCmdPipelineBarrier(Command, VK_PIPELINE_STAGE_TRANSFER_BIT,
                           VK_PIPELINE_STAGE_VERTEX_SHADER_BIT |
                               VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT,
                           0, 0, nullptr, 0, nullptr, 1, &Barrier);
      MipWidth = NextWidth;
      MipHeight = NextHeight;
    }

    Barrier.subresourceRange.baseMipLevel = MipLevels - 1;
    Barrier.oldLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
    Barrier.newLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
    Barrier.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
    Barrier.dstAccessMask = VK_ACCESS_SHADER_READ_BIT;
    vkCmdPipelineBarrier(Command, VK_PIPELINE_STAGE_TRANSFER_BIT,
                         VK_PIPELINE_STAGE_VERTEX_SHADER_BIT |
                             VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT,
                         0, 0, nullptr, 0, nullptr, 1, &Barrier);
  });
  return Value;
}

std::unique_ptr<Texture>
Backend::texture(const Image &Source, const assets::TextureOptions &Options) {
  auto Value = std::make_unique<Texture>();
  Value->Device = Device;
  auto Filter = [](assets::TextureFilter F) {
    if (F != assets::TextureFilter::Nearest &&
        F != assets::TextureFilter::Linear)
      throw Failure{makeError("tengine: invalid texture filter")};
    return F == assets::TextureFilter::Nearest ? VK_FILTER_NEAREST
                                               : VK_FILTER_LINEAR;
  };
  auto Wrap = [](assets::TextureWrap W) {
    switch (W) {
    case assets::TextureWrap::Repeat:
      return VK_SAMPLER_ADDRESS_MODE_REPEAT;
    case assets::TextureWrap::ClampToEdge:
      return VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
    case assets::TextureWrap::MirroredRepeat:
      return VK_SAMPLER_ADDRESS_MODE_MIRRORED_REPEAT;
    }
    throw Failure{makeError("tengine: invalid texture wrap")};
  };
  VkSamplerCreateInfo Sampler{VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO};
  Sampler.minFilter = Filter(Options.Minification);
  Sampler.magFilter = Filter(Options.Magnification);
  Sampler.mipmapMode = Options.Minification == assets::TextureFilter::Nearest
                           ? VK_SAMPLER_MIPMAP_MODE_NEAREST
                           : VK_SAMPLER_MIPMAP_MODE_LINEAR;
  Sampler.minLod = 0.0f;
  Sampler.maxLod = Options.Mipmaps && Source.MipLevels > 0
                       ? static_cast<float>(Source.MipLevels - 1)
                       : 0.0f;
  Sampler.addressModeU = Wrap(Options.U);
  Sampler.addressModeV = Wrap(Options.V);
  Sampler.addressModeW = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
  check(vkCreateSampler(Device, &Sampler, nullptr, &Value->Sampler),
        "vkCreateSampler");
  const VkDescriptorPoolSize Sizes[]{{VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE, 1},
                                     {VK_DESCRIPTOR_TYPE_SAMPLER, 1}};
  VkDescriptorPoolCreateInfo Pool{
      VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO};
  Pool.maxSets = 1;
  Pool.poolSizeCount = 2;
  Pool.pPoolSizes = Sizes;
  check(vkCreateDescriptorPool(Device, &Pool, nullptr, &Value->Pool),
        "vkCreateDescriptorPool");
  VkDescriptorSetAllocateInfo Allocate{
      VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO};
  Allocate.descriptorPool = Value->Pool;
  Allocate.descriptorSetCount = 1;
  Allocate.pSetLayouts = &TextureLayout;
  check(vkAllocateDescriptorSets(Device, &Allocate, &Value->Set),
        "vkAllocateDescriptorSets");
  VkDescriptorImageInfo ImageInfo{VK_NULL_HANDLE, Source.View,
                                  VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL};
  VkDescriptorImageInfo SamplerInfo{Value->Sampler, VK_NULL_HANDLE,
                                    VK_IMAGE_LAYOUT_UNDEFINED};
  std::array<VkWriteDescriptorSet, 2> Writes{};
  for (unsigned I = 0; I < 2; ++I) {
    Writes[I].sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
    Writes[I].dstSet = Value->Set;
    Writes[I].dstBinding = I;
    Writes[I].descriptorCount = 1;
    Writes[I].descriptorType =
        I == 0 ? VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE : VK_DESCRIPTOR_TYPE_SAMPLER;
    Writes[I].pImageInfo = I == 0 ? &ImageInfo : &SamplerInfo;
  }
  vkUpdateDescriptorSets(Device, 2, Writes.data(), 0, nullptr);
  return Value;
}

std::unique_ptr<Shader> Backend::shader(std::span<const uint32_t> Words) {
  auto Value = std::make_unique<Shader>();
  Value->Device = Device;
  VkShaderModuleCreateInfo Info{VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO};
  Info.codeSize = Words.size_bytes();
  Info.pCode = Words.data();
  check(vkCreateShaderModule(Device, &Info, nullptr, &Value->Module),
        "vkCreateShaderModule");
  return Value;
}

std::unique_ptr<Mesh> Backend::mesh(const assets::MeshData &Data) {
  require(assets::validate(Data));
  auto Value = std::make_unique<Mesh>();
  auto Upload = [&](const void *Bytes, size_t Size, VkBufferUsageFlags Usage) {
    auto Staging = buffer(Size, VK_BUFFER_USAGE_TRANSFER_SRC_BIT,
                          VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT |
                              VK_MEMORY_PROPERTY_HOST_COHERENT_BIT);
    Staging->write(Bytes, Size);
    auto Destination = buffer(Size, Usage | VK_BUFFER_USAGE_TRANSFER_DST_BIT,
                              VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT);
    immediate([&](VkCommandBuffer Command) {
      VkBufferCopy Copy{0, 0, Size};
      vkCmdCopyBuffer(Command, Staging->Handle, Destination->Handle, 1, &Copy);
      VkBufferMemoryBarrier Barrier{VK_STRUCTURE_TYPE_BUFFER_MEMORY_BARRIER};
      Barrier.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
      Barrier.dstAccessMask =
          VK_ACCESS_VERTEX_ATTRIBUTE_READ_BIT | VK_ACCESS_INDEX_READ_BIT;
      Barrier.srcQueueFamilyIndex = Barrier.dstQueueFamilyIndex =
          VK_QUEUE_FAMILY_IGNORED;
      Barrier.buffer = Destination->Handle;
      Barrier.size = VK_WHOLE_SIZE;
      vkCmdPipelineBarrier(Command, VK_PIPELINE_STAGE_TRANSFER_BIT,
                           VK_PIPELINE_STAGE_VERTEX_INPUT_BIT, 0, 0, nullptr, 1,
                           &Barrier, 0, nullptr);
    });
    return Destination;
  };
  Value->VertexCount = static_cast<uint32_t>(Data.Vertices.size());
  Value->IndexCount = static_cast<uint32_t>(Data.Indices.size());
  Value->Vertices = Upload(Data.Vertices.data(),
                           Data.Vertices.size() * sizeof(assets::Vertex),
                           VK_BUFFER_USAGE_VERTEX_BUFFER_BIT);
  if (!Data.Indices.empty())
    Value->Indices =
        Upload(Data.Indices.data(), Data.Indices.size() * sizeof(uint32_t),
               VK_BUFFER_USAGE_INDEX_BUFFER_BIT);
  return Value;
}

void Backend::ensureBuffer(std::unique_ptr<Buffer> &Value, size_t Bytes,
                           VkBufferUsageFlags Usage) {
  if (!Value || Value->Size < Bytes)
    Value = buffer(Bytes, Usage,
                   VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT |
                       VK_MEMORY_PROPERTY_HOST_COHERENT_BIT);
}
} // namespace tengine::renderer::detail

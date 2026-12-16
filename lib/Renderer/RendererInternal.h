#ifndef TENGINE_LIB_RENDERER_RENDERERINTERNAL_H
#define TENGINE_LIB_RENDERER_RENDERERINTERNAL_H

#include "AssetInternals.h"
#include "tengine/Renderer/Renderer.h"

#include <vulkan/vulkan.h>

#include <array>
#include <compare>
#include <cstddef>
#include <functional>
#include <map>
#include <span>
#include <string>
#include <vector>

namespace tengine::renderer::detail {
class DrawAccess {
public:
  static std::array<float, 2> canvas(const Draw2D &Draw, size_t Index) {
    return Draw.CommandCanvases[Index];
  }
};

struct Failure {
  Error Value;
};

inline void require(Error Value) {
  if (Value)
    throw Failure{std::move(Value)};
}

template <typename T> T take(Expected<T> Value) {
  if (!Value)
    throw Failure{Value.takeError()};
  return std::move(*Value);
}

void check(VkResult Result, const char *Operation);
bool finite(std::span<const float> Values);
math::Matrix4 normalMatrix(const math::Matrix4 &Matrix);
std::span<const uint32_t> surfaceVertex();
std::span<const uint32_t> surfaceFragment();
std::span<const uint32_t> compositeVertex();
std::span<const uint32_t> compositeFragment();
std::span<const uint32_t> quadVertex();
std::span<const uint32_t> quadFragment();
std::span<const uint32_t> shadowVertex();
std::span<const uint32_t> shadowFragment();
std::span<const uint32_t> skyVertex();
std::span<const uint32_t> skyFragment();
std::span<const uint32_t> postVertex();
std::span<const uint32_t> postFragment();

struct Buffer {
  VkDevice Device = VK_NULL_HANDLE;
  VkBuffer Handle = VK_NULL_HANDLE;
  VkDeviceMemory Memory = VK_NULL_HANDLE;
  VkDeviceSize Size = 0;
  ~Buffer();
  void write(const void *Data, size_t Bytes);
};

struct Image {
  VkDevice Device = VK_NULL_HANDLE;
  VkImage Handle = VK_NULL_HANDLE;
  VkDeviceMemory Memory = VK_NULL_HANDLE;
  VkImageView View = VK_NULL_HANDLE;
  uint32_t MipLevels = 1;
  ~Image();
};

struct Texture {
  VkDevice Device = VK_NULL_HANDLE;
  VkSampler Sampler = VK_NULL_HANDLE;
  VkDescriptorPool Pool = VK_NULL_HANDLE;
  VkDescriptorSet Set = VK_NULL_HANDLE;
  assets::ImageHandle Source;
  ~Texture();
};

struct Mesh {
  std::unique_ptr<Buffer> Vertices;
  std::unique_ptr<Buffer> Indices;
  uint32_t VertexCount = 0;
  uint32_t IndexCount = 0;
};

struct Shader {
  VkDevice Device = VK_NULL_HANDLE;
  VkShaderModule Module = VK_NULL_HANDLE;
  ~Shader();
};

struct Globals {
  math::Matrix4 ViewProjection;
  math::Matrix4 InverseViewProjection;
  math::Matrix4 LightViewProjection;
  std::array<float, 4> Camera{};
  std::array<float, 4> LightDirection{};
  std::array<float, 4> LightColor{};
  std::array<float, 4> AmbientColor{};
  std::array<std::array<float, 4>, 3> Bands{};
  std::array<float, 4> Parameters{};
  std::array<float, 4> OutlineColor{};
  std::array<float, 4> Shadow{};
  std::array<float, 4> SkyTop{};
  std::array<float, 4> SkyHorizon{};
  std::array<float, 4> SkyBottom{};
  std::array<float, 4> FogColor{};
  std::array<float, 4> FogDistance{};
  std::array<uint32_t, 4> Info{};
  std::array<uint32_t, 4> SkyInfo{};
};

struct PointLightRecord {
  std::array<float, 4> PositionRadius{};
  std::array<float, 4> ColorIntensity{};
  std::array<int32_t, 4> Shadow{-1, 0, 0, 0};
};

struct SpotLightRecord {
  std::array<float, 4> PositionRange{};
  std::array<float, 4> DirectionInnerCos{};
  std::array<float, 4> ColorIntensity{};
  std::array<float, 4> Cone{};
  std::array<int32_t, 4> Shadow{-1, 0, 0, 0};
};

struct LocalShadowRecord {
  math::Matrix4 ViewProjection;
  std::array<float, 4> AtlasRect{};
};

struct Record {
  math::Matrix4 Model;
  math::Matrix4 ShadowModel;
  math::Matrix4 NormalMatrix;
  std::array<float, 4> Tint{1, 1, 1, 1};
  std::array<float, 4> UVRect{0, 0, 1, 1};
  std::array<float, 4> LightingNormal{};
  std::array<uint32_t, 4> Flags{};
};

struct QuadVertexData {
  std::array<float, 2> Position;
  std::array<float, 2> UV;
  Color Tint;
};

static_assert(sizeof(Record) == 256);
static_assert(sizeof(Environment) == 32);
static_assert(sizeof(QuadVertexData) == 32);
static_assert(sizeof(assets::Vertex) == 32);
static_assert(sizeof(Globals) == 464);
static_assert(sizeof(PointLightRecord) == 48);
static_assert(sizeof(SpotLightRecord) == 80);
static_assert(sizeof(LocalShadowRecord) == 80);
static_assert(offsetof(Environment, RealTime) == 8);
static_assert(offsetof(Environment, FrameIndex) == 12);
static_assert(offsetof(Environment, Pointer) == 16);
static_assert(offsetof(Environment, Custom) == 24);
static_assert(offsetof(Record, Tint) == 192);
static_assert(offsetof(Record, Flags) == 240);

struct Slot {
  VkCommandPool Pool = VK_NULL_HANDLE;
  VkCommandBuffer Command = VK_NULL_HANDLE;
  VkFence Fence = VK_NULL_HANDLE;
  VkSemaphore Acquired = VK_NULL_HANDLE;
  VkDescriptorPool Descriptors = VK_NULL_HANDLE;
  VkDescriptorSet SceneSet = VK_NULL_HANDLE;
  VkDescriptorSet QuadSet = VK_NULL_HANDLE;
  VkDescriptorSet CompositeSet = VK_NULL_HANDLE;
  VkDescriptorSet SkySet = VK_NULL_HANDLE;
  VkDescriptorSet PostSet = VK_NULL_HANDLE;
  std::unique_ptr<Buffer> GlobalBuffer, Records, PointLightBuffer,
      SpotLightBuffer, LocalShadowBuffer, EnvironmentBuffer, QuadVertices;
  std::array<std::unique_ptr<Image>, 4> Attachments;
  VkFramebuffer CelFramebuffer = VK_NULL_HANDLE;
  std::unique_ptr<Image> PostImage;
  VkFramebuffer CompositeFramebuffer = VK_NULL_HANDLE;
  std::unique_ptr<Image> ShadowImage;
  VkFramebuffer ShadowFramebuffer = VK_NULL_HANDLE;
  std::unique_ptr<Image> LocalShadowImage;
  VkFramebuffer LocalShadowFramebuffer = VK_NULL_HANDLE;
};

class Backend {
public:
  platform::window::Window &Window;
  VkInstance Instance = VK_NULL_HANDLE;
  VkDebugUtilsMessengerEXT Debug = VK_NULL_HANDLE;
  VkSurfaceKHR Surface = VK_NULL_HANDLE;
  VkPhysicalDevice Physical = VK_NULL_HANDLE;
  VkDevice Device = VK_NULL_HANDLE;
  uint32_t GraphicsFamily = 0;
  uint32_t PresentFamily = 0;
  VkQueue Graphics = VK_NULL_HANDLE;
  VkQueue Present = VK_NULL_HANDLE;
  VkCommandPool UploadPool = VK_NULL_HANDLE;
  VkSwapchainKHR Swapchain = VK_NULL_HANDLE;
  VkFormat Format = VK_FORMAT_UNDEFINED;
  VkFormat DepthFormat = VK_FORMAT_UNDEFINED;
  VkExtent2D Extent{};
  VkRenderPass CelPass = VK_NULL_HANDLE;
  VkRenderPass ShadowPass = VK_NULL_HANDLE;
  VkRenderPass CompositePass = VK_NULL_HANDLE;
  VkRenderPass OutputPass = VK_NULL_HANDLE;
  VkSampler ShadowSampler = VK_NULL_HANDLE;
  VkSampler PostSampler = VK_NULL_HANDLE;
  VkDescriptorSetLayout SceneLayout = VK_NULL_HANDLE;
  VkDescriptorSetLayout QuadLayout = VK_NULL_HANDLE;
  VkDescriptorSetLayout TextureLayout = VK_NULL_HANDLE;
  VkDescriptorSetLayout CompositeLayout = VK_NULL_HANDLE;
  VkDescriptorSetLayout SkySetLayout = VK_NULL_HANDLE;
  std::vector<VkImage> SwapImages;
  std::vector<VkImageView> SwapViews;
  std::vector<VkFramebuffer> Framebuffers;
  std::vector<VkSemaphore> Finished;
  std::vector<VkFence> ImageFences;
  std::array<Slot, 2> Slots;
  uint32_t Current = 0;
  bool Dirty = true;
  bool Broken = false;
  uint64_t Generation = 0;

  explicit Backend(platform::window::Window &Window) : Window(Window) {}

  ~Backend();
  void initialize(bool Validation);
  bool prepare();
  void idle();
  std::unique_ptr<Buffer> buffer(VkDeviceSize Size, VkBufferUsageFlags Usage,
                                 VkMemoryPropertyFlags MemoryFlags);
  std::unique_ptr<Image> image(uint32_t Width, uint32_t Height, VkFormat Format,
                               VkImageUsageFlags Usage,
                               VkImageAspectFlags Aspect,
                               uint32_t MipLevels = 1);
  std::unique_ptr<Image> upload(const assets::ImageData &Data);
  std::unique_ptr<Texture> texture(const Image &Source,
                                   const assets::TextureOptions &Options);
  std::unique_ptr<Shader> shader(std::span<const uint32_t> Words);
  std::unique_ptr<Mesh> mesh(const assets::MeshData &Data);
  void immediate(const std::function<void(VkCommandBuffer)> &Record);
  void ensureBuffer(std::unique_ptr<Buffer> &Value, size_t Bytes,
                    VkBufferUsageFlags Usage);
  void updateSlot(Slot &Slot);
  bool acquire(uint32_t &Index);
  void submit(uint32_t ImageIndex);

private:
  uint32_t memoryType(uint32_t Mask, VkMemoryPropertyFlags Flags);
  void createInstance(bool Validation);
  void selectDevice();
  void createDevice();
  void createLayouts();
  void createPasses();
  void createSlots();
  void createSwapchain();
  void destroySwapchain();
  void destroyAttachments(Slot &Slot);
};

using Identity = assets::detail::AssetIdentity;
using RenderAsset = assets::detail::RenderAsset;
using AssetAccess = assets::detail::AssetAccess;

struct ResourceKey {
  size_t Type;
  Identity ID;
  auto operator<=>(const ResourceKey &) const = default;
};

class Resources {
public:
  Backend &GPU;
  assets::AssetManager &Assets;
  std::map<Identity, std::unique_ptr<Image>> Images;
  std::map<Identity, std::unique_ptr<Mesh>> Meshes;
  std::map<Identity, std::unique_ptr<Texture>> Textures;
  std::map<Identity, std::unique_ptr<Shader>> Shaders;
  std::unique_ptr<Image> WhiteImage;
  std::unique_ptr<Texture> White;
  std::unique_ptr<Mesh> SpriteQuad;

  Resources(Backend &GPU, assets::AssetManager &Assets)
      : GPU(GPU), Assets(Assets) {}

  void initialize();
  std::vector<RenderAsset> scopeResources(const assets::AssetScope &Scope);
  void sceneDependencies(const scene::Scene &Scene,
                         std::vector<RenderAsset> &SceneResources);
  assets::LoadProgress prepare(std::vector<RenderAsset> RequestedResources);
  Mesh &mesh(assets::MeshHandle Handle);
  Texture &texture(assets::TextureHandle Handle);
  Shader &shader(assets::ShaderHandle Handle);
  bool owns(assets::ScopeID Scope) const;
  void release(assets::ScopeID Scope);

private:
  void dependencies(const RenderAsset &Resource,
                    std::map<ResourceKey, RenderAsset> &Dependencies);
};

using ProgramKey = std::array<Identity, 2>;

class Pipelines {
public:
  Backend &GPU;
  Resources &Assets;
  VkPipelineLayout SurfaceLayout = VK_NULL_HANDLE;
  VkPipelineLayout ShadowLayout = VK_NULL_HANDLE;
  VkPipelineLayout OverlayLayout = VK_NULL_HANDLE;
  VkPipelineLayout CompositeLayout = VK_NULL_HANDLE;
  VkPipelineLayout SkyLayout = VK_NULL_HANDLE;
  VkPipeline Surface = VK_NULL_HANDLE;
  VkPipeline SurfaceBlend = VK_NULL_HANDLE;
  VkPipeline Shadow = VK_NULL_HANDLE;
  VkPipeline Composite = VK_NULL_HANDLE;
  VkPipeline Quad = VK_NULL_HANDLE;
  VkPipeline QuadComposite = VK_NULL_HANDLE;
  VkPipeline Sky = VK_NULL_HANDLE;
  VkPipeline Post = VK_NULL_HANDLE;
  std::map<ProgramKey, VkPipeline> Custom;
  std::map<ProgramKey, VkPipeline> CustomComposite;
  std::map<ProgramKey, VkPipeline> CustomSky;
  std::map<ProgramKey, VkPipeline> CustomPost;
  uint64_t Generation = 0;
  std::array<std::unique_ptr<Shader>, 12> Builtin;

  Pipelines(Backend &GPU, Resources &Assets) : GPU(GPU), Assets(Assets) {}

  ~Pipelines();
  void initialize();
  void refresh();
  VkPipeline program(const ShaderProgram &Program, bool Composite = false);
  VkPipeline skyProgram(const ShaderProgram &Program);
  VkPipeline postProgram(const ShaderProgram &Program);
  void release(assets::ScopeID Scope);

private:
  void clear();
  VkPipeline pipeline(VkShaderModule Vertex, VkShaderModule Fragment,
                      VkPipelineLayout Layout, VkRenderPass Pass,
                      unsigned Kind);
};

struct WorldItem {
  Mesh *Geometry;
  Texture *Surface;
  Record Data;
  bool AlphaBlend = false;
  float CameraDistanceSq = 0;
};

struct OverlayItem {
  VkPipeline Pipeline;
  VkDescriptorSet Texture;
  VkRect2D Clip;
  uint32_t FirstVertex;
};

inline constexpr uint32_t ShadowMapResolution = 2048;
inline constexpr uint32_t LocalShadowAtlasGrid = 4;
inline constexpr uint32_t LocalShadowTileSize =
    ShadowMapResolution / LocalShadowAtlasGrid;
inline constexpr uint32_t MaxLocalShadowTiles =
    LocalShadowAtlasGrid * LocalShadowAtlasGrid;

struct DrawPushData {
  uint32_t Index = 0;
  uint32_t ShadowIndex = 0;
};

struct LocalLightSetup {
  std::vector<PointLightRecord> PointLights;
  std::vector<SpotLightRecord> SpotLights;
  std::vector<LocalShadowRecord> Shadows;
};

std::vector<WorldItem> world(const Frame &Frame, Resources &Resources);
LocalLightSetup localLights(const Frame &Frame);
std::vector<OverlayItem> overlay(const Frame &Frame, Resources &Resources,
                                 Pipelines &Programs,
                                 std::vector<QuadVertexData> &Vertices,
                                 size_t &PrePostItems);
Globals globals(const Frame &Frame, VkExtent2D Extent);
void recordShadow(Backend &GPU, Pipelines &Programs, Slot &Slot,
                  std::span<const WorldItem> Items);
void recordLocalShadows(Backend &GPU, Pipelines &Programs, Slot &Slot,
                        std::span<const WorldItem> Items,
                        uint32_t TileCount);
void recordWorld(Backend &GPU, Pipelines &Programs, Slot &Slot,
                 std::span<const WorldItem> Items);
void recordOverlay(Backend &GPU, Pipelines &Programs, Slot &Slot,
                   std::span<const OverlayItem> Items);
} // namespace tengine::renderer::detail

#endif // TENGINE_LIB_RENDERER_RENDERERINTERNAL_H

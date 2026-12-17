#include "RendererInternal.h"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <exception>
#include <type_traits>

namespace tengine::renderer {

template <typename F>
static auto guarded(F &&Function) -> decltype(Function()) {
  try {
    return Function();
  } catch (const detail::Failure &Failure) {
    return Failure.Value;
  } catch (const std::exception &Failure) {
    return makeError(std::string("tengine: renderer: ") + Failure.what());
  }
}

struct Renderer::Impl {
  std::unique_ptr<detail::Backend> GPU;
  std::unique_ptr<detail::Resources> Resources;
  std::unique_ptr<detail::Pipelines> Programs;
  renderer::Options Options;

  ~Impl() {
    if (GPU && GPU->Device)
      vkDeviceWaitIdle(GPU->Device);
  }
};

Renderer::Renderer(std::unique_ptr<Impl> State) : State(std::move(State)) {}

Renderer::~Renderer() = default;

Expected<std::unique_ptr<Renderer>>
Renderer::create(platform::window::Window &Window, assets::AssetManager &Assets,
                 const renderer::Options &Options) {
  return guarded([&]() -> Expected<std::unique_ptr<Renderer>> {
    detail::require(validate(Options.Cel));
    auto State = std::make_unique<Impl>();
    State->Options = Options;
    State->GPU = std::make_unique<detail::Backend>(Window);
    State->GPU->initialize(Options.Validation);
    State->Resources = std::make_unique<detail::Resources>(*State->GPU, Assets);
    State->Resources->initialize();
    State->Programs =
        std::make_unique<detail::Pipelines>(*State->GPU, *State->Resources);
    State->Programs->initialize();
    return std::unique_ptr<Renderer>(new Renderer(std::move(State)));
  });
}

Expected<bool> Renderer::prepareFrame() {
  return guarded([&]() -> Expected<bool> {
    const bool Drawable = State->GPU->prepare();
    if (Drawable)
      State->Programs->refresh();
    return Drawable;
  });
}

Expected<assets::LoadProgress>
Renderer::prepareResourcesNext(const assets::AssetScope &Resources) {
  return guarded([&]() -> Expected<assets::LoadProgress> {
    auto ScopeResources = State->Resources->scopeResources(Resources);
    return State->Resources->prepare(std::move(ScopeResources));
  });
}

Expected<assets::LoadProgress>
Renderer::prepareSceneNext(const scene::Scene &Scene,
                           const assets::AssetScope &Resources) {
  return guarded([&]() -> Expected<assets::LoadProgress> {
    auto SceneResources = State->Resources->scopeResources(Resources);
    State->Resources->sceneDependencies(Scene, SceneResources);
    return State->Resources->prepare(std::move(SceneResources));
  });
}

Error Renderer::drawScene(const scene::Scene &Scene, Frame &Frame,
                          float Interpolation) {
  return guarded([&]() -> Error {
    const auto Size = State->GPU->Window.drawableSize();
    if (!Size.Width || !Size.Height)
      return makeError(
          "tengine: cannot prepare scene drawing for a zero-sized drawable");
    const auto Camera = detail::take(
        Scene.cameraMatrices(Size.Width, Size.Height, Interpolation));
    const auto Objects = detail::take(Scene.snapshot(Interpolation));
    const auto Particles = detail::take(Scene.particleSnapshots(Interpolation));
    const auto Decals = detail::take(Scene.decalSnapshots());
    auto Commands = Frame.World;
    for (const auto &Object : Objects) {
      if (!Object.Visible)
        continue;
      std::visit(
          [&](auto Handle) {
            using T = decltype(Handle);
            if constexpr (std::is_same_v<T, assets::MeshHandle>) {
              detail::take(State->Resources->Assets.mesh(Handle));
              Commands.mesh({Handle, Object.WorldMatrix, Object.Material});
            } else if constexpr (std::is_same_v<T, assets::ModelHandle>) {
              detail::take(State->Resources->Assets.model(Handle));
              Commands.model({Handle, Object.WorldMatrix, Object.Model.Tint,
                              Object.Model.TextureOverride, Object.Model.Unlit,
                              Object.Model.Outlined});
            } else if constexpr (std::is_same_v<T, assets::SpriteHandle>) {
              detail::take(State->Resources->Assets.sprite(Handle));
              Commands.sprite({Handle, Object.WorldMatrix, Object.WorldRotation,
                               Object.Sprite.Playback.Frame,
                               Object.Sprite.Options});
            }
          },
          Object.Resource);
    }
    for (const auto &Particle : Particles) {
      detail::take(State->Resources->Assets.sprite(Particle.Sprite));
      Commands.sprite({Particle.Sprite, Particle.Placement,
                       Particle.FacingRotation, Particle.Frame,
                       Particle.Options});
    }
    for (const auto &Decal : Decals) {
      detail::take(State->Resources->Assets.sprite(Decal.Sprite));
      Commands.sprite({Decal.Sprite, Decal.Placement, Decal.FacingRotation,
                       Decal.Frame, Decal.Options});
    }
    Frame.World = std::move(Commands);
    Frame.View = Camera.View;
    Frame.ViewProjection = Camera.ViewProjection;
    Frame.CameraPosition = Camera.Position;
    Frame.Cel = State->Options.Cel;
    return Error::success();
  });
}

Error Renderer::present(const Frame &Frame) {
  return guarded([&]() -> Error {
    auto &GPU = *State->GPU;
    if (!GPU.prepare())
      return Error::success();
    State->Programs->refresh();
    if (!detail::finite(Frame.ClearColor))
      return makeError("tengine: non-finite frame clear color");

    // Build draw records from prepared resources before recording GPU commands.
    detail::require(validate(Frame.PostProcess));
    const auto Globals = detail::globals(Frame, GPU.Extent);
    const auto World = detail::world(Frame, *State->Resources);
    const auto LocalLights = detail::localLights(Frame);
    const auto &Lights = LocalLights.PointLights;
    const auto &Spots = LocalLights.SpotLights;
    const auto &LocalShadows = LocalLights.Shadows;
    const bool DrawSky =
        Frame.Sky.Mode != SkyMode::None || Frame.Sky.ProgramOverride;
    VkPipeline SkyPipeline = VK_NULL_HANDLE;
    detail::Texture *SkyTexture = nullptr;
    if (DrawSky) {
      SkyPipeline =
          Frame.Sky.ProgramOverride
              ? State->Programs->skyProgram(*Frame.Sky.ProgramOverride)
              : State->Programs->Sky;
      SkyTexture = &State->Resources->texture(Frame.Sky.Texture);
    }
    VkPipeline PostPipeline =
        Frame.PostProcess.ProgramOverride
            ? State->Programs->postProgram(*Frame.PostProcess.ProgramOverride)
            : State->Programs->Post;
    std::vector<detail::QuadVertexData> Vertices;
    size_t PrePostItems = 0;
    const auto Overlays = detail::overlay(
        Frame, *State->Resources, *State->Programs, Vertices, PrePostItems);
    auto Environment = Frame.ShaderEnvironment;
    Environment.Resolution = {static_cast<float>(GPU.Extent.width),
                              static_cast<float>(GPU.Extent.height)};
    if (!std::isfinite(Environment.RealTime) ||
        !detail::finite(Environment.Pointer) ||
        !detail::finite(Environment.Custom))
      return makeError("tengine: non-finite shader environment");

    // Wait for this frame slot before rewriting its buffers.
    auto &Slot = GPU.Slots[GPU.Current];
    detail::check(
        vkWaitForFences(GPU.Device, 1, &Slot.Fence, VK_TRUE, UINT64_MAX),
        "vkWaitForFences(frame)");
    VkPhysicalDeviceProperties Properties{};
    vkGetPhysicalDeviceProperties(GPU.Physical, &Properties);
    const auto RecordBytes =
        std::max<size_t>(World.size(), 1) * sizeof(detail::Record);
    if (RecordBytes > Properties.limits.maxStorageBufferRange)
      return makeError(
          "tengine: frame world records exceed device storage-buffer range");
    const auto LightBytes =
        std::max<size_t>(Lights.size(), 1) * sizeof(detail::PointLightRecord);
    if (LightBytes > Properties.limits.maxStorageBufferRange)
      return makeError(
          "tengine: frame point lights exceed device storage-buffer range");
    const auto SpotBytes =
        std::max<size_t>(Spots.size(), 1) * sizeof(detail::SpotLightRecord);
    if (SpotBytes > Properties.limits.maxStorageBufferRange)
      return makeError(
          "tengine: frame spot lights exceed device storage-buffer range");
    const auto LocalShadowBytes = std::max<size_t>(LocalShadows.size(), 1) *
                                  sizeof(detail::LocalShadowRecord);
    GPU.ensureBuffer(Slot.GlobalBuffer, sizeof(Globals),
                     VK_BUFFER_USAGE_UNIFORM_BUFFER_BIT);
    GPU.ensureBuffer(Slot.Records, RecordBytes,
                     VK_BUFFER_USAGE_STORAGE_BUFFER_BIT);
    GPU.ensureBuffer(Slot.PointLightBuffer, LightBytes,
                     VK_BUFFER_USAGE_STORAGE_BUFFER_BIT);
    GPU.ensureBuffer(Slot.SpotLightBuffer, SpotBytes,
                     VK_BUFFER_USAGE_STORAGE_BUFFER_BIT);
    GPU.ensureBuffer(Slot.LocalShadowBuffer, LocalShadowBytes,
                     VK_BUFFER_USAGE_STORAGE_BUFFER_BIT);
    GPU.ensureBuffer(Slot.EnvironmentBuffer, sizeof(Environment),
                     VK_BUFFER_USAGE_UNIFORM_BUFFER_BIT);
    GPU.ensureBuffer(Slot.QuadVertices,
                     Vertices.size() * sizeof(detail::QuadVertexData),
                     VK_BUFFER_USAGE_VERTEX_BUFFER_BIT);
    Slot.GlobalBuffer->write(&Globals, sizeof(Globals));
    Slot.PointLightBuffer->write(
        Lights.data(), Lights.size() * sizeof(detail::PointLightRecord));
    Slot.SpotLightBuffer->write(Spots.data(),
                                Spots.size() * sizeof(detail::SpotLightRecord));
    Slot.LocalShadowBuffer->write(LocalShadows.data(),
                                  LocalShadows.size() *
                                      sizeof(detail::LocalShadowRecord));
    Slot.EnvironmentBuffer->write(&Environment, sizeof(Environment));
    Slot.QuadVertices->write(Vertices.data(),
                             Vertices.size() * sizeof(detail::QuadVertexData));
    std::vector<detail::Record> Records;
    Records.reserve(World.size());
    for (const auto &Item : World)
      Records.push_back(Item.Data);
    Slot.Records->write(Records.data(),
                        Records.size() * sizeof(detail::Record));
    GPU.updateSlot(Slot);
    detail::check(vkResetCommandPool(GPU.Device, Slot.Pool, 0),
                  "vkResetCommandPool");

    uint32_t ImageIndex = 0;
    if (!GPU.acquire(ImageIndex))
      return Error::success();
    try {
      VkCommandBufferBeginInfo Begin{
          VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO};
      Begin.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
      detail::check(vkBeginCommandBuffer(Slot.Command, &Begin),
                    "vkBeginCommandBuffer");

      // Render shadow map and world attachments first; composite into PostImage.
      detail::recordShadow(GPU, *State->Programs, Slot, World);
      detail::recordLocalShadows(GPU, *State->Programs, Slot, World,
                                 static_cast<uint32_t>(LocalShadows.size()));
      detail::recordWorld(GPU, *State->Programs, Slot, World);
      VkClearValue Clear{};
      std::copy(Frame.ClearColor.begin(), Frame.ClearColor.end(),
                Clear.color.float32);
      const VkViewport Viewport{0,
                                0,
                                static_cast<float>(GPU.Extent.width),
                                static_cast<float>(GPU.Extent.height),
                                0,
                                1};
      const VkRect2D Scissor{{0, 0}, GPU.Extent};

      VkRenderPassBeginInfo Offscreen{VK_STRUCTURE_TYPE_RENDER_PASS_BEGIN_INFO};
      Offscreen.renderPass = GPU.CompositePass;
      Offscreen.framebuffer = Slot.CompositeFramebuffer;
      Offscreen.renderArea.extent = GPU.Extent;
      Offscreen.clearValueCount = 1;
      Offscreen.pClearValues = &Clear;
      vkCmdBeginRenderPass(Slot.Command, &Offscreen,
                           VK_SUBPASS_CONTENTS_INLINE);
      vkCmdSetViewport(Slot.Command, 0, 1, &Viewport);
      vkCmdSetScissor(Slot.Command, 0, 1, &Scissor);
      if (DrawSky) {
        vkCmdBindPipeline(Slot.Command, VK_PIPELINE_BIND_POINT_GRAPHICS,
                          SkyPipeline);
        const VkDescriptorSet SkySets[]{Slot.SkySet, SkyTexture->Set};
        vkCmdBindDescriptorSets(Slot.Command, VK_PIPELINE_BIND_POINT_GRAPHICS,
                                State->Programs->SkyLayout, 0, 2, SkySets, 0,
                                nullptr);
        vkCmdDraw(Slot.Command, 3, 1, 0, 0);
      }
      vkCmdBindPipeline(Slot.Command, VK_PIPELINE_BIND_POINT_GRAPHICS,
                        State->Programs->Composite);
      const VkDescriptorSet Sets[]{Slot.SceneSet, Slot.CompositeSet};
      vkCmdBindDescriptorSets(Slot.Command, VK_PIPELINE_BIND_POINT_GRAPHICS,
                              State->Programs->CompositeLayout, 0, 2, Sets, 0,
                              nullptr);
      vkCmdDraw(Slot.Command, 3, 1, 0, 0);
      detail::recordOverlay(GPU, *State->Programs, Slot,
                            std::span(Overlays).first(PrePostItems));
      vkCmdEndRenderPass(Slot.Command);

      VkRenderPassBeginInfo Output{VK_STRUCTURE_TYPE_RENDER_PASS_BEGIN_INFO};
      Output.renderPass = GPU.OutputPass;
      Output.framebuffer = GPU.Framebuffers[ImageIndex];
      Output.renderArea.extent = GPU.Extent;
      Output.clearValueCount = 1;
      Output.pClearValues = &Clear;
      vkCmdBeginRenderPass(Slot.Command, &Output, VK_SUBPASS_CONTENTS_INLINE);
      vkCmdSetViewport(Slot.Command, 0, 1, &Viewport);
      vkCmdSetScissor(Slot.Command, 0, 1, &Scissor);
      vkCmdBindPipeline(Slot.Command, VK_PIPELINE_BIND_POINT_GRAPHICS,
                        PostPipeline);
      const VkDescriptorSet PostSets[]{Slot.QuadSet, Slot.PostSet};
      vkCmdBindDescriptorSets(Slot.Command, VK_PIPELINE_BIND_POINT_GRAPHICS,
                              State->Programs->OverlayLayout, 0, 2, PostSets, 0,
                              nullptr);
      vkCmdDraw(Slot.Command, 3, 1, 0, 0);

      detail::recordOverlay(GPU, *State->Programs, Slot,
                            std::span(Overlays).subspan(PrePostItems));
      vkCmdEndRenderPass(Slot.Command);
      detail::check(vkEndCommandBuffer(Slot.Command), "vkEndCommandBuffer");
      GPU.submit(ImageIndex);
    } catch (...) {
      GPU.Broken = true;
      throw;
    }
    return Error::success();
  });
}

Error Renderer::releaseScope(assets::ScopeID Scope) {
  return guarded([&]() -> Error {
    if (!State->Resources->owns(Scope))
      return Error::success();
    State->GPU->idle();
    State->Programs->release(Scope);
    State->Resources->release(Scope);
    return Error::success();
  });
}

Error Renderer::waitIdle() {
  return guarded([&]() -> Error {
    State->GPU->idle();
    return Error::success();
  });
}
} // namespace tengine::renderer

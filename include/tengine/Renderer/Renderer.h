//==------------------------ Renderer.h - Rendering ------------------------==//
//
// Prepare graphics resources and draw frames.
//
//==------------------------------------------------------------------------==//

#ifndef TENGINE_RENDERER_RENDERER_H
#define TENGINE_RENDERER_RENDERER_H

#include "tengine/Assets/AssetManager.h"
#include "tengine/Platform/Window/Window.h"
#include "tengine/Renderer/Frame.h"
#include "tengine/Renderer/Options.h"
#include "tengine/Scene/Scene.h"

#include <memory>

namespace tengine::renderer {
class Renderer {
public:
  static Expected<std::unique_ptr<Renderer>>
  create(platform::window::Window &Window, assets::AssetManager &Assets,
         const Options &Options = {});
  ~Renderer();
  Renderer(const Renderer &) = delete;
  Renderer &operator=(const Renderer &) = delete;

  Expected<bool> prepareFrame();
  Expected<assets::LoadProgress>
  prepareResourcesNext(const assets::AssetScope &Resources);
  Expected<assets::LoadProgress>
  prepareSceneNext(const scene::Scene &Scene,
                   const assets::AssetScope &Resources);

  Error drawScene(const scene::Scene &Scene, Frame &Frame, float Interpolation);
  Error present(const Frame &Frame);

  Error releaseScope(assets::ScopeID Scope);
  Error waitIdle();

private:
  struct Impl;
  explicit Renderer(std::unique_ptr<Impl> State);
  std::unique_ptr<Impl> State;
};
} // namespace tengine::renderer

#endif // TENGINE_RENDERER_RENDERER_H

//==------------------ RenderContext.h - Rendering access ------------------==//
//
// Add drawing commands and inspect render timing.
//
//==------------------------------------------------------------------------==//

#ifndef TENGINE_APPLICATION_RENDERCONTEXT_H
#define TENGINE_APPLICATION_RENDERCONTEXT_H

#include "tengine/Application/AudioPlayback.h"
#include "tengine/Application/DisplayState.h"
#include "tengine/Application/Requests.h"
#include "tengine/Application/Settings/Settings.h"
#include "tengine/Assets/AssetManager.h"
#include "tengine/Persistence/Persistence.h"
#include "tengine/Platform/Input/Actions.h"
#include "tengine/Presentation/Widgets/Widgets.h"
#include "tengine/Renderer/Render2D/Draw2D.h"
#include "tengine/Renderer/Render3D/CelStyle.h"
#include "tengine/Renderer/Render3D/Draw3D.h"
#include "tengine/Scene/Loading.h"
#include "tengine/Story/StoryRuntime.h"

#include <array>

namespace tengine::scene {
class Scene;
} // namespace tengine::scene

namespace tengine::application {
class RenderContext {
public:
  ~RenderContext();
  RenderContext(const RenderContext &) = delete;
  RenderContext &operator=(const RenderContext &) = delete;
  double realDeltaTime() const;
  float interpolation() const;
  DisplayState displayState() const;
  bool simulationPaused() const;
  const platform::input::InputSnapshot &input() const;
  const platform::input::ActionView &actions() const;
  const scene::LoadingProgress &loading() const;
  const scene::Scene *scene() const;
  const persistence::Bank &bank() const;
  const persistence::Checkpoint *checkpoint() const;
  const persistence::SaveStore *saves() const;
  const story::Status &story() const;
  const assets::AssetManager &assets() const;
  const assets::AssetScope &persistentResources() const;
  const settings::Store &settings() const;
  const presentation::widgets::Viewport &viewport() const;
  renderer::Draw2D &screen();
  renderer::Draw3D *extraWorldDrawing();
  Error setShaderCustom(std::array<float, 2> Values);
  const renderer::CelStyle &celStyle() const;
  Error setCelStyle(const renderer::CelStyle &Style);
  Error addPointLight(const renderer::PointLight &Light);
  Error addSpotLight(const renderer::SpotLight &Light);
  const renderer::Color &clearColor() const;
  Error setClearColor(const renderer::Color &Color);
  const renderer::SkyStyle &sky() const;
  Error setSky(const renderer::SkyStyle &Sky);
  const renderer::PostProcessStyle &postProcess() const;
  Error setPostProcess(const renderer::PostProcessStyle &Style);
  AudioPlayback &audio();
  Requests &requests();

private:
  friend class detail::Runtime;
  explicit RenderContext(detail::Runtime &Owner);
  detail::Runtime &Owner;
};
} // namespace tengine::application

#endif // TENGINE_APPLICATION_RENDERCONTEXT_H

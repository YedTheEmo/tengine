//==--------------------- Frame.h - Frame description ----------------------==//
//
// Everything needed to draw one frame.
//
//==------------------------------------------------------------------------==//

#ifndef TENGINE_RENDERER_FRAME_H
#define TENGINE_RENDERER_FRAME_H

#include "tengine/Renderer/Environment.h"
#include "tengine/Renderer/Render2D/Draw2D.h"
#include "tengine/Renderer/Render3D/Draw3D.h"

#include <cstddef>
#include <vector>

namespace tengine::renderer {
struct Frame {
  Color ClearColor = {0, 0, 0, 1};
  math::Matrix4 View;
  math::Matrix4 ViewProjection;
  math::Vector3 CameraPosition;
  Environment ShaderEnvironment;
  CelStyle Cel;
  SkyStyle Sky;
  PostProcessStyle PostProcess;
  std::vector<PointLight> PointLights;
  std::vector<SpotLight> SpotLights;
  Draw3D World;
  Draw2D Screen;
  size_t UIOverlayStart = 0;
};
} // namespace tengine::renderer

#endif // TENGINE_RENDERER_FRAME_H

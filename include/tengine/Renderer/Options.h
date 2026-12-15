//==------------------ Options.h - Renderer configuration ------------------==//
//
// Default cel style and graphics validation settings.
//
//==------------------------------------------------------------------------==//

#ifndef TENGINE_RENDERER_OPTIONS_H
#define TENGINE_RENDERER_OPTIONS_H

#include "tengine/Renderer/Render3D/CelStyle.h"

namespace tengine::renderer {
struct Options {
  CelStyle Cel;
  bool Validation = false;
};
} // namespace tengine::renderer

#endif // TENGINE_RENDERER_OPTIONS_H

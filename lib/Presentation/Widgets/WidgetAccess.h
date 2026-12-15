#ifndef TENGINE_LIB_PRESENTATION_WIDGETS_WIDGETACCESS_H
#define TENGINE_LIB_PRESENTATION_WIDGETS_WIDGETACCESS_H

#include "tengine/Presentation/Widgets/Widgets.h"

namespace tengine::presentation::widgets::detail {
class Access {
public:
  static Expected<Results> finish(Context &Context);
  static Error beginDrawing(Context &Context, const Viewport &Viewport);
};
} // namespace tengine::presentation::widgets::detail

#endif // TENGINE_LIB_PRESENTATION_WIDGETS_WIDGETACCESS_H

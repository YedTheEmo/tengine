#ifndef TENGINE_LIB_PRESENTATION_PRESENTATIONACCESS_H
#define TENGINE_LIB_PRESENTATION_PRESENTATIONACCESS_H

#include "tengine/Presentation/Dialogue/Dialogue.h"
#include "tengine/Presentation/Menus/Menus.h"

namespace tengine::presentation::detail {
class Access {
public:
  static Error refresh(menus::Menu &Menu, const widgets::Viewport &Viewport);
  static Error refresh(dialogue::DialoguePanel &Dialogue,
                       const widgets::Viewport &Viewport);
};
} // namespace tengine::presentation::detail

#endif // TENGINE_LIB_PRESENTATION_PRESENTATIONACCESS_H

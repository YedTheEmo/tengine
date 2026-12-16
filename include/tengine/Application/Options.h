//==---------------- Options.h - Application configuration -----------------==//
//
// Application defaults and subsystem configuration.
//
//==------------------------------------------------------------------------==//

#ifndef TENGINE_APPLICATION_OPTIONS_H
#define TENGINE_APPLICATION_OPTIONS_H

#include "tengine/Application/Settings/Options.h"
#include "tengine/Assets/Manifest.h"
#include "tengine/Assets/Options.h"
#include "tengine/Persistence/Persistence.h"
#include "tengine/Presentation/Dialogue/Dialogue.h"
#include "tengine/Presentation/HUD/HUD.h"
#include "tengine/Presentation/Menus/Menus.h"
#include "tengine/Presentation/Widgets/Widgets.h"
#include "tengine/Renderer/Options.h"
#include "tengine/Scene/Transition.h"
#include "tengine/Timing/Options.h"

#include <optional>
#include <string>

namespace tengine::application {
struct Options {
  std::string Title = "TEngine";
  timing::Options Timing;
  assets::Options Assets;
  assets::AssetManifest PersistentResources;
  renderer::Options Renderer;
  scene::TransitionOptions SceneTransitions;
  settings::Options Settings;
  std::optional<persistence::Options> Persistence;
  presentation::dialogue::SidebarOptions StoryPresentation;
  presentation::menus::Options Menus;
  presentation::widgets::Theme Widgets;
  presentation::hud::Options HUD;
};
} // namespace tengine::application

#endif // TENGINE_APPLICATION_OPTIONS_H

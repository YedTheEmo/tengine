//==---------------- MenuSettings.h - Settings presentation ----------------==//
//
// Translate settings values to and from menu controls.
//
//==------------------------------------------------------------------------==//

#ifndef TENGINE_APPLICATION_SETTINGS_MENUSETTINGS_H
#define TENGINE_APPLICATION_SETTINGS_MENUSETTINGS_H

#include "tengine/Application/Settings/Settings.h"
#include "tengine/Presentation/Menus/Menus.h"

#include <span>
#include <vector>

namespace tengine::application::settings {
std::vector<presentation::menus::Setting> menuSettings(const Store &Settings);
Expected<Values>
settingsFromMenu(const Store &Settings,
                 std::span<const presentation::menus::Setting> Draft);
} // namespace tengine::application::settings

#endif // TENGINE_APPLICATION_SETTINGS_MENUSETTINGS_H

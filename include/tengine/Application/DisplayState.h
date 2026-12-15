//==------------------ DisplayState.h - Display behavior -------------------==//
//
// Defines what each display state draws and simulates.
//
//==------------------------------------------------------------------------==//

#ifndef TENGINE_APPLICATION_DISPLAYSTATE_H
#define TENGINE_APPLICATION_DISPLAYSTATE_H

#include <array>

namespace tengine::application {
enum class DisplayState { Playing, Paused, MainMenu, Loading };
enum class ScreenContent { HUD, PauseMenu, MainMenu, LoadingScreen };

struct DisplayRules {
  DisplayState State;
  bool SimulateWorld;
  bool DrawScene;
  ScreenContent Content;
};

inline constexpr std::array<DisplayRules, 4> DisplayStates = {{
    {DisplayState::Playing, true, true, ScreenContent::HUD},
    {DisplayState::Paused, false, true, ScreenContent::PauseMenu},
    {DisplayState::MainMenu, false, false, ScreenContent::MainMenu},
    {DisplayState::Loading, false, false, ScreenContent::LoadingScreen},
}};
const DisplayRules &displayRules(DisplayState State);
} // namespace tengine::application

#endif // TENGINE_APPLICATION_DISPLAYSTATE_H

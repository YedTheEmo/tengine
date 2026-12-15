#include "BoilerplateGame.h"
#include "tengine/Application/Options.h"
#include "tengine/Application/Run.h"
#include "tengine/Application/Settings/Options.h"
#include "tengine/Persistence/Persistence.h"
#include "tengine/Platform/Input/ActionMap.h"
#include "tengine/Platform/Input/KeyCode.h"

int main(int Argc, char **Argv) {
  namespace application = tengine::application;
  namespace input = tengine::platform::input;
  namespace settings = application::settings;

  input::BindingDefinition Movement;
  Movement.Group = "game";
  Movement.Name = "move";
  Movement.Kind = input::BindingKind::Axis2D;
  Movement.X = {{input::KeyCode::A}, {input::KeyCode::D}};
  Movement.Y = {{input::KeyCode::S}, {input::KeyCode::W}};

  input::BindingDefinition Look;
  Look.Group = "game";
  Look.Name = "look";
  Look.Kind = input::BindingKind::MouseMovement;
  Look.Mouse.Sensitivity = .12f;

  input::BindingDefinition Interact;
  Interact.Group = "game";
  Interact.Name = "interact";
  Interact.Buttons = {input::KeyCode::E};

  application::Options Options;
  Options.Title = "TEngine Boilerplate";
  Options.Timing.SimulationRate = 60;
  Options.Timing.RenderRate = 0;
  Options.Settings.Identity = {"TEngine", "Boilerplate"};
  Options.Settings.Controls.Defaults = {Movement, Look, Interact};
  Options.Settings.Controls.Controls = {
      {"move_left", "Move left", "game", "move",
       settings::BindingSlot::XNegative},
      {"move_right", "Move right", "game", "move",
       settings::BindingSlot::XPositive},
      {"move_back", "Move back", "game", "move",
       settings::BindingSlot::YNegative},
      {"move_forward", "Move forward", "game", "move",
       settings::BindingSlot::YPositive},
      {"interact", "Interact", "game", "interact",
       settings::BindingSlot::Action}};
  Options.Settings.Controls.LookBindings = {{"game", "look"}};

  tengine::persistence::Options Saves;
  Saves.Identity = Options.Settings.Identity;
  Saves.Content = {"tengine.boilerplate", "1"};
  Options.Persistence = Saves;

  boilerplate::BoilerplateGame Game;
  return application::run(Game, Argc, Argv, Options);
}

//==---------------------- Run.h - Application entry -----------------------==//
//
// Start the application with a game implementation.
//
//==------------------------------------------------------------------------==//

#ifndef TENGINE_APPLICATION_RUN_H
#define TENGINE_APPLICATION_RUN_H

#include "tengine/Application/Options.h"

namespace tengine::application {
class Game;
int run(Game &Game, const Options &Options = {});
int run(Game &Game, int Argc, const char *const *Argv,
        const Options &Options = {});
} // namespace tengine::application

#endif // TENGINE_APPLICATION_RUN_H

//==--- Options.h - Timing Configuration               ---------------------==//
//
// Configuration and defaults for the following:
// SimulationRate
// RenderRate
// MaxCatchUpSteps
// PauseWhenUnfocused
// PauseWhenMinimized
//
//==------------------------------------------------------------------------==//
#ifndef TENGINE_TIMING_OPTIONS_H
#define TENGINE_TIMING_OPTIONS_H

#include "tengine/Support/Error.h"

#include <cstdint>

namespace tengine::timing {
struct Options {
  double SimulationRate = 60;
  double RenderRate = 0;
  uint32_t MaxCatchUpSteps = 5;
  bool PauseWhenUnfocused = true;
  bool PauseWhenMinimized = true;
};

Error validate(const Options &Options);
} // namespace tengine::timing

#endif // TENGINE_TIMING_OPTIONS_H

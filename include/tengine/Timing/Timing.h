//==--- Timing.h - Timing-related types and functions  ---------------------==//
//
// Decides when work is due, the basic architectural idea is
// to separate simulation frequency with render frequency
// wherein render is uncapped by default whilst simulation
// is set to 60hz containing all would be game logic
//
//==------------------------------------------------------------------------==//

#ifndef TENGINE_TIMING_TIMING_H
#define TENGINE_TIMING_TIMING_H

#include "tengine/Timing/Options.h"

#include <chrono>
#include <cstdint>
#include <memory>

namespace tengine::timing {

/// One iteration of the application loop
/// Timing Data stored:
/// | RealDeltaTime | Sanitized real time supplied to beginPass(). |
/// | SimulationTime | Time represented by executed simulation ticks. |
/// | SimulationTick | Total executed tick count. |
/// | SimulationSteps | Ticks executed during this pass. |
/// | SimulationDeltaTime | Fixed duration passed to simulation. |
/// | Interpolation | Remaining fractional tick; set to 1 while paused. |
/// | SimulationPaused | Whether simulation is currently paused. |
/// | RenderDue | Whether this pass has an available render deadline. |
struct Pass {
  double RealDeltaTime = 0;
  double SimulationTime = 0;
  uint64_t SimulationTick = 0;
  uint32_t SimulationSteps = 0;
  float SimulationDeltaTime = 1.0f / 60;
  float Interpolation = 0;
  bool SimulationPaused = false;
  bool RenderDue = false;
};

// Measures real elapsed seconds
class Clock {
public:
  Clock();
  ~Clock();
  Clock(const Clock &) = delete;
  Clock &operator=(const Clock &) = delete;
  double elapsedSeconds() const;

private:
  std::chrono::steady_clock::time_point StartTime;
};

// Simulation backlog tracker
class Scheduler {
public:
  static Expected<std::unique_ptr<Scheduler>>
  create(const Options &Options = {});
  ~Scheduler();
  Scheduler(const Scheduler &) = delete;
  Scheduler &operator=(const Scheduler &) = delete;
  void beginPass(double RealDeltaTime, bool SimulationPaused);
  void setSimulationPaused(bool Paused);
  bool nextSimulationStep();
  void finishSimulation();
  bool consumeRenderDeadline();
  const Pass &currentPass() const;
  double secondsUntilNextPass(bool Drawable) const;
  void resetSimulationBacklog();

private:
  struct Impl;
  explicit Scheduler(std::unique_ptr<Impl> State);
  std::unique_ptr<Impl> State;
};
} // namespace tengine::timing

#endif // TENGINE_TIMING_TIMING_H

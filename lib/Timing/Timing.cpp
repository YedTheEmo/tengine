#include "tengine/Timing/Timing.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <limits>
#include <utility>

namespace tengine::timing {
// Validates validity of the passed confiugrations
Error validate(const Options &Options) {
  if (!std::isfinite(Options.SimulationRate) || Options.SimulationRate <= 0 ||
      !std::isfinite(Options.RenderRate) || Options.RenderRate < 0 ||
      Options.MaxCatchUpSteps == 0)
    return makeError(
        "tengine: simulation rate must be finite and positive, render rate "
        "finite and nonnegative, and catch-up limit positive");

  const double SimulationInterval = 1 / Options.SimulationRate;
  if (!std::isfinite(SimulationInterval) ||
      SimulationInterval < std::numeric_limits<float>::denorm_min() ||
      SimulationInterval > std::numeric_limits<float>::max())
    return makeError("tengine: simulation interval must be representable as a "
                     "finite positive float");

  if (Options.RenderRate > 0) {
    const double RenderInterval = 1 / Options.RenderRate;
    if (!std::isfinite(RenderInterval) || RenderInterval <= 0)
      return makeError("tengine: render interval must be finite and positive");
  }
  return Error::success();
}

// Stores the clock's starting time
Clock::Clock() : StartTime(std::chrono::steady_clock::now()) {}

Clock::~Clock() = default;

double Clock::elapsedSeconds() const {
  return std::chrono::duration<double>(std::chrono::steady_clock::now() -
                                       StartTime)
      .count();
}

struct Scheduler::Impl {
  explicit Impl(const timing::Options &Options)
      : SimulationInterval(1 / Options.SimulationRate),
        RenderInterval(Options.RenderRate > 0 ? 1 / Options.RenderRate : 0),
        MaxCatchUpSteps(Options.MaxCatchUpSteps) {
    Current.SimulationDeltaTime = static_cast<float>(SimulationInterval);
  }

  void advanceRendering(double DeltaTime) {
    if (RenderInterval == 0) {
      Current.RenderDue = true;
      return;
    }
    if (DeltaTime < RenderRemaining &&
        RenderRemaining - DeltaTime > RenderInterval * 1e-9) {
      RenderRemaining -= DeltaTime;
      Current.RenderDue = false;
      return;
    }

    // Keep the next deadline aligned instead of restarting it from this pass.
    const double Overdue = std::max(0.0, DeltaTime - RenderRemaining);
    RenderRemaining = RenderInterval - std::fmod(Overdue, RenderInterval);
    Current.RenderDue = true;
  }

  void accumulateSimulation(double DeltaTime) {
    const double Limit = SimulationInterval * MaxCatchUpSteps;
    if (DeltaTime >= Limit) {
      // Limit catch-up work while preserving the fractional tick.
      const double Remainder =
          std::fmod(std::fmod(Accumulator, SimulationInterval) +
                        std::fmod(DeltaTime, SimulationInterval),
                    SimulationInterval);
      Accumulator = Limit + Remainder;
    } else {
      Accumulator += DeltaTime;
    }
  }

  Pass Current;
  double SimulationInterval;
  double RenderInterval;
  double RenderRemaining = 0;
  double Accumulator = 0;
  uint32_t MaxCatchUpSteps;
  bool SimulationFinished = true;
};

Expected<std::unique_ptr<Scheduler>> Scheduler::create(const Options &Options) {
  if (auto Failure = validate(Options))
    return Failure;
  return std::unique_ptr<Scheduler>(
      new Scheduler(std::make_unique<Impl>(Options)));
}

Scheduler::Scheduler(std::unique_ptr<Impl> State) : State(std::move(State)) {}

Scheduler::~Scheduler() = default;

void Scheduler::beginPass(double RealDeltaTime, bool SimulationPaused) {
  auto &Current = State->Current;
  Current.RealDeltaTime =
      std::isfinite(RealDeltaTime) ? std::max(0.0, RealDeltaTime) : 0;
  Current.SimulationSteps = 0;
  State->SimulationFinished = false;

  const bool PauseChanged = Current.SimulationPaused != SimulationPaused;
  setSimulationPaused(SimulationPaused);
  Current.Interpolation = SimulationPaused ? 1 : 0;

  // Do not accumulate elapsed time across a pause-state change.
  if (!SimulationPaused && !PauseChanged)
    State->accumulateSimulation(Current.RealDeltaTime);
  State->advanceRendering(Current.RealDeltaTime);
}

void Scheduler::setSimulationPaused(bool Paused) {
  if (State->Current.SimulationPaused == Paused)
    return;
  State->Current.SimulationPaused = Paused;
  resetSimulationBacklog();
}

bool Scheduler::nextSimulationStep() {
  auto &Current = State->Current;
  const double Interval = State->SimulationInterval;
  if (State->SimulationFinished || Current.SimulationPaused ||
      Current.SimulationSteps >= State->MaxCatchUpSteps ||
      (State->Accumulator < Interval &&
       Interval - State->Accumulator > Interval * 1e-9))
    return false;

  State->Accumulator = std::max(0.0, State->Accumulator - Interval);
  ++Current.SimulationSteps;
  ++Current.SimulationTick;
  Current.SimulationTime = Current.SimulationTick * Interval;
  return true;
}

void Scheduler::finishSimulation() {
  State->SimulationFinished = true;
  if (State->Current.SimulationPaused) {
    State->Current.Interpolation = 1;
    return;
  }
  const double Interval = State->SimulationInterval;

  // Discard excess whole ticks; keep the remainder for interpolation.
  State->Accumulator = std::fmod(State->Accumulator, Interval);
  if (Interval - State->Accumulator <= Interval * 1e-9)
    State->Accumulator = 0;
  State->Current.Interpolation =
      std::clamp(static_cast<float>(State->Accumulator / Interval), 0.0f,
                 std::nextafter(1.0f, 0.0f));
}

bool Scheduler::consumeRenderDeadline() {
  return std::exchange(State->Current.RenderDue, false);
}

const Pass &Scheduler::currentPass() const { return State->Current; }

double Scheduler::secondsUntilNextPass(bool Drawable) const {
  double Delay = std::numeric_limits<double>::infinity();
  if (!State->Current.SimulationPaused)
    Delay = std::max(0.0, State->SimulationInterval - State->Accumulator);

  if (Drawable) {
    const double RenderDelay =
        State->RenderInterval == 0 || State->Current.RenderDue
            ? 0
            : State->RenderRemaining;
    Delay = std::min(Delay, RenderDelay);
  }
  return Delay;
}

void Scheduler::resetSimulationBacklog() {
  State->Accumulator = 0;
  State->Current.Interpolation = State->Current.SimulationPaused ? 1 : 0;
}
} // namespace tengine::timing

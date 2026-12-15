//==------------- PresentationContext.h - Presentation access --------------==//
//
// Build custom widgets before simulation consumes input.
//
//==------------------------------------------------------------------------==//

#ifndef TENGINE_APPLICATION_PRESENTATIONCONTEXT_H
#define TENGINE_APPLICATION_PRESENTATIONCONTEXT_H

#include "tengine/Application/RenderContext.h"

namespace tengine::application {
class PresentationContext {
public:
  ~PresentationContext();
  PresentationContext(const PresentationContext &) = delete;
  PresentationContext &operator=(const PresentationContext &) = delete;
  double realDeltaTime() const;
  DisplayState displayState() const;
  bool simulationPaused() const;
  const platform::input::InputSnapshot &input() const;
  const platform::input::ActionView &actions() const;
  const presentation::widgets::Viewport &viewport() const;
  const scene::LoadingProgress &loading() const;
  const scene::Scene *scene() const;
  const persistence::Bank &bank() const;
  const persistence::Checkpoint *checkpoint() const;
  const persistence::SaveStore *saves() const;
  const story::Status &story() const;
  const settings::Store &settings() const;
  presentation::widgets::Context &widgets();
  AudioPlayback &audio();
  Requests &requests();

private:
  friend class detail::Runtime;
  explicit PresentationContext(detail::Runtime &Owner);
  detail::Runtime &Owner;
};
} // namespace tengine::application

#endif // TENGINE_APPLICATION_PRESENTATIONCONTEXT_H

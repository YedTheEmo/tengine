//==------------------- Bindings.h - Game input bindings -------------------==//
//
// Configure simulation and presentation input bindings.
//
//==------------------------------------------------------------------------==//

#ifndef TENGINE_APPLICATION_BINDINGS_H
#define TENGINE_APPLICATION_BINDINGS_H

#include "tengine/Application/Context.h"
#include "tengine/Platform/Input/ActionMap.h"

#include <string>

namespace tengine::application {
class Bindings {
public:
  ~Bindings();
  Bindings(const Bindings &) = delete;
  Bindings &operator=(const Bindings &) = delete;
  Error setSimulationProfile(const platform::input::BindingProfile &Profile,
                             const std::string &ActiveGroup);
  Error setPresentationProfile(const platform::input::BindingProfile &Profile,
                               const std::string &ActiveGroup);
  platform::input::BindingProfile simulationProfile() const;
  platform::input::BindingProfile presentationProfile() const;

private:
  friend class detail::Runtime;
  explicit Bindings(detail::Runtime &Owner);
  detail::Runtime &Owner;
};
} // namespace tengine::application

#endif // TENGINE_APPLICATION_BINDINGS_H

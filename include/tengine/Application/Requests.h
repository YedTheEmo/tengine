//==------------------ Requests.h - Application requests -------------------==//
//
// Request application changes for execution at controlled boundaries.
//
//==------------------------------------------------------------------------==//

#ifndef TENGINE_APPLICATION_REQUESTS_H
#define TENGINE_APPLICATION_REQUESTS_H

#include "tengine/Application/Context.h"
#include "tengine/Persistence/Persistence.h"
#include "tengine/Scene/SceneDefinition.h"
#include "tengine/Scene/Transition.h"
#include "tengine/Support/Error.h"

#include <memory>
#include <optional>
#include <string>

namespace tengine::application::settings {
struct Values;
} // namespace tengine::application::settings

namespace tengine::presentation::menus {
struct Command;
} // namespace tengine::presentation::menus

namespace tengine::application {
class Requests {
public:
  ~Requests();
  Requests(const Requests &) = delete;
  Requests &operator=(const Requests &) = delete;
  Error requestScene(std::unique_ptr<scene::SceneDefinition> Definition,
                     std::optional<scene::TransitionOptions> Options = {});
  Error requestScene(const std::string &SceneID,
                     std::optional<scene::TransitionOptions> Options = {});
  Error requestStartStory(const std::string &StoryID = {});
  Error requestContinue();

  Error requestNewSave(const std::string &DisplayName = {});
  Error requestMenuCommand(const presentation::menus::Command &Command);
  Error requestSave(const persistence::SaveSlot &Slot,
                    const std::string &DisplayName = {});
  Error requestLoad(const persistence::SaveSlot &Slot);

  Error requestPause();
  Error requestResume();
  Error requestMainMenu();
  Error requestSettings(const settings::Values &Draft);

  Error requestMouseCapture(bool Captured);
  void requestQuit();
  const Error &lastError() const;

private:
  friend class detail::Runtime;
  explicit Requests(detail::Runtime &Owner);
  detail::Runtime &Owner;
};
} // namespace tengine::application

#endif // TENGINE_APPLICATION_REQUESTS_H

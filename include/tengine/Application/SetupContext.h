//==--------------------- SetupContext.h - Game setup ----------------------==//
//
// Register game content, bindings, and persistent resources.
//
//==------------------------------------------------------------------------==//

#ifndef TENGINE_APPLICATION_SETUPCONTEXT_H
#define TENGINE_APPLICATION_SETUPCONTEXT_H

#include "tengine/Application/Bindings.h"
#include "tengine/Application/Requests.h"
#include "tengine/Application/Settings/Settings.h"
#include "tengine/Application/StoryIntegration.h"
#include "tengine/Assets/Manifest.h"
#include "tengine/Persistence/Persistence.h"

#include <string>

namespace tengine::application {
class SetupContext {
public:
  ~SetupContext();
  SetupContext(const SetupContext &) = delete;
  SetupContext &operator=(const SetupContext &) = delete;
  Bindings &bindings();
  StoryBindings &storyBindings();
  Error registerMapScene(const std::string &SceneID,
                         const assets::vfs::Path &MapResource);
  Error setBankDefaults(const persistence::BankSnapshot &Defaults);
  const settings::Store &settings() const;
  Error preloadPersistent(const assets::AssetManifest &Resources);
  Requests &requests();

private:
  friend class detail::Runtime;
  explicit SetupContext(detail::Runtime &Owner);
  detail::Runtime &Owner;
};
} // namespace tengine::application

#endif // TENGINE_APPLICATION_SETUPCONTEXT_H

//==--------------- StoryIntegration.h - Game story bindings ---------------==//
//
// Connect story scene and action identifiers to game code.
//
//==------------------------------------------------------------------------==//

#ifndef TENGINE_APPLICATION_STORYINTEGRATION_H
#define TENGINE_APPLICATION_STORYINTEGRATION_H

#include "tengine/Application/AudioPlayback.h"
#include "tengine/Application/Context.h"
#include "tengine/Application/Requests.h"
#include "tengine/Assets/Asset.h"
#include "tengine/Assets/AssetManager.h"
#include "tengine/Assets/VFS/VirtualFileSystem.h"
#include "tengine/Persistence/Persistence.h"
#include "tengine/Scene/Scene.h"
#include "tengine/Scene/SceneDefinition.h"
#include "tengine/Story/StoryRuntime.h"

#include <functional>
#include <memory>
#include <string>

namespace tengine::application {
class StoryActionContext {
public:
  ~StoryActionContext();
  StoryActionContext(const StoryActionContext &) = delete;
  StoryActionContext &operator=(const StoryActionContext &) = delete;
  scene::Scene &scene();
  persistence::Bank &bank();
  Error publishStoryEvent(story::Event Event);
  const assets::AssetManager &assets() const;
  const assets::AssetScope &sceneResources() const;
  const assets::AssetScope &persistentResources() const;
  AudioPlayback &audio();
  Requests &requests();

private:
  friend class detail::Runtime;
  explicit StoryActionContext(detail::Runtime &Owner);
  detail::Runtime &Owner;
};

using StorySceneFactory =
    std::function<Expected<std::unique_ptr<scene::SceneDefinition>>(
        const persistence::BankSnapshot &EntryBank)>;
using StoryActionHandler = std::function<Error(
    StoryActionContext &Context, const story::ActionInvocation &Action)>;

class StoryBindings {
public:
  ~StoryBindings();
  StoryBindings(const StoryBindings &) = delete;
  StoryBindings &operator=(const StoryBindings &) = delete;
  Error registerScene(const std::string &SceneID, StorySceneFactory Factory);
  Error registerAction(const std::string &ActionID, StoryActionHandler Handler);
  Error registerStory(const std::string &StoryID,
                      const assets::vfs::Path &ProgramPath);
  Error selectStory(const std::string &StoryID);

private:
  friend class detail::Runtime;
  explicit StoryBindings(detail::Runtime &Owner);
  detail::Runtime &Owner;
};
} // namespace tengine::application

#endif // TENGINE_APPLICATION_STORYINTEGRATION_H

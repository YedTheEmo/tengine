//==------------------ Dialogue.h - Dialogue presentation ------------------==//
//
// Right-side dialogue transcript, choices, and reading position.
//
//==------------------------------------------------------------------------==//

#ifndef TENGINE_PRESENTATION_DIALOGUE_DIALOGUE_H
#define TENGINE_PRESENTATION_DIALOGUE_DIALOGUE_H

#include "tengine/Presentation/Widgets/Widgets.h"

#include <cstddef>
#include <cstdint>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <vector>

namespace tengine::presentation::detail {
class Access;
} // namespace tengine::presentation::detail

namespace tengine::presentation::dialogue {
struct EntryID {
  uint64_t Value = 0;
  bool operator==(const EntryID &) const = default;
};

struct PromptToken {
  uint64_t Value = 0;
  bool operator==(const PromptToken &) const = default;
};
enum class EntryKind { Dialogue, Response };

struct TranscriptEntry {
  EntryID ID;
  EntryKind Kind = EntryKind::Dialogue;
  std::string Speaker;
  std::string Text;
};

struct Choice {
  std::string ID;
  std::string Text;
  bool Enabled = true;
};

struct Prompt {
  PromptToken Token;
  EntryID Entry;
  std::vector<Choice> Choices;
};

struct SidebarOptions {
  widgets::Theme Theme;
  float WidthFraction = .34f;
  float Margin = 24;
  std::string ContinueLabel = "Continue";
  std::string LatestLabel = "Latest";
};

struct ReadingPosition {
  EntryID Entry;
  size_t SourceOffset = 0;
  bool FollowingLatest = true;
};

struct Results {
  std::optional<PromptToken> Prompt;
  bool ContinueRequested = false;
  std::optional<std::string> SelectedChoiceID;
  bool WantsMouse = false;
  bool WantsKeyboard = false;
};

class DialoguePanel {
public:
  static Expected<std::unique_ptr<DialoguePanel>>
  create(assets::AssetManager &Assets, const assets::FontPair &Fonts,
         const SidebarOptions &Options = {});
  ~DialoguePanel();
  DialoguePanel(const DialoguePanel &) = delete;
  DialoguePanel &operator=(const DialoguePanel &) = delete;
  Error append(TranscriptEntry Entry);
  Error setPrompt(Prompt Prompt);
  void clearPrompt();
  void clear();
  void show();
  void hide();
  void suspend();
  void resume();
  bool visible() const;
  bool suspended() const;
  std::span<const TranscriptEntry> transcript() const;
  ReadingPosition readingPosition() const;
  Error setReadingPosition(const ReadingPosition &Position);
  void jumpToLatest();
  bool hasNewEntries() const;
  Expected<Results> update(const platform::input::InputSnapshot &Input,
                           const widgets::Viewport &Viewport,
                           double RealDeltaTime,
                           const widgets::InputOptions &Options = {});
  Error appendTo(renderer::Draw2D &Screen) const;
  Error setScale(float Scale);

private:
  friend class presentation::detail::Access;
  Expected<Results> updateImpl(const platform::input::InputSnapshot &Input,
                               const widgets::Viewport &Viewport,
                               double RealDeltaTime,
                               const widgets::InputOptions &Options,
                               bool DrawingOnly);
  struct Impl;
  explicit DialoguePanel(std::unique_ptr<Impl> State);
  std::unique_ptr<Impl> State;
};
} // namespace tengine::presentation::dialogue

#endif // TENGINE_PRESENTATION_DIALOGUE_DIALOGUE_H

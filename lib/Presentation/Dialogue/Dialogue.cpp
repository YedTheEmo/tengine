#include "tengine/Presentation/Dialogue/Dialogue.h"

#include "../PresentationAccess.h"
#include "../PresentationInternal.h"
#include "../Widgets/WidgetAccess.h"

#include <map>
#include <set>

namespace tengine::presentation::dialogue {
namespace ui = presentation::detail;

static std::string entryID(EntryID ID) {
  return "dialogue/entry/" + std::to_string(ID.Value);
}

static bool samePrompt(const Prompt &A, const Prompt &B) {
  if (A.Entry != B.Entry || A.Choices.size() != B.Choices.size())
    return false;
  for (size_t I = 0; I < A.Choices.size(); ++I)
    if (A.Choices[I].ID != B.Choices[I].ID ||
        A.Choices[I].Text != B.Choices[I].Text ||
        A.Choices[I].Enabled != B.Choices[I].Enabled)
      return false;
  return true;
}

struct DialoguePanel::Impl {
  struct EntryLayout {
    EntryID ID;
    text::Layout Body;
    float BodyTop = 0;
  };

  assets::AssetManager &Assets;
  assets::FontPair Fonts;
  SidebarOptions Config;
  std::unique_ptr<widgets::Context> Widgets;
  std::vector<TranscriptEntry> Entries;
  std::optional<dialogue::Prompt> Current;
  std::set<uint64_t> EntryIDs;
  std::set<uint64_t> PromptIDs;
  std::set<uint64_t> Answered;
  std::vector<EntryLayout> Layouts;
  ReadingPosition Reading;
  widgets::Viewport PreviousViewport;
  float Scale = 1;
  float PreviousScale = 1;
  bool Visible = false;
  bool Suspended = false;
  bool Ready = false;
  bool NewEntries = false;
  bool RestoreAnchor = false;

  explicit Impl(assets::AssetManager &Assets) : Assets(Assets) {}

  const TranscriptEntry *entry(EntryID ID) const {
    for (const auto &Entry : Entries)
      if (Entry.ID == ID)
        return &Entry;
    return nullptr;
  }

  void readPosition() {
    const auto Scroll = ui::take(Widgets->scrollState("dialogue/log"));
    Reading.FollowingLatest = Scroll.AtEnd;
    const auto View = Widgets->bounds("dialogue/log");
    if (!View || Layouts.empty())
      return;
    for (size_t I = 0; I < Layouts.size(); ++I) {
      const auto Bounds = Widgets->bounds(entryID(Layouts[I].ID));
      if (!Bounds || Bounds->Y + Bounds->Height < View->Y)
        continue;
      Reading.Entry = Layouts[I].ID;
      Reading.SourceOffset = 0;
      const auto &EntryLayout = Layouts[I];
      for (size_t Line = 0; Line < EntryLayout.Body.Lines.size(); ++Line) {
        const auto Y = Bounds->Y + EntryLayout.BodyTop +
                       EntryLayout.Body.LineOffsets[Line];
        if (Y > View->Y)
          break;
        Reading.SourceOffset = EntryLayout.Body.Lines[Line].Begin;
      }
      return;
    }
  }

  void restore() {
    if (Reading.FollowingLatest) {
      ui::require(Widgets->scrollToEnd("dialogue/log"));
      return;
    }
    const auto View = Widgets->bounds("dialogue/log");
    const auto Bounds = Widgets->bounds(entryID(Reading.Entry));
    if (!View || !Bounds)
      return;
    const auto Scroll = ui::take(Widgets->scrollState("dialogue/log"));
    for (const auto &EntryLayout : Layouts) {
      if (EntryLayout.ID != Reading.Entry)
        continue;
      float Offset = 0;
      for (size_t I = 0; I < EntryLayout.Body.Lines.size(); ++I) {
        if (EntryLayout.Body.Lines[I].Begin > Reading.SourceOffset)
          break;
        Offset = EntryLayout.Body.LineOffsets[I];
      }
      ui::require(Widgets->setScrollOffset(
          "dialogue/log",
          Scroll.Offset + Bounds->Y + EntryLayout.BodyTop + Offset - View->Y));
      break;
    }
  }
};

DialoguePanel::DialoguePanel(std::unique_ptr<Impl> State)
    : State(std::move(State)) {}

DialoguePanel::~DialoguePanel() = default;

Expected<std::unique_ptr<DialoguePanel>>
DialoguePanel::create(assets::AssetManager &Assets,
                      const assets::FontPair &Fonts,
                      const SidebarOptions &Options) {
  return ui::guard([&]() -> Expected<std::unique_ptr<DialoguePanel>> {
    if (!std::isfinite(Options.WidthFraction) || Options.WidthFraction <= 0 ||
        Options.WidthFraction > 1 || !std::isfinite(Options.Margin) ||
        Options.Margin < 0)
      return makeError("tengine: invalid dialogue sidebar dimensions");
    auto State = std::make_unique<Impl>(Assets);
    State->Fonts = Fonts;
    State->Config = Options;
    State->Widgets =
        ui::take(widgets::Context::create(Assets, Fonts, Options.Theme));
    return std::unique_ptr<DialoguePanel>(new DialoguePanel(std::move(State)));
  });
}

Error DialoguePanel::append(TranscriptEntry Entry) {
  return ui::guard([&]() -> Error {
    if (!Entry.ID.Value || State->EntryIDs.contains(Entry.ID.Value) ||
        (Entry.Kind != EntryKind::Dialogue &&
         Entry.Kind != EntryKind::Response))
      return makeError(
          "tengine: dialogue entries require unique nonzero IDs and valid kinds");
    State->Entries.push_back(std::move(Entry));
    State->EntryIDs.insert(State->Entries.back().ID.Value);
    if (!State->Reading.FollowingLatest)
      State->NewEntries = true;
    State->Ready = false;
    return Error::success();
  });
}

Error DialoguePanel::setPrompt(dialogue::Prompt Prompt) {
  return ui::guard([&]() -> Error {
    if (!Prompt.Token.Value || !State->entry(Prompt.Entry))
      return makeError(
          "tengine: dialogue prompt needs a nonzero token and an existing entry");
    std::set<std::string> IDs;
    for (const auto &Choice : Prompt.Choices) {
      ui::identifier(Choice.ID);
      if (!IDs.insert(Choice.ID).second)
        return makeError("tengine: duplicate dialogue choice ID");
    }
    if (State->Current && State->Current->Token == Prompt.Token) {
      if (!samePrompt(*State->Current, Prompt))
        return makeError(
            "tengine: a dialogue token cannot be reused for another prompt");
      return Error::success();
    }
    if (State->PromptIDs.contains(Prompt.Token.Value))
      return makeError("tengine: dialogue prompt token was already used");
    State->PromptIDs.insert(Prompt.Token.Value);
    State->Current = std::move(Prompt);
    State->RestoreAnchor = true;
    State->Widgets->cancelInteraction();
    State->Ready = false;
    return Error::success();
  });
}

void DialoguePanel::clearPrompt() {
  State->Current.reset();
  State->Widgets->cancelInteraction();
  State->Ready = false;
}

void DialoguePanel::clear() {
  auto &DialogueState = *State;
  DialogueState.Entries.clear();
  DialogueState.EntryIDs.clear();
  DialogueState.PromptIDs.clear();
  DialogueState.Answered.clear();
  DialogueState.Current.reset();
  DialogueState.Layouts.clear();
  DialogueState.Reading = {};
  DialogueState.NewEntries = false;
  DialogueState.RestoreAnchor = true;
  DialogueState.Ready = false;
  DialogueState.Widgets->cancelInteraction();
}

void DialoguePanel::show() {
  State->Visible = true;
  State->Ready = false;
  State->Widgets->cancelInteraction();
}

void DialoguePanel::hide() {
  State->Visible = false;
  State->Ready = false;
  State->Widgets->cancelInteraction();
}

void DialoguePanel::suspend() {
  State->Suspended = true;
  State->Ready = false;
  State->Widgets->cancelInteraction();
}

void DialoguePanel::resume() {
  State->Suspended = false;
  State->Ready = false;
  State->Widgets->cancelInteraction();
}

bool DialoguePanel::visible() const { return State->Visible; }

bool DialoguePanel::suspended() const { return State->Suspended; }

std::span<const TranscriptEntry> DialoguePanel::transcript() const {
  return State->Entries;
}

ReadingPosition DialoguePanel::readingPosition() const {
  return State->Reading;
}

Error DialoguePanel::setReadingPosition(const ReadingPosition &Position) {
  return ui::guard([&]() -> Error {
    const auto *const Entry = State->entry(Position.Entry);
    if (!Position.FollowingLatest) {
      if (!Entry || Position.SourceOffset > Entry->Text.size())
        return makeError("tengine: invalid dialogue reading position");
      bool Boundary = Position.SourceOffset == Entry->Text.size();
      for (const auto &Code : ui::decode(Entry->Text))
        Boundary |= Code.Begin == Position.SourceOffset;
      if (!Boundary)
        return makeError(
            "tengine: dialogue reading offset splits a UTF-8 code point");
    }
    State->Reading = Position;
    State->RestoreAnchor = true;
    return Error::success();
  });
}

void DialoguePanel::jumpToLatest() {
  State->Reading.FollowingLatest = true;
  State->NewEntries = false;
  State->RestoreAnchor = true;
}

bool DialoguePanel::hasNewEntries() const { return State->NewEntries; }

Error DialoguePanel::setScale(float Scale) {
  if (auto Failure = State->Widgets->setScale(Scale))
    return Failure;
  State->Scale = Scale;
  State->RestoreAnchor = true;
  State->Ready = false;
  return Error::success();
}

Expected<Results>
DialoguePanel::update(const platform::input::InputSnapshot &Input,
                      const widgets::Viewport &Viewport, double RealDeltaTime,
                      const widgets::InputOptions &Options) {
  return updateImpl(Input, Viewport, RealDeltaTime, Options, false);
}

Expected<Results> DialoguePanel::updateImpl(
    const platform::input::InputSnapshot &Input,
    const widgets::Viewport &Viewport, double RealDeltaTime,
    const widgets::InputOptions &Options, bool DrawingOnly) {
  return ui::guard([&]() -> Expected<Results> {
    auto &DialogueState = *State;
    DialogueState.Ready = false;
    if (!DialogueState.Visible || DialogueState.Suspended)
      return Results{};
    const auto Canvas = ui::canvas(Viewport, DialogueState.Config.Theme.Scale *
                                                 DialogueState.Scale);

    // Preserve the reading position when size or scale changes.
    const bool Reflow = DialogueState.PreviousViewport.DrawableWidth !=
                            Viewport.DrawableWidth ||
                        DialogueState.PreviousViewport.DrawableHeight !=
                            Viewport.DrawableHeight ||
                        DialogueState.PreviousScale != DialogueState.Scale ||
                        DialogueState.RestoreAnchor;
    const bool Following = DialogueState.Reading.FollowingLatest;
    DialogueState.PreviousViewport = Viewport;
    DialogueState.PreviousScale = DialogueState.Scale;
    DialogueState.Layouts.clear();
    if (DrawingOnly)
      ui::require(widgets::detail::Access::beginDrawing(*DialogueState.Widgets,
                                                        Viewport));
    else
      ui::require(DialogueState.Widgets->beginFrame(Input, Viewport,
                                                    RealDeltaTime, Options));
    ui::WidgetFrame Frame(*DialogueState.Widgets);
    if (!Canvas.Width || !Canvas.Height) {
      ui::take(DialogueState.Widgets->endFrame());
      DialogueState.Ready = true;
      return Results{};
    }

    const auto &Theme = DialogueState.Config.Theme;
    const float Width = std::max(
        1.f, std::min(Canvas.Width * DialogueState.Config.WidthFraction,
                      Canvas.Width - 2 * DialogueState.Config.Margin));
    const float Height =
        std::max(1.f, Canvas.Height - 2 * DialogueState.Config.Margin);
    const float InnerWidth =
        std::max(1.f, Width - 2 * Theme.Padding - 16 - Theme.Gap);
    const float LogHeight = std::max(0.f, Height - 2 * Theme.Padding -
                                              Theme.ControlHeight - Theme.Gap);
    widgets::PanelOptions Panel;
    Panel.Bounds = renderer::Rect{
        std::max(0.f, Canvas.Width - Width - DialogueState.Config.Margin),
        DialogueState.Config.Margin, Width, Height};
    DialogueState.Widgets->beginPanel("dialogue/sidebar", Panel);
    DialogueState.Widgets->beginScroll("dialogue/log",
                                       {0, LogHeight, 48, true});

    const auto Body =
        ui::take(DialogueState.Assets.font(DialogueState.Fonts.Body));
    const auto Heading =
        ui::take(DialogueState.Assets.font(DialogueState.Fonts.Heading));
    for (const auto &Entry : DialogueState.Entries) {
      DialogueState.Widgets->beginColumn(entryID(Entry.ID));
      float BodyTop = 0;
      if (!Entry.Speaker.empty()) {
        const auto Layout = ui::take(text::layout(
            *Heading, Entry.Speaker,
            {Theme.HeadingSize, InnerWidth, text::Alignment::Left}));
        DialogueState.Widgets->heading(Entry.Speaker);
        BodyTop = Layout.Height + Theme.Gap;
      }
      widgets::WidgetOptions Text;
      Text.TextTone = Entry.Kind == EntryKind::Response
                          ? widgets::Tone::Secondary
                          : widgets::Tone::Normal;
      auto Layout = ui::take(
          text::layout(*Body, Entry.Text,
                       {Theme.FontSize, InnerWidth, text::Alignment::Left}));
      DialogueState.Widgets->label(Entry.Text, Text);
      DialogueState.Layouts.push_back({Entry.ID, std::move(Layout), BodyTop});
      if (DialogueState.Current && DialogueState.Current->Entry == Entry.ID) {
        Text.Enabled = !DialogueState.Answered.contains(
            DialogueState.Current->Token.Value);
        if (DialogueState.Current->Choices.empty())
          DialogueState.Widgets->button(
              "dialogue/continue", DialogueState.Config.ContinueLabel, Text);
        else
          for (const auto &Choice : DialogueState.Current->Choices) {
            auto ChoiceOptions = Text;
            ChoiceOptions.Enabled = Text.Enabled && Choice.Enabled;
            DialogueState.Widgets->button("dialogue/choice/" + Choice.ID,
                                          Choice.Text, ChoiceOptions);
          }
      }
      DialogueState.Widgets->endContainer();
      DialogueState.Widgets->separator();
    }
    DialogueState.Widgets->endContainer();
    widgets::WidgetOptions Latest;
    Latest.Height = Theme.ControlHeight;
    Latest.Enabled = !Following || DialogueState.NewEntries;
    if (Latest.Enabled)
      DialogueState.Widgets->button("dialogue/latest",
                                    DialogueState.Config.LatestLabel, Latest);
    else
      DialogueState.Widgets->label("", Latest);
    DialogueState.Widgets->endContainer();
    const auto Interaction = ui::take(DialogueState.Widgets->endFrame());
    const auto Scroll =
        ui::take(DialogueState.Widgets->scrollState("dialogue/log"));
    if (DrawingOnly) {
      if (Reflow || Following)
        DialogueState.restore();
      DialogueState.RestoreAnchor = false;
      DialogueState.Ready = true;
      return Results{};
    }
    if (Reflow || (Following && Scroll.AtEnd))
      DialogueState.restore();
    else if (Following && !Scroll.AtEnd)
      DialogueState.Reading.FollowingLatest = false;
    DialogueState.RestoreAnchor = false;
    Results Result;
    Result.WantsMouse = Interaction.WantsMouse;
    Result.WantsKeyboard = Interaction.WantsKeyboard;
    if (Interaction.clicked("dialogue/latest")) {
      DialogueState.Reading.FollowingLatest = true;
      DialogueState.restore();
      DialogueState.NewEntries = false;
    }
    DialogueState.readPosition();
    if (DialogueState.Reading.FollowingLatest) {
      DialogueState.NewEntries = false;
      ui::require(DialogueState.Widgets->scrollToEnd("dialogue/log"));
    }
    if (DialogueState.Current &&
        !DialogueState.Answered.contains(DialogueState.Current->Token.Value)) {
      if (Interaction.clicked("dialogue/continue")) {
        Result.Prompt = DialogueState.Current->Token;
        Result.ContinueRequested = true;
      }
      for (const auto &Choice : DialogueState.Current->Choices)
        if (Choice.Enabled &&
            Interaction.clicked("dialogue/choice/" + Choice.ID)) {
          Result.Prompt = DialogueState.Current->Token;
          Result.SelectedChoiceID = Choice.ID;
        }
      if (Result.Prompt)
        DialogueState.Answered.insert(Result.Prompt->Value);
    }
    DialogueState.Ready = true;
    return Result;
  });
}

Error DialoguePanel::appendTo(renderer::Draw2D &Screen) const {
  if (!State->Visible || State->Suspended)
    return Error::success();
  if (!State->Ready)
    return makeError("tengine: dialogue requires a successful update");
  return State->Widgets->appendTo(Screen);
}
} // namespace tengine::presentation::dialogue

namespace tengine::presentation::detail {
Error Access::refresh(dialogue::DialoguePanel &Dialogue,
                      const widgets::Viewport &Viewport) {
  auto Result = Dialogue.updateImpl({}, Viewport, 0, {}, true);
  return Result ? Error::success() : Result.takeError();
}
} // namespace tengine::presentation::detail

#include "tengine/Presentation/Widgets/Widgets.h"

#include "../PresentationInternal.h"
#include "WidgetAccess.h"

#include <map>
#include <set>

namespace tengine::presentation::widgets {
namespace ui = presentation::detail;
using renderer::Rect;
using renderer::Color;
using platform::input::KeyCode;
using platform::input::MouseButton;

static bool sameViewport(const Viewport &A, const Viewport &B) {
  return A.WindowWidth == B.WindowWidth && A.WindowHeight == B.WindowHeight &&
         A.DrawableWidth == B.DrawableWidth &&
         A.DrawableHeight == B.DrawableHeight;
}

static uint64_t hash(std::string_view ID) {
  uint64_t Value = 14695981039346656037ull;
  for (unsigned char C : ID)
    Value = (Value ^ C) * 1099511628211ull;
  return Value;
}

struct Context::Impl {
  std::optional<Results> Completed;
  enum class Kind {
    Root,
    Panel,
    Row,
    Column,
    Scroll,
    Label,
    Image,
    Button,
    Check,
    Slider,
    Separator
  };

  struct Node {
    Kind Type = Kind::Root;
    std::string ID;
    std::string Text;
    WidgetOptions Options;
    PanelOptions Panel;
    ScrollOptions Scroll;
    size_t Parent = 0;
    std::vector<size_t> Children;
    Rect Box;
    Rect Clip;
    Rect Inner;
    text::Layout Layout;
    assets::TextureHandle Texture;
    std::shared_ptr<const assets::FontData> Font;
    float Aspect = 1;
    float Value = 0;
    float Min = 0;
    float Max = 1;
    float Step = .01f;
    bool Checked = false;
  };

  struct ScrollData {
    ScrollState State;
    bool Follow = false;
  };

  assets::AssetManager &Assets;
  assets::FontPair Fonts;
  Theme Style;
  std::vector<Node> Nodes;
  std::vector<size_t> Stack;
  std::unordered_map<std::string, size_t> IDs;
  std::map<std::string, ScrollData> Scrolls;
  renderer::Draw2D Draw;
  Viewport View;
  ui::Canvas Canvas;
  InputOptions Mode;
  platform::input::InputSnapshot Input;
  std::string Focus;
  std::string Active;
  std::string RequestedFocus;
  std::string DragScroll;
  float DragOffset = 0;
  float UserScale = 1;
  std::map<KeyCode, double> Repeats;
  uint64_t Through = 0;
  uint64_t Reset = 0;
  uint64_t Generation = 0;
  double Time = 0;
  bool Open = false;
  bool Ready = false;
  bool SuppressNext = false;
  bool NewSnapshot = false;
  bool DrawingOnly = false;
  Error Failure;

  explicit Impl(assets::AssetManager &Assets) : Assets(Assets) {}

  static bool control(const Node &WidgetNode) {
    return WidgetNode.Type == Kind::Button || WidgetNode.Type == Kind::Check ||
           WidgetNode.Type == Kind::Slider;
  }

  static bool explicitBounds(const Node &WidgetNode) {
    return WidgetNode.Options.Bounds.has_value() ||
           (WidgetNode.Type == Kind::Panel &&
            WidgetNode.Panel.Bounds.has_value());
  }

  static Rect declaredBounds(const Node &WidgetNode) {
    return WidgetNode.Type == Kind::Panel && WidgetNode.Panel.Bounds
               ? *WidgetNode.Panel.Bounds
               : *WidgetNode.Options.Bounds;
  }

  float fontSize(const Node &WidgetNode) const {
    return WidgetNode.Options.FontSize > 0 ? WidgetNode.Options.FontSize
           : WidgetNode.Options.Role == FontRole::Heading ? Style.HeadingSize
                                                          : Style.FontSize;
  }

  void cancel() {
    Active.clear();
    DragScroll.clear();
    Repeats.clear();
    SuppressNext = true;
  }

  size_t add(Kind Type, std::string ID, std::string Text,
             const WidgetOptions &Options = {}) {
    if (!Open || Stack.empty())
      ui::fail("widget declarations require an open frame");
    if (!ID.empty()) {
      ui::identifier(ID);
      if (IDs.contains(ID))
        ui::fail("duplicate widget or container ID: " + ID);
    } else if (Type != Kind::Label && Type != Kind::Image &&
               Type != Kind::Separator) {
      ui::fail("controls and containers require IDs");
    }
    const float Sizes[]{Options.Width, Options.Height, Options.FontSize};
    if (!ui::finite(Sizes) || Options.Width < 0 || Options.Height < 0 ||
        Options.FontSize < 0 ||
        (Options.Bounds && !ui::rectangle(*Options.Bounds)) ||
        (Options.TextColor && !ui::color(*Options.TextColor)) ||
        (Options.Role != FontRole::Body && Options.Role != FontRole::Heading) ||
        (Options.TextTone != Tone::Normal &&
         Options.TextTone != Tone::Secondary &&
         Options.TextTone != Tone::Destructive) ||
        (Options.Alignment != text::Alignment::Left &&
         Options.Alignment != text::Alignment::Center &&
         Options.Alignment != text::Alignment::Right))
      ui::fail("invalid widget options");
    const auto Index = Nodes.size();
    Node WidgetNode;
    WidgetNode.Type = Type;
    WidgetNode.ID = std::move(ID);
    WidgetNode.Text = std::move(Text);
    WidgetNode.Options = Options;
    WidgetNode.Parent = Stack.back();
    if (Type == Kind::Label || control(WidgetNode)) {
      const auto Font = Options.Font.value_or(
          Options.Role == FontRole::Heading ? Fonts.Heading : Fonts.Body);
      WidgetNode.Font = ui::take(Assets.font(Font));
      ui::font(*WidgetNode.Font);
      ui::take(Assets.texture(WidgetNode.Font->Atlas));
    }
    Nodes.push_back(std::move(WidgetNode));
    Nodes[Stack.back()].Children.push_back(Index);
    if (!Nodes[Index].ID.empty())
      IDs.emplace(Nodes[Index].ID, Index);
    return Index;
  }

  template <typename F> void declare(F Function) {
    if (Failure)
      return;
    Failure = ui::guard([&]() -> Error {
      Function();
      return Error::success();
    });
  }

  void measure(size_t Index, float Width, float Height, unsigned Depth = 0) {
    if (Depth > 64)
      ui::fail("widget nesting exceeds 64 levels");
    auto &WidgetNode = Nodes[Index];
    const auto Explicit = explicitBounds(WidgetNode);
    WidgetNode.Box.Width = Explicit ? declaredBounds(WidgetNode).Width
                           : WidgetNode.Options.Width > 0
                               ? WidgetNode.Options.Width
                               : Width;
    if (WidgetNode.Type == Kind::Panel && !Explicit)
      WidgetNode.Box.Width = std::min(WidgetNode.Panel.Width, Width);
    if (WidgetNode.Type == Kind::Scroll && WidgetNode.Scroll.Width > 0)
      WidgetNode.Box.Width = WidgetNode.Scroll.Width;
    WidgetNode.Box.Width = std::max(0.f, WidgetNode.Box.Width);
    if (WidgetNode.Type == Kind::Root) {
      WidgetNode.Box = {0, 0, Canvas.Width, Canvas.Height};
      for (auto Child : WidgetNode.Children)
        measure(Child, Canvas.Width, Canvas.Height, Depth + 1);
      return;
    }
    const float Padding = WidgetNode.Type == Kind::Panel ? Style.Padding : 0;
    const float HeightLimit =
        Explicit                        ? declaredBounds(WidgetNode).Height
        : WidgetNode.Options.Height > 0 ? WidgetNode.Options.Height
        : WidgetNode.Type == Kind::Scroll && WidgetNode.Scroll.Height > 0
            ? WidgetNode.Scroll.Height
            : Height;
    const float Scrollbar =
        WidgetNode.Type == Kind::Scroll ? 16.f + Style.Gap : 0;
    const auto InnerWidth =
        std::max(0.f, WidgetNode.Box.Width - 2 * Padding - Scrollbar);
    if (WidgetNode.Type == Kind::Label || control(WidgetNode)) {
      const auto TextWidth =
          std::max(1.f, WidgetNode.Box.Width -
                            (control(WidgetNode) ? 2 * Style.Padding : 0) -
                            (WidgetNode.Type == Kind::Check ? 32 : 0));
      const float AvailableText =
          WidgetNode.Type == Kind::Slider
              ? std::max(1.f, WidgetNode.Box.Width * .5f - Style.Padding)
              : TextWidth;
      WidgetNode.Layout = ui::take(text::layout(
          *WidgetNode.Font, WidgetNode.Text,
          {fontSize(WidgetNode), AvailableText, WidgetNode.Options.Alignment}));
      WidgetNode.Box.Height =
          control(WidgetNode)
              ? std::max(Style.ControlHeight,
                         WidgetNode.Layout.Height + 2 * Style.Padding)
              : WidgetNode.Layout.Height;
    } else if (WidgetNode.Type == Kind::Image) {
      WidgetNode.Box.Height = WidgetNode.Box.Width / WidgetNode.Aspect;
    } else if (WidgetNode.Type == Kind::Separator) {
      WidgetNode.Box.Height = std::max(Style.MarkerWidth, 1.f);
    } else {
      const auto AvailableHeight = std::max(0.f, HeightLimit - 2 * Padding);
      float Used = 0;
      size_t Fill = 0;
      size_t Flow = 0;
      for (auto Child : WidgetNode.Children)
        if (!explicitBounds(Nodes[Child]))
          ++Flow;
      for (auto Child : WidgetNode.Children) {
        auto &ChildNode = Nodes[Child];
        const bool Filling =
            WidgetNode.Type != Kind::Row && WidgetNode.Type != Kind::Scroll &&
            ChildNode.Type == Kind::Scroll && ChildNode.Scroll.Height == 0 &&
            !explicitBounds(ChildNode);
        if (Filling) {
          ++Fill;
          continue;
        }
        const auto ChildWidth =
            WidgetNode.Type == Kind::Row && Flow
                ? std::max(0.f, (InnerWidth - Style.Gap * (Flow - 1)) / Flow)
                : InnerWidth;
        measure(Child, ChildWidth, AvailableHeight, Depth + 1);
        if (!explicitBounds(ChildNode))
          Used = WidgetNode.Type == Kind::Row
                     ? std::max(Used, ChildNode.Box.Height)
                     : Used + ChildNode.Box.Height;
      }
      if (WidgetNode.Type != Kind::Row && Flow > 1)
        Used += Style.Gap * (Flow - 1);
      if (Fill) {
        const auto Remaining = std::max(0.f, AvailableHeight - Used) / Fill;
        for (auto Child : WidgetNode.Children) {
          auto &ChildNode = Nodes[Child];
          if (ChildNode.Type == Kind::Scroll && ChildNode.Scroll.Height == 0 &&
              !explicitBounds(ChildNode)) {
            measure(Child, InnerWidth, Remaining, Depth + 1);
            Used += ChildNode.Box.Height;
          }
        }
      }
      if (WidgetNode.Type == Kind::Scroll) {
        auto &ScrollContainer = Scrolls[WidgetNode.ID];
        ScrollContainer.State.ContentHeight = Used;
        WidgetNode.Box.Height =
            WidgetNode.Scroll.Height > 0 ? WidgetNode.Scroll.Height : Height;
      } else {
        WidgetNode.Box.Height = Used + 2 * Padding;
        if (WidgetNode.Type == Kind::Panel)
          WidgetNode.Box.Height = std::min(WidgetNode.Box.Height, Height);
      }
    }
    if (WidgetNode.Options.Height > 0)
      WidgetNode.Box.Height = WidgetNode.Options.Height;
    if (Explicit)
      WidgetNode.Box.Height = declaredBounds(WidgetNode).Height;
    const float Sizes[]{WidgetNode.Box.Width, WidgetNode.Box.Height};
    if (!ui::finite(Sizes) || WidgetNode.Box.Height < 0)
      ui::fail("widget layout overflow");
  }

  void arrange(size_t Index, float X, float Y, Rect Clip) {
    auto &WidgetNode = Nodes[Index];
    WidgetNode.Box.X = X;
    WidgetNode.Box.Y = Y;
    if (!ui::rectangle(WidgetNode.Box))
      ui::fail("widget placement overflow");
    WidgetNode.Clip = ui::intersect(Clip, WidgetNode.Box);
    const float Padding = WidgetNode.Type == Kind::Panel ? Style.Padding : 0;
    const float Bar = WidgetNode.Type == Kind::Scroll ? 16.f + Style.Gap : 0;
    WidgetNode.Inner = {X + Padding, Y + Padding,
                        std::max(0.f, WidgetNode.Box.Width - 2 * Padding - Bar),
                        std::max(0.f, WidgetNode.Box.Height - 2 * Padding)};
    float Offset = 0;
    if (WidgetNode.Type == Kind::Scroll) {
      auto &ScrollContainer = Scrolls[WidgetNode.ID];
      ScrollContainer.State.ViewHeight = WidgetNode.Inner.Height;
      const auto Maximum = std::max(0.f, ScrollContainer.State.ContentHeight -
                                             ScrollContainer.State.ViewHeight);
      ScrollContainer.State.Offset =
          ScrollContainer.Follow
              ? Maximum
              : std::clamp(ScrollContainer.State.Offset, 0.f, Maximum);
      ScrollContainer.State.AtEnd = Maximum - ScrollContainer.State.Offset <= 1;
      Offset = ScrollContainer.State.Offset;
    }
    const auto ChildClip = ui::intersect(WidgetNode.Clip, WidgetNode.Inner);
    float LayoutCursorX = WidgetNode.Inner.X;
    float LayoutCursorY = WidgetNode.Inner.Y - Offset;
    for (auto Child : WidgetNode.Children) {
      auto &ChildNode = Nodes[Child];
      float ChildX = LayoutCursorX;
      float ChildY = LayoutCursorY;
      if (explicitBounds(ChildNode)) {
        const auto DeclaredBounds = declaredBounds(ChildNode);
        ChildX = WidgetNode.Inner.X + DeclaredBounds.X;
        ChildY = WidgetNode.Inner.Y + DeclaredBounds.Y - Offset;
      } else if (ChildNode.Type == Kind::Panel) {
        const auto Anchor = static_cast<unsigned>(ChildNode.Panel.Placement);
        const auto HorizontalAlignment = Anchor % 3;
        const auto VerticalAlignment = Anchor / 3;
        float HorizontalOffset = Style.Margin;
        float VerticalOffset = Style.Margin;
        if (HorizontalAlignment == 1)
          HorizontalOffset = (WidgetNode.Inner.Width - ChildNode.Box.Width) / 2;
        else if (HorizontalAlignment != 0)
          HorizontalOffset =
              WidgetNode.Inner.Width - ChildNode.Box.Width - Style.Margin;
        if (VerticalAlignment == 1)
          VerticalOffset = (WidgetNode.Inner.Height - ChildNode.Box.Height) / 2;
        else if (VerticalAlignment != 0)
          VerticalOffset =
              WidgetNode.Inner.Height - ChildNode.Box.Height - Style.Margin;
        ChildX = WidgetNode.Inner.X + HorizontalOffset;
        ChildY = WidgetNode.Inner.Y + VerticalOffset - Offset;
      }
      arrange(Child, ChildX, ChildY, ChildClip);
      if (!explicitBounds(ChildNode)) {
        if (WidgetNode.Type == Kind::Row)
          LayoutCursorX += ChildNode.Box.Width + Style.Gap;
        else if (WidgetNode.Type != Kind::Root || ChildNode.Type != Kind::Panel)
          LayoutCursorY += ChildNode.Box.Height + Style.Gap;
      }
    }
  }

  void arrange() {
    if (!Nodes.empty())
      arrange(0, 0, 0, {0, 0, Canvas.Width, Canvas.Height});
  }

  size_t find(const std::string &ID) const {
    const auto NodeEntry = IDs.find(ID);
    return NodeEntry == IDs.end() ? 0 : NodeEntry->second;
  }

  size_t hit(float X, float Y, bool ScrollOnly = false) const {
    for (size_t I = Nodes.size(); I-- > 1;) {
      const auto &WidgetNode = Nodes[I];
      if (!ui::inside(WidgetNode.Clip, X, Y))
        continue;
      if (ScrollOnly && WidgetNode.Type == Kind::Scroll)
        return I;
      if (!ScrollOnly && control(WidgetNode) && WidgetNode.Options.Enabled)
        return I;
      if (WidgetNode.Type == Kind::Panel) {
        if (ScrollOnly) {
          auto Parent = WidgetNode.Parent;
          while (Parent && Nodes[Parent].Type != Kind::Scroll)
            Parent = Nodes[Parent].Parent;
          return Parent;
        }
        return 0;
      }
    }
    return 0;
  }

  Rect thumb(const Node &WidgetNode) const {
    const auto &ScrollState = Scrolls.at(WidgetNode.ID).State;
    const float Height =
        ScrollState.ContentHeight > 0
            ? std::min(WidgetNode.Box.Height,
                       std::max(24.f, WidgetNode.Box.Height *
                                          ScrollState.ViewHeight /
                                          ScrollState.ContentHeight))
            : WidgetNode.Box.Height;
    const auto Range =
        std::max(0.f, ScrollState.ContentHeight - ScrollState.ViewHeight);
    return {WidgetNode.Box.X + WidgetNode.Box.Width - 16,
            WidgetNode.Box.Y + (Range > 0 ? ScrollState.Offset / Range *
                                                (WidgetNode.Box.Height - Height)
                                          : 0),
            16, Height};
  }

  void scroll(size_t Index, float Offset) {
    auto &ScrollContainer = Scrolls[Nodes[Index].ID];
    ScrollContainer.Follow = false;
    ScrollContainer.State.Offset = Offset;
    arrange();
  }

  void reveal(size_t Index) {
    for (auto Parent = Nodes[Index].Parent; Parent;
         Parent = Nodes[Parent].Parent) {
      const auto &WidgetNode = Nodes[Parent];
      if (WidgetNode.Type != Kind::Scroll)
        continue;
      const auto Box = Nodes[Index].Box;
      auto Offset = Scrolls[WidgetNode.ID].State.Offset;
      if (Box.Height >= WidgetNode.Inner.Height || Box.Y < WidgetNode.Inner.Y)
        Offset += Box.Y - WidgetNode.Inner.Y;
      else if (Box.Y + Box.Height >
               WidgetNode.Inner.Y + WidgetNode.Inner.Height)
        Offset +=
            Box.Y + Box.Height - WidgetNode.Inner.Y - WidgetNode.Inner.Height;
      scroll(Parent, Offset);
    }
  }

  void activate(size_t Index, Results &Result) {
    auto &WidgetNode = Nodes[Index];
    if (WidgetNode.Type == Kind::Button)
      Result.Clicked.insert(WidgetNode.ID);
    if (WidgetNode.Type == Kind::Check) {
      WidgetNode.Checked = !WidgetNode.Checked;
      Result.Checked[WidgetNode.ID] = WidgetNode.Checked;
    }
  }

  void value(size_t Index, float Value, Results &Result) {
    auto &WidgetNode = Nodes[Index];
    Value = std::clamp(Value, WidgetNode.Min, WidgetNode.Max);
    Value = static_cast<float>(std::clamp(
        double(WidgetNode.Min) +
            std::round((double(Value) - WidgetNode.Min) / WidgetNode.Step) *
                WidgetNode.Step,
        double(WidgetNode.Min), double(WidgetNode.Max)));
    if (Value != WidgetNode.Value) {
      WidgetNode.Value = Value;
      Result.Values[WidgetNode.ID] = Value;
    }
  }

  Rect track(const Node &WidgetNode) const {
    return {WidgetNode.Box.X + WidgetNode.Box.Width * .55f,
            WidgetNode.Box.Y + WidgetNode.Box.Height / 2 - 2,
            std::max(1.f, WidgetNode.Box.Width * .45f - Style.Padding), 4};
  }

  void key(KeyCode Key, bool Shift, Results &Result) {
    auto Index = find(Focus);
    if (Key == KeyCode::Tab || Key == KeyCode::Up || Key == KeyCode::Down) {
      Shift = Key == KeyCode::Up || (Key == KeyCode::Tab && Shift);
      std::vector<size_t> Controls;
      for (size_t I = 1; I < Nodes.size(); ++I)
        if (control(Nodes[I]) && Nodes[I].Options.Enabled)
          Controls.push_back(I);
      if (Controls.empty())
        return;
      auto Found = std::find(Controls.begin(), Controls.end(), Index);
      size_t Position = Found == Controls.end()
                            ? (Shift ? 0 : Controls.size() - 1)
                            : static_cast<size_t>(Found - Controls.begin());
      Position = Shift ? (Position + Controls.size() - 1) % Controls.size()
                       : (Position + 1) % Controls.size();
      Index = Controls[Position];
      Focus = Nodes[Index].ID;
      reveal(Index);
      return;
    }
    if (Index && Nodes[Index].Options.Enabled) {
      if (Key == KeyCode::Enter || Key == KeyCode::Space ||
          Key == KeyCode::KpEnter)
        activate(Index, Result);
      if (Nodes[Index].Type == Kind::Slider &&
          (Key == KeyCode::Left || Key == KeyCode::Right))
        value(Index,
              Nodes[Index].Value +
                  (Key == KeyCode::Left ? -1 : 1) * Nodes[Index].Step,
              Result);
    }
    size_t Scroll = Index;
    if (Scroll && Nodes[Scroll].Type != Kind::Scroll)
      Scroll = Nodes[Scroll].Parent;
    while (Scroll && Nodes[Scroll].Type != Kind::Scroll)
      Scroll = Nodes[Scroll].Parent;
    if (!Scroll)
      for (size_t I = 1; I < Nodes.size(); ++I)
        if (Nodes[I].Type == Kind::Scroll &&
            Nodes[I].Scroll.KeyboardNavigation) {
          Scroll = I;
          break;
        }
    if (!Scroll || !Nodes[Scroll].Scroll.KeyboardNavigation)
      return;
    const auto ScrollState = Scrolls[Nodes[Scroll].ID].State;
    if (Key == KeyCode::PageUp)
      scroll(Scroll, ScrollState.Offset - ScrollState.ViewHeight * .9f);
    if (Key == KeyCode::PageDown)
      scroll(Scroll, ScrollState.Offset + ScrollState.ViewHeight * .9f);
    if (Key == KeyCode::Home)
      scroll(Scroll, 0);
    if (Key == KeyCode::End)
      scroll(Scroll, ScrollState.ContentHeight);
  }

  Results interact() {
    Results Result;
    if (const auto Index = find(Active);
        !Index || !Nodes[Index].Options.Enabled)
      Active.clear();
    if (const auto Index = find(DragScroll);
        !Index || Nodes[Index].Type != Kind::Scroll)
      DragScroll.clear();
    auto FocusIndex = find(Focus);
    if (!FocusIndex || !Nodes[FocusIndex].Options.Enabled ||
        (!control(Nodes[FocusIndex]) && Nodes[FocusIndex].Type != Kind::Scroll))
      Focus.clear();
    const auto Requested = find(RequestedFocus);
    if (Requested && Nodes[Requested].Options.Enabled) {
      Focus = RequestedFocus;
      RequestedFocus.clear();
      reveal(Requested);
    }
    if (Mode.Modal && Focus.empty())
      for (size_t I = 1; I < Nodes.size(); ++I)
        if (control(Nodes[I]) && Nodes[I].Options.Enabled) {
          Focus = Nodes[I].ID;
          break;
        }
    if (!Mode.Interactive || !Mode.Focused || !Canvas.Width) {
      cancel();
      Through = Input.sequence();
      Result.Focused = Focus;
      return Result;
    }
    if (SuppressNext) {
      Through = Input.sequence();
      SuppressNext = false;
    }
    auto [MX, MY] = Input.mousePosition();
    const float Mouse[]{MX, MY};
    if (!ui::finite(Mouse))
      ui::fail("invalid widget pointer position");
    const float MouseX = MX / View.WindowWidth * Canvas.Width;
    const float MouseY = MY / View.WindowHeight * Canvas.Height;
    bool LeftShift = Input.isButtonDownAtStart(KeyCode::LeftShift);
    bool RightShift = Input.isButtonDownAtStart(KeyCode::RightShift);
    bool Shift = LeftShift || RightShift;
    auto Repeatable = [](KeyCode K) {
      return K == KeyCode::Tab || K == KeyCode::Up || K == KeyCode::Down ||
             K == KeyCode::Left || K == KeyCode::Right ||
             K == KeyCode::PageUp || K == KeyCode::PageDown ||
             K == KeyCode::Home || K == KeyCode::End;
    };
    for (const auto &Event : Input.transitions()) {
      if (Event.Sequence <= Through)
        continue;
      if (Event.Control.Key == KeyCode::LeftShift)
        LeftShift = Event.Down;
      if (Event.Control.Key == KeyCode::RightShift)
        RightShift = Event.Down;
      Shift = LeftShift || RightShift;
      if (Event.Control.Key != KeyCode::Unknown) {
        if (Event.Down) {
          key(Event.Control.Key, Shift, Result);
          if (Repeatable(Event.Control.Key))
            Repeats[Event.Control.Key] = Time + .4;
        } else {
          Repeats.erase(Event.Control.Key);
        }
      }
      if (Mode.MouseCaptured || Event.Control.Mouse != MouseButton::Left)
        continue;
      const auto X = Event.X / View.WindowWidth * Canvas.Width;
      const auto Y = Event.Y / View.WindowHeight * Canvas.Height;
      const float Position[]{X, Y};
      if (!ui::finite(Position))
        ui::fail("widget pointer coordinate overflow");
      const auto Hit = hit(X, Y);
      if (Event.Down) {
        const auto ScrollIndex = hit(X, Y, true);
        if (ScrollIndex &&
            X >= Nodes[ScrollIndex].Box.X + Nodes[ScrollIndex].Box.Width - 16) {
          const auto Thumb = thumb(Nodes[ScrollIndex]);
          DragScroll = Nodes[ScrollIndex].ID;
          DragOffset = ui::inside(Thumb, X, Y) ? Y - Thumb.Y : Thumb.Height / 2;
          Focus = DragScroll;
        } else if (Hit) {
          Focus = Active = Nodes[Hit].ID;
          if (Nodes[Hit].Type == Kind::Slider) {
            const auto Track = track(Nodes[Hit]);
            value(Hit,
                  Nodes[Hit].Min + (X - Track.X) / Track.Width *
                                       (Nodes[Hit].Max - Nodes[Hit].Min),
                  Result);
          }
        } else {
          Active.clear();
        }
      } else {
        const auto Index = find(Active);
        if (Index && Index == Hit && Nodes[Index].Options.Enabled)
          activate(Index, Result);
        Active.clear();
        DragScroll.clear();
      }
    }
    if (!Mode.MouseCaptured && Input.isMouseButtonDown(MouseButton::Left)) {
      const auto Index = find(Active);
      if (Index && Nodes[Index].Options.Enabled &&
          Nodes[Index].Type == Kind::Slider) {
        const auto Track = track(Nodes[Index]);
        value(Index,
              Nodes[Index].Min + (MouseX - Track.X) / Track.Width *
                                     (Nodes[Index].Max - Nodes[Index].Min),
              Result);
      }
      const auto ScrollIndex = find(DragScroll);
      if (ScrollIndex && Nodes[ScrollIndex].Type == Kind::Scroll) {
        const auto &WidgetNode = Nodes[ScrollIndex];
        const auto Thumb = thumb(WidgetNode);
        const auto &ScrollState = Scrolls[WidgetNode.ID].State;
        const auto Travel = WidgetNode.Box.Height - Thumb.Height;
        if (Travel > 0)
          scroll(ScrollIndex, (MouseY - WidgetNode.Box.Y - DragOffset) /
                                  Travel *
                                  std::max(0.f, ScrollState.ContentHeight -
                                                    ScrollState.ViewHeight));
      }
    }
    if (!Mode.MouseCaptured) {
      const auto ScrollIndex = hit(MouseX, MouseY, true);
      const auto Wheel = Input.mouseScroll(Through).second;
      if (!std::isfinite(Wheel))
        ui::fail("invalid widget wheel delta");
      if (ScrollIndex && Wheel != 0)
        scroll(ScrollIndex, Scrolls[Nodes[ScrollIndex].ID].State.Offset -
                                Wheel * Nodes[ScrollIndex].Scroll.WheelStep);
    }
    if (NewSnapshot)
      for (auto RepeatEntry = Repeats.begin(); RepeatEntry != Repeats.end();) {
        if (!Input.isKeyDown(RepeatEntry->first)) {
          RepeatEntry = Repeats.erase(RepeatEntry);
        } else {
          unsigned Count = 0;
          while (Time >= RepeatEntry->second && Count++ < 8) {
            key(RepeatEntry->first,
                Input.isKeyDown(KeyCode::LeftShift) ||
                    Input.isKeyDown(KeyCode::RightShift),
                Result);
            RepeatEntry->second += .07;
          }
          RepeatEntry->second = std::max(RepeatEntry->second, Time);
          ++RepeatEntry;
        }
      }
    if (!find(Active))
      Active.clear();
    if (!find(DragScroll))
      DragScroll.clear();
    Through = std::max(Through, Input.sequence());
    Result.WantsKeyboard = Mode.Modal || !Focus.empty();
    Result.WantsMouse = Mode.Modal || !Active.empty() || !DragScroll.empty();
    if (!Mode.MouseCaptured)
      for (const auto &WidgetNode : Nodes)
        if (WidgetNode.Type == Kind::Panel &&
            ui::inside(WidgetNode.Clip, MouseX, MouseY))
          Result.WantsMouse = true;
    Result.Focused = Focus;
    return Result;
  }

  void border(const Node &WidgetNode, Color Color) {
    if (Style.MarkerWidth <= 0)
      return;
    auto Seed = hash(WidgetNode.ID);
    constexpr unsigned Segments = 8;
    for (unsigned I = 0; I < Segments; ++I) {
      const float Jitter =
          (float((Seed >> (I * 4)) & 7) / 7 - .5f) * Style.MarkerWidth;
      const auto &Bounds = WidgetNode.Box;
      const float SegmentWidth = Bounds.Width / Segments;
      const float SegmentHeight = Bounds.Height / Segments;
      ui::quad(Draw,
               {Bounds.X + I * SegmentWidth, Bounds.Y + Jitter,
                SegmentWidth + .5f, Style.MarkerWidth},
               Color, WidgetNode.Clip);
      ui::quad(Draw,
               {Bounds.X + I * SegmentWidth,
                Bounds.Y + Bounds.Height - Style.MarkerWidth + Jitter,
                SegmentWidth + .5f, Style.MarkerWidth},
               Color, WidgetNode.Clip);
      ui::quad(Draw,
               {Bounds.X + Jitter, Bounds.Y + I * SegmentHeight,
                Style.MarkerWidth, SegmentHeight + .5f},
               Color, WidgetNode.Clip);
      ui::quad(Draw,
               {Bounds.X + Bounds.Width - Style.MarkerWidth + Jitter,
                Bounds.Y + I * SegmentHeight, Style.MarkerWidth,
                SegmentHeight + .5f},
               Color, WidgetNode.Clip);
    }
  }

  void nineSlice(const Rect &Bounds, const NineSlice &Slice, const Rect &Clip,
                 const std::optional<renderer::ShaderProgram> &Program,
                 float AlphaScale = 1.0f) {
    const auto Texture = ui::take(Assets.texture(Slice.Texture));
    const auto Image = ui::take(Assets.image(Texture->Image));
    const float ImageWidth = static_cast<float>(Image->Width);
    const float ImageHeight = static_cast<float>(Image->Height);
    if (Bounds.Width <= 0 || Bounds.Height <= 0 || ImageWidth <= 0 ||
        ImageHeight <= 0)
      return;
    const float B =
        std::min({Slice.BorderPixels, Bounds.Width * .5f, Bounds.Height * .5f,
                  ImageWidth * .5f, ImageHeight * .5f});
    const float U0 = B / ImageWidth;
    const float V0 = B / ImageHeight;
    const float U1 = 1.0f - U0;
    const float V1 = 1.0f - V0;
    const float X[]{Bounds.X, Bounds.X + B, Bounds.X + Bounds.Width - B,
                    Bounds.X + Bounds.Width};
    const float Y[]{Bounds.Y, Bounds.Y + B, Bounds.Y + Bounds.Height - B,
                    Bounds.Y + Bounds.Height};
    const float U[]{0, U0, U1, 1};
    const float V[]{0, V0, V1, 1};
    auto Tint = Slice.Tint;
    Tint[3] *= AlphaScale;
    for (unsigned Row = 0; Row < 3; ++Row) {
      const float H = Y[Row + 1] - Y[Row];
      const float VH = V[Row + 1] - V[Row];
      if (H <= 0 || VH <= 0)
        continue;
      for (unsigned Col = 0; Col < 3; ++Col) {
        const float W = X[Col + 1] - X[Col];
        const float UW = U[Col + 1] - U[Col];
        if (W <= 0 || UW <= 0)
          continue;
        Draw.quad({{X[Col], Y[Row], W, H},
                   {U[Col], V[Row], UW, VH},
                   Tint,
                   Slice.Texture,
                   Clip,
                   Program});
      }
    }
  }

  void paint(size_t Index, size_t Hot) {
    const auto &WidgetNode = Nodes[Index];
    const auto &Program = WidgetNode.Options.ProgramOverride
                              ? WidgetNode.Options.ProgramOverride
                              : Style.ProgramOverride;
    if (WidgetNode.Type == Kind::Panel) {
      const auto &Background = WidgetNode.Options.Background
                                   ? WidgetNode.Options.Background
                                   : Style.PanelBackground;
      if (Background) {
        nineSlice(WidgetNode.Box, *Background, WidgetNode.Clip, Program);
      } else {
        ui::quad(Draw, WidgetNode.Box, Style.Panel, WidgetNode.Clip);
        border(WidgetNode, Style.MarkerOutline);
      }
    }
    if (control(WidgetNode)) {
      const auto &Background =
          WidgetNode.Options.Background
              ? WidgetNode.Options.Background
              : (WidgetNode.ID == Active && Style.PressedBackground
                     ? Style.PressedBackground
                     : (Index == Hot && Style.HoverBackground
                            ? Style.HoverBackground
                            : Style.ControlBackground));
      if (Background) {
        nineSlice(WidgetNode.Box, *Background, WidgetNode.Clip, Program,
                  WidgetNode.Options.Enabled ? 1.0f : .5f);
      } else {
        auto Color = Style.Control;
        if (Index == Hot)
          for (unsigned I = 0; I < 3; ++I)
            Color[I] = std::min(1.f, Color[I] + .045f);
        if (WidgetNode.ID == Active)
          Color = Style.Accent;
        if (!WidgetNode.Options.Enabled)
          Color[3] *= .5f;
        ui::quad(Draw, WidgetNode.Box, Color, WidgetNode.Clip);
        border(WidgetNode, Focus == WidgetNode.ID && WidgetNode.Options.Enabled
                               ? Style.Accent
                               : Style.MarkerOutline);
      }
      if (WidgetNode.Type == Kind::Check) {
        Rect Box{WidgetNode.Box.X + 8,
                 WidgetNode.Box.Y + (WidgetNode.Box.Height - 20) / 2, 20, 20};
        ui::quad(Draw, Box, Style.MarkerOutline, WidgetNode.Clip);
        if (WidgetNode.Checked)
          ui::quad(Draw, {Box.X + 4, Box.Y + 4, 12, 12}, Style.Accent,
                   WidgetNode.Clip);
      }
      if (WidgetNode.Type == Kind::Slider) {
        const auto Track = track(WidgetNode);
        ui::quad(Draw, Track, Style.MarkerOutline, WidgetNode.Clip);
        const auto X = Track.X + Track.Width *
                                     (WidgetNode.Value - WidgetNode.Min) /
                                     (WidgetNode.Max - WidgetNode.Min);
        ui::quad(Draw, {X - 5, Track.Y - 8, 10, 20}, Style.Accent,
                 WidgetNode.Clip);
      }
    }
    if (WidgetNode.Type == Kind::Separator)
      ui::quad(Draw, WidgetNode.Box, Style.MarkerOutline, WidgetNode.Clip);
    if (WidgetNode.Type == Kind::Image) {
      float ImageWidth = WidgetNode.Box.Width;
      float ImageHeight = ImageWidth / WidgetNode.Aspect;
      if (ImageHeight > WidgetNode.Box.Height) {
        ImageHeight = WidgetNode.Box.Height;
        ImageWidth = ImageHeight * WidgetNode.Aspect;
      }
      Draw.quad({{WidgetNode.Box.X + (WidgetNode.Box.Width - ImageWidth) / 2,
                  WidgetNode.Box.Y + (WidgetNode.Box.Height - ImageHeight) / 2,
                  ImageWidth, ImageHeight},
                 {0, 0, 1, 1},
                 {1, 1, 1, 1},
                 WidgetNode.Texture,
                 WidgetNode.Clip,
                 {}});
    }
    if (WidgetNode.Type == Kind::Label || control(WidgetNode)) {
      const float Padding = control(WidgetNode) ? Style.Padding : 0;
      const float Check = WidgetNode.Type == Kind::Check ? 32.f : 0;
      const Rect Bounds{
          WidgetNode.Box.X + Padding + Check,
          WidgetNode.Box.Y +
              (control(WidgetNode)
                   ? (WidgetNode.Box.Height - WidgetNode.Layout.Height) / 2
                   : 0),
          std::max(0.f,
                   (WidgetNode.Type == Kind::Slider ? WidgetNode.Box.Width * .5f
                                                    : WidgetNode.Box.Width) -
                       2 * Padding - Check),
          WidgetNode.Layout.Height};
      auto Color = WidgetNode.Options.TextColor.value_or(
          WidgetNode.Options.TextTone == Tone::Secondary ? Style.SecondaryText
          : WidgetNode.Options.TextTone == Tone::Destructive ? Style.Destructive
                                                             : Style.Text);
      if (!WidgetNode.Options.Enabled)
        Color[3] *= .45f;
      ui::require(text::draw(Draw, *WidgetNode.Font, WidgetNode.Layout, Bounds,
                             Color, WidgetNode.Clip));
    }
    for (auto Child : WidgetNode.Children)
      paint(Child, Hot);
    if (WidgetNode.Type == Kind::Scroll &&
        Scrolls[WidgetNode.ID].State.ContentHeight > WidgetNode.Box.Height) {
      ui::quad(Draw,
               {WidgetNode.Box.X + WidgetNode.Box.Width - 16, WidgetNode.Box.Y,
                16, WidgetNode.Box.Height},
               Style.Control, WidgetNode.Clip);
      ui::quad(Draw, thumb(WidgetNode), Style.Accent, WidgetNode.Clip);
    }
  }

  void paint() {
    renderer::Draw2D Previous = std::move(Draw);
    try {
      Draw = {};
      Draw.setCanvas(Canvas.Width, Canvas.Height);
      const auto [X, Y] = Input.mousePosition();
      const auto Hot = Mode.Focused && !Mode.MouseCaptured &&
                               Mode.Interactive && View.WindowWidth &&
                               View.WindowHeight
                           ? hit(X / View.WindowWidth * Canvas.Width,
                                 Y / View.WindowHeight * Canvas.Height)
                           : 0;
      paint(0, Hot);
    } catch (...) {
      Draw = std::move(Previous);
      throw;
    }
  }
};

Context::Context(std::unique_ptr<Impl> State) : State(std::move(State)) {}

Context::~Context() = default;

bool Results::clicked(const std::string &ID) const {
  return Clicked.contains(ID);
}

Expected<std::unique_ptr<Context>>
Context::create(assets::AssetManager &Assets, const assets::FontPair &Fonts,
                const widgets::Theme &Theme) {
  return ui::guard([&]() -> Expected<std::unique_ptr<Context>> {
    ui::theme(Theme);
    for (auto Handle : {Fonts.Body, Fonts.Heading}) {
      const auto Font = ui::take(Assets.font(Handle));
      ui::font(*Font);
      ui::take(Assets.texture(Font->Atlas));
    }
    auto State = std::make_unique<Impl>(Assets);
    State->Fonts = Fonts;
    State->Style = Theme;
    return std::unique_ptr<Context>(new Context(std::move(State)));
  });
}

Error Context::beginFrame(const platform::input::InputSnapshot &Input,
                          const widgets::Viewport &Viewport,
                          double RealDeltaTime, const InputOptions &Options) {
  return ui::guard([&]() -> Error {
    auto &WidgetState = *State;
    if (WidgetState.Open)
      return makeError("tengine: widget frame is already open");
    if (!std::isfinite(RealDeltaTime) || RealDeltaTime < 0)
      return makeError("tengine: invalid widget elapsed time");
    const auto Canvas =
        ui::canvas(Viewport, WidgetState.Style.Scale * WidgetState.UserScale);
    for (auto Handle : {WidgetState.Fonts.Body, WidgetState.Fonts.Heading})
      ui::font(*ui::take(WidgetState.Assets.font(Handle)));
    if (!sameViewport(WidgetState.View, Viewport) ||
        WidgetState.Reset != Input.resetGeneration() ||
        WidgetState.Mode.Interactive != Options.Interactive ||
        WidgetState.Mode.Focused != Options.Focused ||
        WidgetState.Mode.Modal != Options.Modal ||
        WidgetState.Mode.MouseCaptured != Options.MouseCaptured) {
      if (WidgetState.Ready || WidgetState.Reset != Input.resetGeneration())
        WidgetState.cancel();
    }
    if (!Options.Focused || !Options.Interactive)
      WidgetState.Focus.clear();

    // Advance interaction time once per input snapshot, not once per redraw.
    WidgetState.NewSnapshot = WidgetState.Generation != Input.generation() ||
                              WidgetState.Reset != Input.resetGeneration();
    if (WidgetState.NewSnapshot)
      WidgetState.Time += std::min(RealDeltaTime, .25);
    if (WidgetState.Reset != Input.resetGeneration())
      WidgetState.Through = 0;
    WidgetState.Generation = Input.generation();
    WidgetState.Reset = Input.resetGeneration();
    WidgetState.Input = Input;
    WidgetState.Mode = Options;
    WidgetState.View = Viewport;
    WidgetState.Canvas = Canvas;
    WidgetState.DrawingOnly = false;
    WidgetState.Open = true;
    WidgetState.Ready = false;
    WidgetState.Failure = {};
    WidgetState.Completed.reset();
    WidgetState.Draw = {};
    WidgetState.Draw.setCanvas(Canvas.Width, Canvas.Height);
    WidgetState.Nodes.clear();
    WidgetState.Nodes.emplace_back();
    WidgetState.Stack = {0};
    WidgetState.IDs.clear();
    return Error::success();
  });
}

void Context::beginPanel(const std::string &ID, const PanelOptions &Options) {
  State->declare([&] {
    if (!std::isfinite(Options.Width) || Options.Width <= 0 ||
        static_cast<unsigned>(Options.Placement) >
            static_cast<unsigned>(Anchor::BottomRight) ||
        (Options.Bounds && !ui::rectangle(*Options.Bounds)))
      ui::fail("invalid panel options");
    const auto Index = State->add(Impl::Kind::Panel, ID, "");
    State->Nodes[Index].Panel = Options;
    State->Stack.push_back(Index);
  });
}

void Context::beginRow(const std::string &ID) {
  State->declare(
      [&] { State->Stack.push_back(State->add(Impl::Kind::Row, ID, "")); });
}

void Context::beginColumn(const std::string &ID) {
  State->declare(
      [&] { State->Stack.push_back(State->add(Impl::Kind::Column, ID, "")); });
}

void Context::beginScroll(const std::string &ID, const ScrollOptions &Options) {
  State->declare([&] {
    const float Sizes[]{Options.Width, Options.Height, Options.WheelStep};
    if (!ui::finite(Sizes) || Options.Width < 0 || Options.Height < 0 ||
        Options.WheelStep <= 0)
      ui::fail("invalid scroll options");
    const auto Index = State->add(Impl::Kind::Scroll, ID, "");
    State->Nodes[Index].Scroll = Options;
    State->Scrolls.try_emplace(ID);
    State->Stack.push_back(Index);
  });
}

void Context::endContainer() {
  State->declare([&] {
    if (!State->Open || State->Stack.size() <= 1)
      ui::fail("unbalanced widget containers");
    State->Stack.pop_back();
  });
}

void Context::label(std::string Text, const WidgetOptions &Options) {
  State->declare(
      [&] { State->add(Impl::Kind::Label, "", std::move(Text), Options); });
}

void Context::heading(std::string Text, const WidgetOptions &Options) {
  auto Heading = Options;
  Heading.Role = FontRole::Heading;
  label(std::move(Text), Heading);
}

void Context::separator() {
  State->declare([&] { State->add(Impl::Kind::Separator, "", ""); });
}

void Context::image(assets::TextureHandle Texture, float Aspect,
                    const WidgetOptions &Options) {
  State->declare([&] {
    if (!std::isfinite(Aspect) || Aspect <= 0)
      ui::fail("invalid image aspect ratio");
    ui::take(State->Assets.texture(Texture));
    const auto Index = State->add(Impl::Kind::Image, "", "", Options);
    State->Nodes[Index].Texture = Texture;
    State->Nodes[Index].Aspect = Aspect;
  });
}

void Context::button(const std::string &ID, std::string Text,
                     const WidgetOptions &Options) {
  State->declare(
      [&] { State->add(Impl::Kind::Button, ID, std::move(Text), Options); });
}

void Context::checkbox(const std::string &ID, std::string Text, bool Value,
                       const WidgetOptions &Options) {
  State->declare([&] {
    const auto Index =
        State->add(Impl::Kind::Check, ID, std::move(Text), Options);
    State->Nodes[Index].Checked = Value;
  });
}

void Context::slider(const std::string &ID, std::string Text, float Value,
                     float Min, float Max, float Step,
                     const WidgetOptions &Options) {
  State->declare([&] {
    const float Values[]{Value, Min, Max, Step, Max - Min};
    if (!ui::finite(Values) || Min >= Max || Step < 0)
      ui::fail("invalid slider values");
    const auto Index =
        State->add(Impl::Kind::Slider, ID, std::move(Text), Options);
    auto &WidgetNode = State->Nodes[Index];
    WidgetNode.Value = std::clamp(Value, Min, Max);
    WidgetNode.Min = Min;
    WidgetNode.Max = Max;
    WidgetNode.Step = Step > 0 ? Step : (Max - Min) / 100;
    if (WidgetNode.Step <= 0)
      ui::fail("slider step underflow");
  });
}

Expected<Results> Context::endFrame() {
  return ui::guard([&]() -> Expected<Results> {
    auto &WidgetState = *State;
    if (!WidgetState.Open)
      return makeError("tengine: widget frame is not open");
    WidgetState.Open = false;
    if (WidgetState.Failure)
      return WidgetState.Failure;
    if (WidgetState.Stack.size() != 1)
      return makeError("tengine: widget containers are unbalanced");
    if (!WidgetState.Canvas.Width || !WidgetState.Canvas.Height) {
      if (!WidgetState.DrawingOnly) {
        WidgetState.cancel();
        WidgetState.Through = WidgetState.Input.sequence();
      }
      WidgetState.Ready = true;
      WidgetState.Completed = Results{};
      return *WidgetState.Completed;
    }

    // Measure, arrange, process input, then paint.
    WidgetState.measure(0, WidgetState.Canvas.Width, WidgetState.Canvas.Height);
    WidgetState.arrange();
    auto Result = WidgetState.DrawingOnly ? Results{} : WidgetState.interact();
    WidgetState.Completed = Result;
    WidgetState.paint();
    WidgetState.Ready = true;
    return Result;
  });
}

Expected<Results> detail::Access::finish(Context &Context) {
  if (Context.State->Open)
    return Context.endFrame();
  if (Context.State->Completed)
    return *Context.State->Completed;
  return makeError("tengine: custom widget frame failed to complete");
}

Error detail::Access::beginDrawing(Context &Context, const Viewport &Viewport) {
  return ui::guard([&]() -> Error {
    auto &WidgetState = *Context.State;
    if (WidgetState.Open)
      return makeError("tengine: widget frame is already open");
    const auto Canvas =
        ui::canvas(Viewport, WidgetState.Style.Scale * WidgetState.UserScale);
    for (auto Handle : {WidgetState.Fonts.Body, WidgetState.Fonts.Heading})
      ui::font(*ui::take(WidgetState.Assets.font(Handle)));
    WidgetState.View = Viewport;
    WidgetState.Canvas = Canvas;
    WidgetState.DrawingOnly = true;
    WidgetState.Open = true;
    WidgetState.Ready = false;
    WidgetState.Failure = {};
    WidgetState.Draw = {};
    WidgetState.Draw.setCanvas(Canvas.Width, Canvas.Height);
    WidgetState.Nodes.clear();
    WidgetState.Nodes.emplace_back();
    WidgetState.Stack = {0};
    WidgetState.IDs.clear();
    return Error::success();
  });
}

Error Context::appendTo(renderer::Draw2D &Screen) const {
  return ui::guard([&]() -> Error {
    const auto &WidgetState = *State;
    if (!WidgetState.Ready)
      return makeError("tengine: widget drawing requires a completed frame");
    for (const auto &WidgetNode : WidgetState.Nodes) {
      if (WidgetNode.Font)
        ui::take(WidgetState.Assets.font(WidgetNode.Options.Font.value_or(
            WidgetNode.Options.Role == FontRole::Heading
                ? WidgetState.Fonts.Heading
                : WidgetState.Fonts.Body)));
      if (WidgetNode.Type == Impl::Kind::Image)
        ui::take(WidgetState.Assets.texture(WidgetNode.Texture));
    }
    Screen.append(WidgetState.Draw);
    return Error::success();
  });
}

Expected<ScrollState> Context::scrollState(const std::string &ID) const {
  const auto ScrollEntry = State->Scrolls.find(ID);
  if (ScrollEntry == State->Scrolls.end())
    return makeError("tengine: unknown scroll container: " + ID);
  return ScrollEntry->second.State;
}

Error Context::setScrollOffset(const std::string &ID, float Offset) {
  return ui::guard([&]() -> Error {
    const auto ScrollEntry = State->Scrolls.find(ID);
    if (ScrollEntry == State->Scrolls.end() || !std::isfinite(Offset))
      return makeError("tengine: invalid scroll offset or container");
    ScrollEntry->second.State.Offset = std::max(0.f, Offset);
    ScrollEntry->second.Follow = false;
    if (State->Ready) {
      State->arrange();
      State->paint();
    }
    return Error::success();
  });
}

Error Context::scrollToEnd(const std::string &ID) {
  return ui::guard([&]() -> Error {
    const auto ScrollEntry = State->Scrolls.find(ID);
    if (ScrollEntry == State->Scrolls.end())
      return makeError("tengine: unknown scroll container");
    ScrollEntry->second.Follow = true;
    if (State->Ready) {
      State->arrange();
      State->paint();
    }
    return Error::success();
  });
}

Error Context::reveal(const std::string &ContainerID,
                      const std::string &WidgetID) {
  return ui::guard([&]() -> Error {
    const auto Container = State->find(ContainerID);
    const auto Widget = State->find(WidgetID);
    if (!State->Ready || !Container || !Widget ||
        State->Nodes[Container].Type != Impl::Kind::Scroll)
      return makeError(
          "tengine: reveal requires completed layout and known IDs");
    auto Parent = State->Nodes[Widget].Parent;
    while (Parent && Parent != Container)
      Parent = State->Nodes[Parent].Parent;
    if (!Parent)
      return makeError(
          "tengine: widget is outside the requested scroll container");
    State->reveal(Widget);
    State->paint();
    return Error::success();
  });
}

void Context::cancelInteraction() { State->cancel(); }

void Context::requestFocus(std::string ID) {
  State->RequestedFocus = std::move(ID);
}

std::string Context::focused() const { return State->Focus; }

Error Context::setScale(float Scale) {
  if (!std::isfinite(Scale) || Scale <= 0)
    return makeError("tengine: presentation scale must be finite and positive");
  if (State->UserScale != Scale) {
    State->UserScale = Scale;
    State->Ready = false;
    State->cancel();
  }
  return Error::success();
}

std::optional<Rect> Context::bounds(const std::string &ID) const {
  const auto Index = State->find(ID);
  return State->Ready && Index ? std::optional<Rect>{State->Nodes[Index].Box}
                               : std::nullopt;
}
} // namespace tengine::presentation::widgets

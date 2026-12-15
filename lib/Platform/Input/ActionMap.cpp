#include "tengine/Platform/Input/Actions.h"

#include <algorithm>
#include <cmath>
#include <map>
#include <utility>

namespace tengine::platform::input {

static bool valid(const std::vector<Button> &Buttons) {
  return std::all_of(Buttons.begin(), Buttons.end(),
                     [](Button Control) { return Control.isValid(); });
}

static bool valid(const AxisBindings &Axis) {
  return valid(Axis.Negative) && valid(Axis.Positive) &&
         (!Axis.Negative.empty() || !Axis.Positive.empty());
}

static bool contains(const std::vector<Button> &Buttons, Button Control) {
  return std::find(Buttons.begin(), Buttons.end(), Control) != Buttons.end();
}

static std::vector<Button> held(const InputSnapshot &Snapshot, bool AtStart) {
  std::vector<Button> Result;
  auto Add = [&](Button Control) {
    if (AtStart ? Snapshot.isButtonDownAtStart(Control)
                : Snapshot.isButtonDown(Control))
      Result.push_back(Control);
  };
  for (size_t I = 1; I < static_cast<size_t>(KeyCode::Count); ++I)
    Add(static_cast<KeyCode>(I));
  for (size_t I = 1; I < static_cast<size_t>(MouseButton::Count); ++I)
    Add(static_cast<MouseButton>(I));
  return Result;
}

struct ActionView::State {
  struct Value {
    BindingKind Kind = BindingKind::Action;
    ActionState Action;
    std::pair<float, float> Vector{};
  };

  std::map<std::string, Value> Values;
};

ActionView::ActionView(std::shared_ptr<const State> Data)
    : Data(std::move(Data)) {}

ActionState ActionView::action(const std::string &Name) const {
  if (Data) {
    auto ActionEntry = Data->Values.find(Name);
    if (ActionEntry != Data->Values.end() &&
        ActionEntry->second.Kind == BindingKind::Action)
      return ActionEntry->second.Action;
  }
  return {};
}

float ActionView::axis(const std::string &Name) const {
  if (Data) {
    auto ActionEntry = Data->Values.find(Name);
    if (ActionEntry != Data->Values.end() &&
        ActionEntry->second.Kind == BindingKind::Axis)
      return ActionEntry->second.Vector.first;
  }
  return 0;
}

std::pair<float, float> ActionView::vector(const std::string &Name) const {
  if (Data) {
    auto ActionEntry = Data->Values.find(Name);
    if (ActionEntry != Data->Values.end() &&
        (ActionEntry->second.Kind == BindingKind::Axis2D ||
         ActionEntry->second.Kind == BindingKind::MouseMovement ||
         ActionEntry->second.Kind == BindingKind::MouseWheel))
      return ActionEntry->second.Vector;
  }
  return {};
}

struct ActionMap::Impl {
  std::map<std::string, std::map<std::string, BindingDefinition>> Groups;
  std::string ActiveGroup;
  std::vector<Button> Blocked;
  InputSnapshot LastInput;
  uint64_t SuppressThrough = 0;
  uint64_t ResetGeneration = 0;
  uint64_t UpdatedGeneration = 0;
  bool HasInput = false;
  bool NeedsBaseline = true;
  bool Updated = false;
  std::shared_ptr<const ActionView::State> Output =
      std::make_shared<const ActionView::State>();

  void prime() {
    Blocked = HasInput ? held(LastInput, false) : std::vector<Button>{};
    SuppressThrough = HasInput ? LastInput.sequence() : 0;
    ResetGeneration = HasInput ? LastInput.resetGeneration() : 0;
    NeedsBaseline = !HasInput;
    Updated = false;
    Output = std::make_shared<const ActionView::State>();
  }

  Error store(BindingDefinition Binding) {
    auto Group = Groups.find(Binding.Group);
    if (Group == Groups.end() || Binding.Name.empty())
      return makeError("tengine: binding needs an existing group and a name");
    Group->second.insert_or_assign(Binding.Name, std::move(Binding));
    if (Group->first == ActiveGroup)
      prime();
    return Error::success();
  }
};

ActionMap::ActionMap() : State(std::make_unique<Impl>()) {}

ActionMap::~ActionMap() = default;

ActionMap::ActionMap(const ActionMap &Other)
    : State(std::make_unique<Impl>(*Other.State)) {}

ActionMap &ActionMap::operator=(const ActionMap &Other) {
  if (this != &Other)
    State = std::make_unique<Impl>(*Other.State);
  return *this;
}

ActionMap::ActionMap(ActionMap &&) noexcept = default;
ActionMap &ActionMap::operator=(ActionMap &&) noexcept = default;

BindingProfile ActionMap::exportBindings() const {
  BindingProfile Result;
  for (const auto &[Group, Bindings] : State->Groups)
    for (const auto &[Name, Binding] : Bindings)
      Result.push_back(Binding);
  return Result;
}

Error ActionMap::importBindings(const BindingProfile &Bindings) {
  // Build a candidate first; invalid bindings leave the current map unchanged.
  ActionMap Candidate;
  for (const auto &Binding : Bindings) {
    if (!Candidate.State->Groups.contains(Binding.Group))
      if (auto Failure = Candidate.addGroup(Binding.Group))
        return Failure;
    if (Candidate.State->Groups.at(Binding.Group).contains(Binding.Name))
      return makeError("tengine: duplicate binding definition");
    Error Failure;
    switch (Binding.Kind) {
    case BindingKind::Action:
      Failure =
          Candidate.setAction(Binding.Group, Binding.Name, Binding.Buttons);
      break;
    case BindingKind::Axis:
      Failure = Candidate.setAxis(Binding.Group, Binding.Name, Binding.X);
      break;
    case BindingKind::Axis2D:
      Failure = Candidate.setAxis2D(Binding.Group, Binding.Name, Binding.X,
                                    Binding.Y, Binding.Normalize);
      break;
    case BindingKind::MouseMovement:
    case BindingKind::MouseWheel:
      Failure = Candidate.setMouse(Binding.Group, Binding.Name,
                                   Binding.Kind == BindingKind::MouseMovement
                                       ? MouseSource::Movement
                                       : MouseSource::Wheel,
                                   Binding.Mouse);
      break;
    default:
      return makeError("tengine: invalid binding kind");
    }
    if (Failure)
      return Failure;
  }

  State->Groups = std::move(Candidate.State->Groups);
  if (!State->Groups.contains(State->ActiveGroup))
    State->ActiveGroup.clear();
  State->prime();
  return Error::success();
}

Error ActionMap::addGroup(const std::string &Group) {
  if (Group.empty() || State->Groups.contains(Group))
    return makeError("tengine: input group needs a unique nonempty name");
  State->Groups.emplace(Group, std::map<std::string, BindingDefinition>{});
  return Error::success();
}

Error ActionMap::setAction(const std::string &Group, const std::string &Name,
                           std::vector<Button> Buttons) {
  if (Buttons.empty() || !valid(Buttons))
    return makeError("tengine: action needs valid button bindings");
  BindingDefinition Binding;
  Binding.Group = Group;
  Binding.Name = Name;
  Binding.Buttons = std::move(Buttons);
  return State->store(std::move(Binding));
}

Error ActionMap::setAxis(const std::string &Group, const std::string &Name,
                         AxisBindings Bindings) {
  if (!valid(Bindings))
    return makeError("tengine: axis needs valid button bindings");
  BindingDefinition Binding;
  Binding.Group = Group;
  Binding.Name = Name;
  Binding.Kind = BindingKind::Axis;
  Binding.X = std::move(Bindings);
  return State->store(std::move(Binding));
}

Error ActionMap::setAxis2D(const std::string &Group, const std::string &Name,
                           AxisBindings X, AxisBindings Y, bool Normalize) {
  if (!valid(X) || !valid(Y))
    return makeError("tengine: two-dimensional axis needs valid bindings");
  BindingDefinition Binding;
  Binding.Group = Group;
  Binding.Name = Name;
  Binding.Kind = BindingKind::Axis2D;
  Binding.X = std::move(X);
  Binding.Y = std::move(Y);
  Binding.Normalize = Normalize;
  return State->store(std::move(Binding));
}

Error ActionMap::setMouse(const std::string &Group, const std::string &Name,
                          MouseSource Source, MouseOptions Options) {
  if ((Source != MouseSource::Movement && Source != MouseSource::Wheel) ||
      !std::isfinite(Options.Sensitivity) || Options.Sensitivity < 0)
    return makeError("tengine: invalid mouse source or sensitivity");
  BindingDefinition Binding;
  Binding.Group = Group;
  Binding.Name = Name;
  Binding.Kind = Source == MouseSource::Movement ? BindingKind::MouseMovement
                                                 : BindingKind::MouseWheel;
  Binding.Mouse = Options;
  return State->store(std::move(Binding));
}

Error ActionMap::removeBinding(const std::string &Group,
                               const std::string &Name) {
  auto GroupEntry = State->Groups.find(Group);
  if (GroupEntry == State->Groups.end() || !GroupEntry->second.erase(Name))
    return makeError("tengine: cannot remove an unknown input binding");
  if (Group == State->ActiveGroup)
    State->prime();
  return Error::success();
}

Error ActionMap::setActiveGroup(const std::string &Group) {
  if (!State->Groups.contains(Group))
    return makeError("tengine: cannot activate an unknown input group");
  if (State->ActiveGroup != Group) {
    State->ActiveGroup = Group;
    State->prime();
  }
  return Error::success();
}

void ActionMap::clearActiveGroup() {
  State->ActiveGroup.clear();
  State->prime();
}

const std::string &ActionMap::activeGroup() const { return State->ActiveGroup; }

void ActionMap::discardTransient(const InputSnapshot &Input) {
  State->LastInput = Input;
  State->HasInput = true;
  State->prime();
}

void ActionMap::update(const InputSnapshot &Input) {
  if (State->Updated && State->UpdatedGeneration == Input.generation() &&
      State->ResetGeneration == Input.resetGeneration())
    return;
  if (State->NeedsBaseline) {
    // Block controls already held when switching bindings or groups.
    State->Blocked = held(Input, true);
    State->ResetGeneration = Input.resetGeneration();
    State->NeedsBaseline = false;
  } else if (State->ResetGeneration != Input.resetGeneration()) {
    State->Blocked.clear();
    State->SuppressThrough = 0;
    State->ResetGeneration = Input.resetGeneration();
  }
  State->LastInput = Input;
  State->HasInput = true;
  State->Updated = true;
  State->UpdatedGeneration = Input.generation();
  auto Output = std::make_shared<ActionView::State>();
  auto Group = State->Groups.find(State->ActiveGroup);
  if (Group == State->Groups.end()) {
    State->Output = std::move(Output);
    return;
  }

  auto Down = held(Input, true);
  auto Any = [&](const std::vector<Button> &Buttons) {
    return std::any_of(Buttons.begin(), Buttons.end(), [&](Button Control) {
      return contains(Down, Control) && !contains(State->Blocked, Control);
    });
  };
  for (const auto &[Name, Binding] : Group->second) {
    auto &Value = Output->Values[Name];
    Value.Kind = Binding.Kind;
    Value.Action.Down = Any(Binding.Buttons);
  }

  // Replay transitions so a quick press and release is not lost.
  for (const auto &Transition : Input.transitions()) {
    if (Transition.Down) {
      if (!contains(Down, Transition.Control))
        Down.push_back(Transition.Control);
    } else {
      std::erase(Down, Transition.Control);
      if (Transition.Sequence > State->SuppressThrough)
        std::erase(State->Blocked, Transition.Control);
    }
    for (const auto &[Name, Binding] : Group->second) {
      if (Binding.Kind != BindingKind::Action)
        continue;
      auto &Action = Output->Values[Name].Action;
      const bool Now = Any(Binding.Buttons);
      if (Transition.Sequence > State->SuppressThrough) {
        Action.Pressed |= Now && !Action.Down;
        Action.Released |= !Now && Action.Down;
      }
      Action.Down = Now;
    }
  }
  auto Axis = [&](const AxisBindings &Bindings) {
    return static_cast<float>(Any(Bindings.Positive)) -
           static_cast<float>(Any(Bindings.Negative));
  };
  for (const auto &[Name, Binding] : Group->second) {
    auto &Value = Output->Values[Name];
    switch (Binding.Kind) {
    case BindingKind::Action:
      break;
    case BindingKind::Axis:
      Value.Vector.first = Axis(Binding.X);
      break;
    case BindingKind::Axis2D: {
      Value.Vector = {Axis(Binding.X), Axis(Binding.Y)};
      const float Length = std::hypot(Value.Vector.first, Value.Vector.second);

      // Normalize diagonal input so it does not produce a larger value.
      if (Binding.Normalize && Length > 1) {
        Value.Vector.first /= Length;
        Value.Vector.second /= Length;
      }
      break;
    }
    case BindingKind::MouseMovement:
    case BindingKind::MouseWheel:
      Value.Vector = Binding.Kind == BindingKind::MouseMovement
                         ? Input.mouseDelta(State->SuppressThrough)
                         : Input.mouseScroll(State->SuppressThrough);
      Value.Vector.first *= Binding.Mouse.Sensitivity;
      Value.Vector.second *=
          Binding.Mouse.Sensitivity * (Binding.Mouse.InvertY ? -1 : 1);
      break;
    }
  }
  State->Output = std::move(Output);
}

ActionView ActionMap::view() const { return ActionView(State->Output); }

ActionState ActionMap::action(const std::string &Name) const {
  return view().action(Name);
}

float ActionMap::axis(const std::string &Name) const {
  return view().axis(Name);
}

std::pair<float, float> ActionMap::vector(const std::string &Name) const {
  return view().vector(Name);
}
} // namespace tengine::platform::input

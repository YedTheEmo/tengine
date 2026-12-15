#include "tengine/Application/Settings/MenuSettings.h"

#include <algorithm>
#include <cmath>
#include <fstream>
#include <iomanip>
#include <locale>
#include <set>
#include <sstream>
#include <tuple>

namespace tengine::application::settings {
namespace input = platform::input;

static std::vector<input::Button> *slot(input::BindingDefinition &Definition,
                                        BindingSlot Slot) {
  if (Slot == BindingSlot::Action)
    return Definition.Kind == input::BindingKind::Action ? &Definition.Buttons
                                                         : nullptr;
  if (Definition.Kind != input::BindingKind::Axis &&
      Definition.Kind != input::BindingKind::Axis2D)
    return nullptr;
  switch (Slot) {
  case BindingSlot::XNegative:
    return &Definition.X.Negative;
  case BindingSlot::XPositive:
    return &Definition.X.Positive;
  case BindingSlot::YNegative:
    return Definition.Kind == input::BindingKind::Axis2D
               ? &Definition.Y.Negative
               : nullptr;
  case BindingSlot::YPositive:
    return Definition.Kind == input::BindingKind::Axis2D
               ? &Definition.Y.Positive
               : nullptr;
  default:
    return nullptr;
  }
}

static Error scalarValues(const Values &SettingsValues) {
  if (!SettingsValues.Width || !SettingsValues.Height ||
      SettingsValues.Width > 16384 || SettingsValues.Height > 16384 ||
      !std::isfinite(SettingsValues.MasterVolume) ||
      SettingsValues.MasterVolume < 0 || SettingsValues.MasterVolume > 1 ||
      !std::isfinite(SettingsValues.Sensitivity) ||
      SettingsValues.Sensitivity < .1f || SettingsValues.Sensitivity > 3 ||
      !std::isfinite(SettingsValues.PresentationScale) ||
      SettingsValues.PresentationScale < .75f ||
      SettingsValues.PresentationScale > 1.5f)
    return makeError("tengine: settings are outside supported ranges");
  return Error::success();
}

static bool identifier(const std::string &S) {
  return !S.empty() && S.size() <= 256 &&
         std::none_of(S.begin(), S.end(),
                      [](unsigned char C) { return C < 32 || C == 127; });
}

struct Store::Impl {
  Values Defaults;
  Values Current;
  Registry Controls;
  std::filesystem::path Path;
  std::vector<std::string> Warnings;
  bool Dirty = false;
  bool PreserveInvalid = false;
};

Store::Store(std::unique_ptr<Impl> State) : State(std::move(State)) {}

Store::~Store() = default;

const Values &Store::values() const { return State->Current; }

const Values &Store::defaults() const { return State->Defaults; }

const Registry &Store::registry() const { return State->Controls; }

const std::vector<std::string> &Store::warnings() const {
  return State->Warnings;
}

const std::filesystem::path &Store::path() const { return State->Path; }

Expected<std::unique_ptr<Store>> Store::open(const Options &Options) {
  auto StoreState = std::make_unique<Impl>();
  StoreState->Defaults = Options.Defaults;
  StoreState->Controls = Options.Controls;
  auto Result = std::unique_ptr<Store>(new Store(std::move(StoreState)));
  std::set<std::string> IDs;
  std::set<std::tuple<std::string, std::string, BindingSlot>> Targets;
  for (const auto &Control : Result->State->Controls.Controls) {
    if (!identifier(Control.ID) || !identifier(Control.Label) ||
        !IDs.insert(Control.ID).second ||
        !Targets.emplace(Control.Group, Control.Binding, Control.Slot).second)
      return makeError("tengine: invalid or duplicate editable control");
    auto Base = Options.Controls.Defaults;
    auto BindingEntry = std::find_if(
        Base.begin(), Base.end(), [&](const auto &BindingDefinition) {
          return BindingDefinition.Group == Control.Group &&
                 BindingDefinition.Name == Control.Binding;
        });
    if (BindingEntry == Base.end() || !slot(*BindingEntry, Control.Slot) ||
        slot(*BindingEntry, Control.Slot)->empty())
      return makeError("tengine: editable control has no default binding");
    Result->State->Defaults.Bindings.try_emplace(
        Control.ID, slot(*BindingEntry, Control.Slot)->front());
  }
  std::set<std::pair<std::string, std::string>> Looks;
  for (const auto &LookBinding : Options.Controls.LookBindings)
    if (!Looks.emplace(LookBinding.Group, LookBinding.Binding).second)
      return makeError("tengine: duplicate look binding");
  Result->State->Current = Result->State->Defaults;
  if (auto Failure = Result->validate(Result->defaults()))
    return Failure;
  if (auto Profile = Result->bindings(Result->defaults()); !Profile)
    return Profile.takeError();
  Result->State->Path = Options.OverridePath;
  if (Result->State->Path.empty()) {
    auto Directory = platform::storage::preferencesDirectory(Options.Identity);
    if (Directory)
      Result->State->Path = *Directory / "settings.cfg";
    else
      Result->State->Warnings.push_back(Directory.takeError().toString());
  }
  if (Result->State->Path.empty())
    return Result;
  std::error_code FileError;
  if (!std::filesystem::exists(Result->State->Path, FileError) && !FileError)
    return Result;

  // Keep defaults and preserve unreadable preferences.
  auto Invalid = [&]() {
    Result->State->Warnings.push_back(
        "Cannot read valid preferences; defaults retained");
    Result->State->PreserveInvalid = true;
  };
  std::ifstream File(Result->State->Path, std::ios::binary | std::ios::ate);
  if (FileError || !File || File.tellg() < 0 || File.tellg() > 1024 * 1024) {
    Invalid();
    return Result;
  }
  File.seekg(0);

  // Parse into a draft; publish it only after complete validation.
  Values Draft = Result->defaults();
  bool Version = false;
  bool Valid = true;
  std::string Line;
  std::set<std::string> Seen;
  while (std::getline(File, Line)) {
    std::istringstream In(Line);
    In.imbue(std::locale::classic());
    In >> std::boolalpha;
    std::string Key;
    std::string Extra;
    In >> Key;
    if (Key.empty() || Key.front() == '#')
      continue;
    if (Key == "version") {
      int FormatVersion = 0;
      In >> FormatVersion;
      Version = FormatVersion == 1;
    } else if (Key == "fullscreen")
      In >> Draft.Fullscreen;
    else if (Key == "window")
      In >> Draft.Width >> Draft.Height;
    else if (Key == "master")
      In >> Draft.MasterVolume;
    else if (Key == "sensitivity")
      In >> Draft.Sensitivity;
    else if (Key == "invert")
      In >> Draft.InvertY;
    else if (Key == "scale")
      In >> Draft.PresentationScale;
    else if (Key == "binding") {
      std::string ID;
      std::string Name;
      In >> std::quoted(ID) >> std::quoted(Name);
      Key += ":" + ID;
      if (Draft.Bindings.contains(ID)) {
        auto Button = input::buttonFromName(Name);
        if (!Button)
          Valid = false;
        else
          Draft.Bindings[ID] = *Button;
      }
    } else
      continue;
    if (!In || (In >> Extra) || !Seen.insert(Key).second)
      Valid = false;
  }

  if (File.bad() || !Valid || !Version || Result->validate(Draft))
    Invalid();
  else
    Result->State->Current = std::move(Draft);
  return Result;
}

Error Store::validate(const Values &SettingsValues) const {
  if (auto Failure = scalarValues(SettingsValues))
    return Failure;
  if (SettingsValues.Bindings.size() != State->Controls.Controls.size())
    return makeError("tengine: settings contain missing or unknown controls");
  for (const auto &Control : State->Controls.Controls) {
    auto BindingEntry = SettingsValues.Bindings.find(Control.ID);
    if (BindingEntry == SettingsValues.Bindings.end() ||
        !BindingEntry->second.isValid())
      return makeError("tengine: invalid control: " + Control.ID);
    if (std::find(State->Controls.Reserved.begin(),
                  State->Controls.Reserved.end(),
                  BindingEntry->second) != State->Controls.Reserved.end())
      return makeError("tengine: reserved button for control: " + Control.ID);
    for (const auto &Other : State->Controls.Controls) {
      if (Control.ID == Other.ID || Control.Group != Other.Group)
        continue;
      auto OtherBinding = SettingsValues.Bindings.find(Other.ID);
      if (OtherBinding != SettingsValues.Bindings.end() &&
          OtherBinding->second == BindingEntry->second &&
          (State->Defaults.Bindings.at(Control.ID) != BindingEntry->second ||
           State->Defaults.Bindings.at(Other.ID) != BindingEntry->second))
        return makeError("tengine: button already assigned to " + Other.Label);
    }
  }
  auto Definitions = State->Controls.Defaults;
  for (const auto &Control : State->Controls.Controls) {
    auto BindingEntry =
        std::find_if(Definitions.begin(), Definitions.end(),
                     [&](const auto &BindingDefinition) {
                       return BindingDefinition.Group == Control.Group &&
                              BindingDefinition.Name == Control.Binding;
                     });
    if (BindingEntry == Definitions.end() ||
        !slot(*BindingEntry, Control.Slot) ||
        slot(*BindingEntry, Control.Slot)->empty())
      return makeError("tengine: editable binding target missing");
    slot(*BindingEntry, Control.Slot)->front() =
        SettingsValues.Bindings.at(Control.ID);
  }
  for (const auto &Control : State->Controls.Controls) {
    const auto Button = SettingsValues.Bindings.at(Control.ID);
    if (State->Defaults.Bindings.at(Control.ID) == Button)
      continue;
    for (auto &BindingDefinition : Definitions) {
      if (BindingDefinition.Group != Control.Group)
        continue;
      for (auto Slot :
           {BindingSlot::Action, BindingSlot::XNegative, BindingSlot::XPositive,
            BindingSlot::YNegative, BindingSlot::YPositive}) {
        if (BindingDefinition.Name == Control.Binding && Slot == Control.Slot)
          continue;
        const auto *Buttons = slot(BindingDefinition, Slot);
        if (Buttons && std::find(Buttons->begin(), Buttons->end(), Button) !=
                           Buttons->end())
          return makeError("tengine: button already assigned to " +
                           BindingDefinition.Name);
      }
    }
  }
  return Error::success();
}

Expected<input::BindingProfile>
Store::bindings(const Values &SettingsValues) const {
  if (auto Failure = validate(SettingsValues))
    return Failure;
  auto Profile = State->Controls.Defaults;
  for (const auto &Control : State->Controls.Controls) {
    auto BindingEntry = std::find_if(
        Profile.begin(), Profile.end(), [&](const auto &BindingDefinition) {
          return BindingDefinition.Group == Control.Group &&
                 BindingDefinition.Name == Control.Binding;
        });
    if (BindingEntry == Profile.end() || !slot(*BindingEntry, Control.Slot) ||
        slot(*BindingEntry, Control.Slot)->empty())
      return makeError("tengine: editable binding target missing");
    slot(*BindingEntry, Control.Slot)->front() =
        SettingsValues.Bindings.at(Control.ID);
  }
  for (const auto &LookBinding : State->Controls.LookBindings) {
    auto BindingEntry = std::find_if(
        Profile.begin(), Profile.end(), [&](const auto &BindingDefinition) {
          return BindingDefinition.Group == LookBinding.Group &&
                 BindingDefinition.Name == LookBinding.Binding;
        });
    if (BindingEntry == Profile.end() ||
        BindingEntry->Kind != input::BindingKind::MouseMovement)
      return makeError("tengine: look binding target missing");
    BindingEntry->Mouse.Sensitivity *= SettingsValues.Sensitivity;
    BindingEntry->Mouse.InvertY = SettingsValues.InvertY;
  }
  input::ActionMap Map;
  if (auto Failure = Map.importBindings(Profile))
    return Failure;
  return Profile;
}

Error Store::rebind(Values &Draft, const std::string &ID,
                    input::Button Button) const {
  if (!Draft.Bindings.contains(ID))
    return makeError("tengine: unknown editable control");
  auto Next = Draft;
  Next.Bindings[ID] = Button;
  if (auto Failure = validate(Next))
    return Failure;
  Draft = std::move(Next);
  return Error::success();
}

Error Store::save(const Values &SettingsValues) {
  if (auto Failure = validate(SettingsValues))
    return Failure;
  if (State->Path.empty())
    return makeError("tengine: preferences storage is unavailable");
  auto Next = SettingsValues;
  std::ostringstream Out;
  Out.imbue(std::locale::classic());
  Out << std::boolalpha << std::setprecision(9) << "version 1\nfullscreen "
      << SettingsValues.Fullscreen << "\nwindow " << SettingsValues.Width << ' '
      << SettingsValues.Height << "\nmaster " << SettingsValues.MasterVolume
      << "\nsensitivity " << SettingsValues.Sensitivity << "\ninvert "
      << SettingsValues.InvertY << "\nscale "
      << SettingsValues.PresentationScale << '\n';
  for (const auto &[ID, Button] : SettingsValues.Bindings)
    Out << "binding " << std::quoted(ID) << ' '
        << std::quoted(input::buttonName(Button)) << '\n';
  if (auto Failure =
          platform::storage::replaceFileAtomically(State->Path, Out.str()))
    return Failure;
  State->Current = std::move(Next);
  State->Dirty = false;
  State->PreserveInvalid = false;
  return Error::success();
}

void Store::rememberWindow(uint32_t Width, uint32_t Height) {
  if (!Width || !Height || Width > 16384 || Height > 16384 ||
      (Width == State->Current.Width && Height == State->Current.Height))
    return;
  State->Current.Width = Width;
  State->Current.Height = Height;
  State->Dirty = true;
}

Error Store::flushWindow() {
  if (!State->Dirty || State->PreserveInvalid || State->Path.empty())
    return Error::success();
  return save(State->Current);
}

std::vector<presentation::menus::Setting> menuSettings(const Store &Store) {
  namespace menus = presentation::menus;
  const auto &SettingsValues = Store.values();
  std::vector<menus::Setting> Result{
      {"fullscreen", "Fullscreen", menus::Screen::Display,
       menus::Toggle{SettingsValues.Fullscreen}},
      {"scale", "Interface scale", menus::Screen::Display,
       menus::Slider{SettingsValues.PresentationScale, .75f, 1.5f, .05f}},
      {"master", "Master volume", menus::Screen::Audio,
       menus::Slider{SettingsValues.MasterVolume, 0, 1, .05f}},
      {"sensitivity", "Mouse sensitivity", menus::Screen::Controls,
       menus::Slider{SettingsValues.Sensitivity, .1f, 3, .1f}},
      {"invert", "Invert mouse Y", menus::Screen::Controls,
       menus::Toggle{SettingsValues.InvertY}}};
  for (const auto &Control : Store.registry().Controls)
    Result.push_back({"binding:" + Control.ID, Control.Label,
                      menus::Screen::Controls,
                      menus::Binding{SettingsValues.Bindings.at(Control.ID)}});
  return Result;
}

Expected<Values>
settingsFromMenu(const Store &Store,
                 std::span<const presentation::menus::Setting> Draft) {
  namespace menus = presentation::menus;
  Values SettingsValues = Store.values();
  std::set<std::string> Seen;
  for (const auto &Setting : Draft) {
    if (!Seen.insert(Setting.ID).second)
      return makeError("tengine: duplicate menu setting");
    if (Setting.ID == "fullscreen" || Setting.ID == "invert") {
      const auto *Toggle = std::get_if<menus::Toggle>(&Setting.Value);
      if (!Toggle)
        return makeError("tengine: wrong setting type");
      (Setting.ID == "fullscreen" ? SettingsValues.Fullscreen
                                  : SettingsValues.InvertY) = Toggle->Value;
    } else if (Setting.ID == "scale" || Setting.ID == "master" ||
               Setting.ID == "sensitivity") {
      const auto *Slider = std::get_if<menus::Slider>(&Setting.Value);
      if (!Slider)
        return makeError("tengine: wrong setting type");
      (Setting.ID == "scale"    ? SettingsValues.PresentationScale
       : Setting.ID == "master" ? SettingsValues.MasterVolume
                                : SettingsValues.Sensitivity) = Slider->Value;
    } else if (Setting.ID.starts_with("binding:")) {
      const auto *Binding = std::get_if<menus::Binding>(&Setting.Value);
      auto ID = Setting.ID.substr(8);
      if (!Binding || !SettingsValues.Bindings.contains(ID))
        return makeError("tengine: unknown binding setting");
      SettingsValues.Bindings[ID] = Binding->Value;
    } else
      return makeError("tengine: unknown menu setting");
  }
  if (auto Failure = Store.validate(SettingsValues))
    return Failure;
  return SettingsValues;
}
} // namespace tengine::application::settings

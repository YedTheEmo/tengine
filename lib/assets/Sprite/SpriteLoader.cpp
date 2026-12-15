#include "AssetInternals.h"
#include "Support/BinaryIO.h"

#include <toml.hpp>

#include <algorithm>
#include <cmath>
#include <limits>

namespace tengine::assets::detail {
namespace io = tengine::detail::binary;

static void keys(const toml::table &Table,
                 std::initializer_list<std::string_view> Allowed) {
  for (const auto &[Key, Value] : Table)
    if (std::find(Allowed.begin(), Allowed.end(), Key.str()) == Allowed.end())
      io::fail("unknown sprite key: " + std::string(Key.str()));
}

static uint32_t index(const toml::node &Node) {
  const auto Value = Node.value<int64_t>();
  if (!Node.is_integer() || !Value || *Value < 0 ||
      static_cast<uint64_t>(*Value) > std::numeric_limits<uint32_t>::max())
    io::fail("sprite index must be an unsigned 32-bit integer");
  return static_cast<uint32_t>(*Value);
}

Expected<SpriteHandle> loadSpriteAsset(AssetScope &Scope,
                                       const SpriteRequest &Request) {
  return io::guard([&]() -> Expected<SpriteHandle> {
    const auto *Content = io::take(AssetAccess::content(Scope));
    const auto Bytes = io::take(Content->read(Request.Path));
    if (Bytes.size() > 16ULL * 1024 * 1024)
      io::fail("sprite definition exceeds 16 MiB");
    const std::string Text(reinterpret_cast<const char *>(Bytes.data()),
                           Bytes.size());
    const auto Root = toml::parse(Text, Request.Path.string());
    keys(Root, {"version", "frames", "clips"});
    if (!Root["version"].is_integer() || Root["version"].value<int64_t>() != 1)
      io::fail("unsupported sprite definition version");
    const auto *Frames = Root["frames"].as_array();
    if (!Frames || Frames->empty())
      io::fail("sprite needs frames");
    SpriteData Sprite;
    for (const auto &FrameNode : *Frames) {
      const auto *Table = FrameNode.as_table();
      if (!Table)
        io::fail("sprite frame must be a table");
      keys(*Table, {"duration", "views"});
      SpriteFrame Frame;
      if (Table->contains("duration") && !(*Table)["duration"].is_number())
        io::fail("sprite duration must be a number");
      const double Duration = (*Table)["duration"].value<double>().value_or(.1);
      if (!std::isfinite(Duration) || Duration <= 0 ||
          Duration > std::numeric_limits<float>::max())
        io::fail("sprite duration must be finite and positive");
      Frame.DurationSeconds = static_cast<float>(Duration);
      const auto *Views = (*Table)["views"].as_array();
      if (!Views)
        io::fail("sprite frame needs views");
      for (const auto &ViewNode : *Views) {
        const auto *View = ViewNode.as_table();
        if (!View)
          io::fail("sprite view must be a table");
        keys(*View, {"texture", "region", "flip_horizontal"});
        const auto TexturePath = (*View)["texture"].value<std::string>();
        if (!TexturePath)
          io::fail("sprite view needs a texture path");
        const auto Path = io::take(vfs::Path::parse(*TexturePath));
        const auto Loaded =
            io::take(loadAsset(Scope, TextureRequest{Path, {}}));
        SpriteView Value;
        Value.Texture = std::get<TextureHandle>(Loaded);
        const auto *Region = (*View)["region"].as_array();
        if (!Region || Region->size() != 4)
          io::fail("sprite region must contain x, y, width, height");
        Value.Region = {index(*Region->get(0)), index(*Region->get(1)),
                        index(*Region->get(2)), index(*Region->get(3))};
        if (View->contains("flip_horizontal") &&
            !(*View)["flip_horizontal"].is_boolean())
          io::fail("flip_horizontal must be a boolean");
        Value.FlipHorizontal =
            (*View)["flip_horizontal"].value<bool>().value_or(false);
        Frame.Views.push_back(Value);
      }
      Sprite.Frames.push_back(std::move(Frame));
    }
    if (const auto *Clips = Root["clips"].as_array()) {
      for (const auto &ClipNode : *Clips) {
        const auto *Table = ClipNode.as_table();
        if (!Table)
          io::fail("sprite clip must be a table");
        keys(*Table, {"name", "frames"});
        const auto Name = (*Table)["name"].value<std::string>();
        const auto *Indices = (*Table)["frames"].as_array();
        if (!Name || !Indices)
          io::fail("sprite clip needs a name and frames");
        SpriteClip Clip;
        Clip.Name = *Name;
        for (const auto &Value : *Indices)
          Clip.Frames.push_back(index(Value));
        Sprite.Clips.push_back(std::move(Clip));
      }
    } else if (Root.contains("clips"))
      io::fail("sprite clips must be an array");
    return Scope.createSprite(std::move(Sprite));
  });
}
} // namespace tengine::assets::detail

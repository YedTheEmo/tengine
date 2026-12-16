#include "RendererInternal.h"

#include <algorithm>
#include <cmath>
#include <limits>

namespace tengine::renderer::detail {

static void rectangle(const Rect &Value) {
  const float Values[]{Value.X,
                       Value.Y,
                       Value.Width,
                       Value.Height,
                       Value.X + Value.Width,
                       Value.Y + Value.Height};
  if (!finite(Values))
    throw Failure{makeError("tengine: overlay rectangle must be finite")};
}

static std::array<float, 2> canvas(std::array<float, 2> Value,
                                   VkExtent2D Extent) {
  if (!finite(Value) || Value[0] < 0 || Value[1] < 0 ||
      ((Value[0] == 0) != (Value[1] == 0)))
    throw Failure{makeError(
        "tengine: overlay canvas must be positive or entirely unset")};
  return Value[0] == 0 ? std::array<float, 2>{static_cast<float>(Extent.width),
                                              static_cast<float>(Extent.height)}
                       : Value;
}

std::vector<OverlayItem> overlay(const Frame &Frame, Resources &Resources,
                                 Pipelines &Programs,
                                 std::vector<QuadVertexData> &Vertices,
                                 size_t &PrePostItems) {
  std::vector<OverlayItem> Result;
  PrePostItems = 0;
  const auto Extent = Resources.GPU.Extent;
  canvas(Frame.Screen.canvas(), Extent);
  const size_t SplitCommand =
      Frame.PostProcess.Stage == PostProcessStage::BeforeOverlays ? 0
      : Frame.PostProcess.Stage == PostProcessStage::BeforeUI
          ? std::min(Frame.UIOverlayStart, Frame.Screen.commands().size())
          : Frame.Screen.commands().size();
  size_t Index = 0;
  for (const auto &Command : Frame.Screen.commands()) {
    const size_t CommandIndex = Index++;
    const bool PrePost = CommandIndex < SplitCommand;
    const auto Canvas =
        canvas(DrawAccess::canvas(Frame.Screen, CommandIndex), Extent);
    rectangle(Command.Bounds);
    rectangle(Command.UV);
    if (!finite(Command.Tint))
      throw Failure{makeError("tengine: non-finite overlay tint")};
    if (Command.Clip)
      rectangle(*Command.Clip);
    if (Command.Bounds.Width <= 0 || Command.Bounds.Height <= 0)
      continue;
    double Left = 0;
    double Top = 0;
    double Right = Extent.width;
    double Bottom = Extent.height;
    const double ScaleX = double(Extent.width) / Canvas[0];
    const double ScaleY = double(Extent.height) / Canvas[1];
    if (Command.Clip) {
      const auto &Clip = *Command.Clip;
      if (Clip.Width <= 0 || Clip.Height <= 0)
        continue;

      // Round clip bounds outward when converting to drawable pixels.
      Left = std::clamp(std::floor(double(Clip.X) * ScaleX), 0.0,
                        double(Extent.width));
      Top = std::clamp(std::floor(double(Clip.Y) * ScaleY), 0.0,
                       double(Extent.height));
      Right = std::clamp(std::ceil((double(Clip.X) + Clip.Width) * ScaleX), 0.0,
                         double(Extent.width));
      Bottom = std::clamp(std::ceil((double(Clip.Y) + Clip.Height) * ScaleY),
                          0.0, double(Extent.height));
      if (Right <= Left || Bottom <= Top)
        continue;
    }
    if (Vertices.size() > std::numeric_limits<uint32_t>::max() - 6)
      throw Failure{
          makeError("tengine: overlay vertex count exceeds draw capacity")};
    OverlayItem Item;
    Item.FirstVertex = static_cast<uint32_t>(Vertices.size());
    Item.Pipeline = Command.ProgramOverride
                        ? Programs.program(*Command.ProgramOverride, PrePost)
                        : (PrePost ? Programs.QuadComposite : Programs.Quad);
    Item.Texture = Resources.texture(Command.Texture).Set;
    Item.Clip = {{static_cast<int32_t>(Left), static_cast<int32_t>(Top)},
                 {static_cast<uint32_t>(Right - Left),
                  static_cast<uint32_t>(Bottom - Top)}};
    const auto &B = Command.Bounds;
    const auto &UV = Command.UV;
    const std::array<std::array<unsigned, 2>, 6> Corners{
        {{0, 0}, {1, 0}, {1, 1}, {0, 0}, {1, 1}, {0, 1}}};

    // Convert top-left canvas coordinates to clip space and expand each quad.
    for (const auto &Corner : Corners) {
      QuadVertexData Vertex{
          {static_cast<float>(
               (double(B.X) + Corner[0] * double(B.Width)) / Canvas[0] * 2 - 1),
           static_cast<float>((double(B.Y) + Corner[1] * double(B.Height)) /
                                  Canvas[1] * 2 -
                              1)},
          {UV.X + Corner[0] * UV.Width, UV.Y + Corner[1] * UV.Height},
          Command.Tint};
      if (!finite(Vertex.Position) || !finite(Vertex.UV))
        throw Failure{makeError("tengine: overlay vertex overflow")};
      Vertices.push_back(Vertex);
    }
    Result.push_back(Item);
    if (PrePost)
      PrePostItems = Result.size();
  }
  return Result;
}

void recordOverlay(Backend &, Pipelines &Programs, Slot &Slot,
                   std::span<const OverlayItem> Items) {
  if (Items.empty())
    return;
  const VkDeviceSize Offset = 0;
  vkCmdBindVertexBuffers(Slot.Command, 0, 1, &Slot.QuadVertices->Handle,
                         &Offset);
  vkCmdBindDescriptorSets(Slot.Command, VK_PIPELINE_BIND_POINT_GRAPHICS,
                          Programs.OverlayLayout, 0, 1, &Slot.QuadSet, 0,
                          nullptr);
  for (const auto &Item : Items) {
    vkCmdBindPipeline(Slot.Command, VK_PIPELINE_BIND_POINT_GRAPHICS,
                      Item.Pipeline);
    vkCmdSetScissor(Slot.Command, 0, 1, &Item.Clip);
    vkCmdBindDescriptorSets(Slot.Command, VK_PIPELINE_BIND_POINT_GRAPHICS,
                            Programs.OverlayLayout, 1, 1, &Item.Texture, 0,
                            nullptr);
    vkCmdDraw(Slot.Command, 6, 1, Item.FirstVertex, 0);
  }
}
} // namespace tengine::renderer::detail

#include "tengine/Assets/Image/Image.h"

#define STB_IMAGE_IMPLEMENTATION
#define STBI_NO_STDIO
#define STBI_ONLY_PNG
#define STBI_ONLY_JPEG
#define STBI_ONLY_BMP
#define STBI_ONLY_TGA
#include <stb_image.h>

#include <limits>
#include <memory>
#include <string>

namespace tengine::assets {
Error validate(const ImageData &Image) {
  const uint64_t Pixels = uint64_t(Image.Width) * Image.Height;
  if (!Image.Width || !Image.Height ||
      Pixels > std::numeric_limits<size_t>::max() / 4 ||
      Image.RGBA.size() != Pixels * 4)
    return makeError("tengine: invalid image dimensions or RGBA byte count");
  return Error::success();
}

Expected<ImageData> decodeImage(std::span<const uint8_t> Bytes) {
  if (Bytes.empty() || Bytes.size() > std::numeric_limits<int>::max())
    return makeError("tengine: empty or oversized image input");
  int Width = 0;
  int Height = 0;
  int Channels = 0;
  if (!stbi_info_from_memory(Bytes.data(), static_cast<int>(Bytes.size()),
                             &Width, &Height, &Channels) ||
      Width <= 0 || Height <= 0 ||
      uint64_t(Width) * Height > std::numeric_limits<size_t>::max() / 4)
    return makeError("tengine: unsupported image or invalid dimensions");

  // Decode into a consistent four-channel RGBA layout.
  const std::unique_ptr<stbi_uc, decltype(&stbi_image_free)> Pixels(
      stbi_load_from_memory(Bytes.data(), static_cast<int>(Bytes.size()),
                            &Width, &Height, &Channels, STBI_rgb_alpha),
      stbi_image_free);
  if (!Pixels)
    return makeError(
        std::string("tengine: cannot decode image: ") +
        (stbi_failure_reason() ? stbi_failure_reason() : "unknown error"));

  ImageData Result;
  Result.Width = static_cast<uint32_t>(Width);
  Result.Height = static_cast<uint32_t>(Height);
  const auto Count =
      static_cast<size_t>(uint64_t(Result.Width) * Result.Height * 4);
  Result.RGBA.assign(Pixels.get(), Pixels.get() + Count);
  if (auto Failure = validate(Result))
    return Failure;
  return Result;
}

Expected<ImageData> loadImage(const vfs::FileSystem &Content,
                              const vfs::Path &Path) {
  auto Bytes = Content.read(Path);
  if (!Bytes)
    return Bytes.takeError();
  return decodeImage(
      {reinterpret_cast<const uint8_t *>(Bytes->data()), Bytes->size()});
}
} // namespace tengine::assets

//==------------------------- Image.h - Image data -------------------------==//
//
// Decode image files into pixel data.
//
//==------------------------------------------------------------------------==//

#ifndef TENGINE_ASSETS_IMAGE_IMAGE_H
#define TENGINE_ASSETS_IMAGE_IMAGE_H

#include "tengine/Assets/VFS/VirtualFileSystem.h"
#include "tengine/Support/Error.h"

#include <cstdint>
#include <span>
#include <vector>

namespace tengine::assets {
struct ImageData {
  uint32_t Width = 0;
  uint32_t Height = 0;
  std::vector<uint8_t> RGBA;
};

Expected<ImageData> decodeImage(std::span<const uint8_t> Bytes);
Expected<ImageData> loadImage(const vfs::FileSystem &Content,
                              const vfs::Path &Path);
Error validate(const ImageData &Image);
} // namespace tengine::assets

#endif // TENGINE_ASSETS_IMAGE_IMAGE_H

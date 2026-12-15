//==------------------- Options.h - Asset configuration --------------------==//
//
// Configure where the VFS finds game assets.
//
//==------------------------------------------------------------------------==//

#ifndef TENGINE_ASSETS_OPTIONS_H
#define TENGINE_ASSETS_OPTIONS_H

#include "tengine/Assets/VFS/VirtualFileSystem.h"

namespace tengine::assets {
struct Options {
  vfs::Options Content;
};
} // namespace tengine::assets

#endif // TENGINE_ASSETS_OPTIONS_H

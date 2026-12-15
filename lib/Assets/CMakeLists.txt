set(_font_directory "${TENGINE_SOURCE_DIR}/third_party/fonts/lexend")
set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS
  "${_font_directory}/Lexend-Regular.ttf"
  "${_font_directory}/Lexend-SemiBold.ttf")

file(READ "${_font_directory}/Lexend-Regular.ttf" _regular_hex HEX)
file(READ "${_font_directory}/Lexend-SemiBold.ttf" _semibold_hex HEX)
string(REGEX REPLACE "(..)" "0x\\1," _regular_bytes "${_regular_hex}")
string(REGEX REPLACE "(..)" "0x\\1," _semibold_bytes "${_semibold_hex}")
set(_font_source "${CMAKE_CURRENT_BINARY_DIR}/BuiltinFonts.cpp")
file(CONFIGURE OUTPUT "${_font_source}" CONTENT
"#include \"tengine/Assets/Font/Font.h\"
namespace tengine::assets::detail {
namespace {
constexpr uint8_t Regular[] = {${_regular_bytes}};
constexpr uint8_t Semibold[] = {${_semibold_bytes}};
}
std::span<const uint8_t> builtinFontBytes(BuiltinFontFace Face) {
  switch (Face) {
  case BuiltinFontFace::LexendRegular: return Regular;
  case BuiltinFontFace::LexendSemibold: return Semibold;
  }
  return {};
}
}
")

tengine_add_library(Assets
  AssetManager.cpp
  AssetLoaders.cpp
  Image/Image.cpp
  Texture/Texture.cpp
  Model/Model.cpp
  Font/Font.cpp
  Audio/Audio.cpp
  Shader/Shader.cpp
  Sprite/Sprite.cpp
  Sprite/SpriteLoader.cpp
  VFS/PackageFormat.cpp
  VFS/VirtualFileSystem.cpp
  "${_font_source}")

target_link_libraries(tengine_Assets PUBLIC tengine::Support tengine::Math)
target_include_directories(tengine_Assets SYSTEM PRIVATE
  "${TENGINE_SOURCE_DIR}/third_party/stb"
  "${TENGINE_SOURCE_DIR}/third_party/cgltf")

target_include_directories(tengine_Assets SYSTEM PRIVATE
  "${TENGINE_SOURCE_DIR}/third_party/tomlplusplus"
  "${TENGINE_SOURCE_DIR}/lib")

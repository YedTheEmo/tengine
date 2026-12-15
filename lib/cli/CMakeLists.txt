include("${TENGINE_SOURCE_DIR}/cmake/FTXUI.cmake")

tengine_add_library(CLI
  Arguments.cpp CLI.cpp Project/Project.cpp Process/Process.cpp Watch/Watch.cpp
  Development.cpp Authoring/Authoring.cpp Terminal/Editors.cpp
  Preview/Preview.cpp Inspect/Inspect.cpp
  Package/Package.cpp Compiler/CppCompiler.cpp Compiler/ShaderCompiler.cpp
  Compiler/StoryCompiler.cpp
  Compiler/HexMapParser.cpp
  Compiler/HexMapCompiler.cpp)

target_link_libraries(tengine_CLI
  PUBLIC tengine::Scene tengine::Assets tengine::Story tengine::Renderer
  PRIVATE tengine::Application tengine::Platform Threads::Threads
          ftxui::component ftxui::dom ftxui::screen)
target_include_directories(tengine_CLI SYSTEM PRIVATE
  "${TENGINE_SOURCE_DIR}/third_party/tomlplusplus"
  "${TENGINE_SOURCE_DIR}/third_party/spirv-reflect")
target_include_directories(tengine_CLI PRIVATE
  "${TENGINE_SOURCE_DIR}/lib/Assets")
target_include_directories(tengine_CLI PRIVATE "${CMAKE_CURRENT_BINARY_DIR}/$<CONFIG>")

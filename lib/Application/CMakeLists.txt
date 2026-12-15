tengine_add_library(Application Runtime.cpp Contexts.cpp Deployment.cpp Settings/Settings.cpp)
target_link_libraries(tengine_Application
  PUBLIC tengine::Assets tengine::Platform tengine::Timing tengine::Scene
         tengine::Renderer tengine::Presentation tengine::Persistence
         tengine::Story tengine::Support)
target_include_directories(tengine_Application SYSTEM PRIVATE
  "${TENGINE_SOURCE_DIR}/third_party/tomlplusplus")

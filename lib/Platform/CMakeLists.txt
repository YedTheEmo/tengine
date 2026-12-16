tengine_add_library(Platform
  Platform.cpp
  SDLSession.cpp
  Window/Window.cpp
  Input/Input.cpp
  Input/ActionMap.cpp
  Input/ButtonNames.cpp
  Storage/Storage.cpp
  Audio/Audio.cpp)

target_link_libraries(tengine_Platform
  PUBLIC tengine::Support tengine::Math
  PRIVATE SDL3::SDL3 tengine::Assets)

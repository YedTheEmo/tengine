tengine_add_library(Scene
  Scene.cpp
  SceneManager.cpp
  HexMap.cpp
  HexMapBinary.cpp)

target_link_libraries(tengine_Scene PUBLIC
  tengine::Assets tengine::Camera tengine::Physics tengine::Math tengine::Support)

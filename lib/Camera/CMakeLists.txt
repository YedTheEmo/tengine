tengine_add_library(Camera
  Camera.cpp)

target_link_libraries(tengine_Camera PUBLIC tengine::Math tengine::Support)

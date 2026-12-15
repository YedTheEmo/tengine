include("${TENGINE_SOURCE_DIR}/cmake/Jolt.cmake")

tengine_add_library(Physics
  CollisionDetection/World.cpp
  CollisionResponse/Response.cpp)

target_link_libraries(tengine_Physics
  PUBLIC tengine::Math tengine::Support
  PRIVATE tengine::Assets Jolt)

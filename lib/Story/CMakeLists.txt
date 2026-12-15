tengine_add_library(Story
  Program.cpp Binary.cpp Interpreter.cpp)
target_link_libraries(tengine_Story
  PUBLIC tengine::Persistence tengine::Assets tengine::Support)
target_include_directories(tengine_Story PRIVATE
  "${TENGINE_SOURCE_DIR}/lib/Support"
  "${TENGINE_SOURCE_DIR}/lib/Persistence")

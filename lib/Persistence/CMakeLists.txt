tengine_add_library(Persistence
  Persistence.cpp Binary.cpp SaveStore.cpp)
target_link_libraries(tengine_Persistence PUBLIC tengine::Platform tengine::Support)
target_include_directories(tengine_Persistence PRIVATE
  "${TENGINE_SOURCE_DIR}/lib/Support")

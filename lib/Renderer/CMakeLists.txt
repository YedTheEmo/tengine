find_package(Vulkan 1.3 REQUIRED)
find_program(TENGINE_SLANGC NAMES slangc HINTS "$ENV{VULKAN_SDK}/Bin" REQUIRED)
add_library(tengine_spirv_reflect STATIC
  "${TENGINE_SOURCE_DIR}/third_party/spirv-reflect/spirv_reflect.c")
target_include_directories(tengine_spirv_reflect SYSTEM PUBLIC
  "${TENGINE_SOURCE_DIR}/third_party/spirv-reflect")
set_target_properties(tengine_spirv_reflect PROPERTIES C_STANDARD 99)
set(_shader_sources)
foreach(_program Surface Composite Quad Shadow Sky Post)
  string(TOLOWER "${_program}" _function_prefix)
  foreach(_stage vertex fragment)
    set(_source "${CMAKE_CURRENT_SOURCE_DIR}/Shaders/${_program}.${_stage}.slang")
    set(_binary "${CMAKE_CURRENT_BINARY_DIR}/${_program}.${_stage}.spv")
    set(_embedded "${CMAKE_CURRENT_BINARY_DIR}/${_program}.${_stage}.cpp")
    if(_stage STREQUAL "vertex")
      set(_symbol "${_function_prefix}Vertex")
      set(_data_symbol "${_program}VertexWords")
    else()
      set(_symbol "${_function_prefix}Fragment")
      set(_data_symbol "${_program}FragmentWords")
    endif()
    add_custom_command(OUTPUT "${_binary}"
      COMMAND "${TENGINE_SLANGC}" "${_source}"
        -entry main -stage "${_stage}" -target spirv -profile spirv_1_5
        -matrix-layout-column-major -o "${_binary}"
      DEPENDS "${_source}" "${CMAKE_CURRENT_SOURCE_DIR}/Shaders/Scene.slang"
      VERBATIM)
    add_custom_command(OUTPUT "${_embedded}"
      COMMAND "${CMAKE_COMMAND}" "-DINPUT=${_binary}" "-DOUTPUT=${_embedded}"
        "-DSYMBOL=${_symbol}" "-DDATA_SYMBOL=${_data_symbol}"
        -P "${TENGINE_SOURCE_DIR}/cmake/modules/EmbedSpirv.cmake"
      DEPENDS "${_binary}" "${TENGINE_SOURCE_DIR}/cmake/modules/EmbedSpirv.cmake"
      VERBATIM)
    list(APPEND _shader_sources "${_embedded}")
  endforeach()
endforeach()
tengine_add_library(Renderer
  Commands.cpp ShaderInterface.cpp Renderer.cpp
  VulkanBackend.cpp VulkanResources.cpp Pipelines.cpp
  Resources.cpp WorldDrawing.cpp OverlayDrawing.cpp
  ${_shader_sources})
target_link_libraries(tengine_Renderer
  PUBLIC tengine::Scene tengine::Assets tengine::Platform tengine::Math tengine::Support
  PRIVATE Vulkan::Vulkan SDL3::SDL3 tengine_spirv_reflect)
target_include_directories(tengine_Renderer PRIVATE
  "${TENGINE_SOURCE_DIR}/lib/Assets"
  "${TENGINE_SOURCE_DIR}/lib/Platform")
if(WIN32)
  target_compile_definitions(tengine_Renderer PRIVATE NOMINMAX WIN32_LEAN_AND_MEAN)
endif()

set(_engine_targets)
foreach(_module Support Math Timing Assets Platform Persistence Story Camera Physics Scene Renderer Presentation Application)
  list(APPEND _engine_targets tengine_${_module})
endforeach()
list(APPEND _engine_targets Jolt tengine_spirv_reflect)
export(TARGETS ${_engine_targets}
  NAMESPACE tengine:: FILE "${TENGINE_BINARY_DIR}/sdk/TEngineTargets.cmake")
set(_engine_runtime_libraries "")
get_target_property(_engine_sdl_type SDL3::SDL3 TYPE)
if(_engine_sdl_type STREQUAL "SHARED_LIBRARY")
  set(_engine_runtime_libraries "$<TARGET_FILE:SDL3::SDL3>")
endif()
set(TENGINE_RUNTIME_LICENSE_FILES "" CACHE STRING
  "Additional dependency license files to include in game distributions")
set(_engine_license_files ${TENGINE_RUNTIME_LICENSE_FILES})
foreach(_dependency tomlplusplus jolt stb cgltf spirv-reflect)
  list(APPEND _engine_license_files
    "${TENGINE_SOURCE_DIR}/third_party/${_dependency}/LICENSE")
endforeach()
list(APPEND _engine_license_files
  "${TENGINE_SOURCE_DIR}/third_party/fonts/lexend/OFL.txt"
  "${TENGINE_SOURCE_DIR}/third_party/sdl3/LICENSE.txt"
  "${TENGINE_SOURCE_DIR}/third_party/sdl3/src/hidapi/LICENSE-bsd.txt"
  "${TENGINE_SOURCE_DIR}/third_party/sdl3/src/video/yuv2rgb/LICENSE"
  "${TENGINE_SOURCE_DIR}/third_party/spirv-reflect/include/spirv/LICENSE")
foreach(_license IN LISTS _engine_license_files)
  if(NOT EXISTS "${_license}")
    message(FATAL_ERROR "Missing dependency license: ${_license}")
  endif()
endforeach()
if(NOT EXISTS "${TENGINE_SOURCE_DIR}/third_party/ftxui/LICENSE")
  message(FATAL_ERROR "Missing dependency license: FTXUI")
endif()
list(REMOVE_DUPLICATES _engine_license_files)
set(_engine_config [=[
include(CMakeFindDependencyMacro)
find_dependency(Vulkan 1.3)
set(SDL3_DIR "@TENGINE_BINARY_DIR@/third_party/sdl3")
find_dependency(SDL3 3.2 CONFIG NO_DEFAULT_PATH)
find_dependency(Threads)
include("${CMAKE_CURRENT_LIST_DIR}/../TEngineTargets.cmake")
set(TEngine_COMPILER "@CMAKE_CXX_COMPILER@")
set(TEngine_COMPILER_ID "@CMAKE_CXX_COMPILER_ID@")
set(TEngine_COMPILER_VERSION "@CMAKE_CXX_COMPILER_VERSION@")
set(TEngine_FRONTEND "@CMAKE_CXX_COMPILER_FRONTEND_VARIANT@")
set(TEngine_POINTER_SIZE "@CMAKE_SIZEOF_VOID_P@")
set(TEngine_CONFIGURATION "$<CONFIG>")
set(TEngine_MSVC_RUNTIME "@CMAKE_MSVC_RUNTIME_LIBRARY@")
set(TEngine_RUNTIME_LIBRARIES "@_engine_runtime_libraries@")
set(TEngine_LICENSE_FILES "@_engine_license_files@")
foreach(_target Support Math Timing Assets Platform Persistence Story Camera Physics Scene Renderer Presentation Application Jolt tengine_spirv_reflect)
  if(TARGET tengine::${_target})
    get_target_property(_type tengine::${_target} TYPE)
    if(NOT _type STREQUAL "INTERFACE_LIBRARY")
      foreach(_configuration DEBUG RELEASE RELWITHDEBINFO MINSIZEREL)
        set_property(TARGET tengine::${_target} PROPERTY
          MAP_IMPORTED_CONFIG_${_configuration} "${TEngine_CONFIGURATION}")
      endforeach()
    endif()
  endif()
endforeach()
unset(_target)
unset(_configuration)
unset(_type)
]=])
string(CONFIGURE "${_engine_config}" _engine_config @ONLY)
file(GENERATE OUTPUT "${TENGINE_BINARY_DIR}/sdk/$<CONFIG>/TEngineConfig.cmake" CONTENT "${_engine_config}")
file(WRITE "${TENGINE_BINARY_DIR}/sdk/CopyRuntime.cmake" [=[
file(MAKE_DIRECTORY "${OUTPUT}")
set(_copied)
foreach(_dll IN LISTS DLLS)
  if(NOT _dll STREQUAL "")
    file(COPY "${_dll}" DESTINATION "${OUTPUT}" FOLLOW_SYMLINK_CHAIN)
    set(_current "${_dll}")
    while(IS_SYMLINK "${_current}")
      get_filename_component(_name "${_current}" NAME)
      list(APPEND _copied "${OUTPUT}/${_name}")
      file(READ_SYMLINK "${_current}" _next)
      if(IS_ABSOLUTE "${_next}")
        set(_current "${_next}")
      else()
        get_filename_component(_parent "${_current}" DIRECTORY)
        set(_current "${_parent}/${_next}")
      endif()
    endwhile()
    get_filename_component(_name "${_current}" NAME)
    list(APPEND _copied "${OUTPUT}/${_name}")
  endif()
endforeach()
if(DEFINED MANIFEST)
  list(REMOVE_DUPLICATES _copied)
  file(WRITE "${MANIFEST}" "")
  foreach(_file IN LISTS _copied)
    file(APPEND "${MANIFEST}" "${_file}\n")
  endforeach()
endif()
]=])
file(GENERATE OUTPUT "${TENGINE_BINARY_DIR}/lib/CLI/$<CONFIG>/CLIConfig.h" CONTENT
"#ifndef TENGINE_CLI_CONFIG_H
#define TENGINE_CLI_CONFIG_H
#define TENGINE_ENGINE_PACKAGE R\"engine(${TENGINE_BINARY_DIR}/sdk/$<CONFIG>)engine\"
#define TENGINE_ENGINE_COMPILER R\"engine(${CMAKE_CXX_COMPILER})engine\"
#define TENGINE_CMAKE R\"engine(${CMAKE_COMMAND})engine\"
#define TENGINE_ENGINE_CONFIGURATION R\"engine($<CONFIG>)engine\"
#define TENGINE_SOURCE_ROOT R\"engine(${TENGINE_SOURCE_DIR})engine\"
#define TENGINE_SLANG_COMPILER R\"engine(${TENGINE_SLANGC})engine\"
#define TENGINE_GENERATOR R\"engine(${CMAKE_GENERATOR})engine\"
#define TENGINE_GENERATOR_PLATFORM R\"engine(${CMAKE_GENERATOR_PLATFORM})engine\"
#define TENGINE_GENERATOR_TOOLSET R\"engine(${CMAKE_GENERATOR_TOOLSET})engine\"
#endif
")

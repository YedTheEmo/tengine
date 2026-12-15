include_guard(GLOBAL)

function(tengine_set_warnings target)
  if(MSVC OR CMAKE_CXX_COMPILER_FRONTEND_VARIANT STREQUAL "MSVC")
    target_compile_options(${target} PRIVATE /W4 /permissive- /Zc:__cplusplus)
    target_compile_definitions(${target} PRIVATE _CRT_SECURE_NO_WARNINGS)
  elseif(CMAKE_CXX_COMPILER_ID MATCHES "^(GNU|Clang|AppleClang)$")
    target_compile_options(${target} PRIVATE -Wall -Wextra)
  endif()
endfunction()

function(tengine_add_library name)
  if(NOT "${name}" MATCHES "^[A-Z][A-Za-z0-9]*$")
    message(FATAL_ERROR "Engine library names must use capitalized module names: ${name}")
  endif()

  cmake_parse_arguments(PARSE_ARGV 1 ARG "HEADER_ONLY" "" "")
  set(_target "tengine_${name}")

  if(ARG_HEADER_ONLY)
    if(ARG_UNPARSED_ARGUMENTS)
      message(FATAL_ERROR "Header-only module ${name} cannot specify compiled sources")
    endif()
    add_library(${_target} INTERFACE)
    target_include_directories(${_target} INTERFACE "${TENGINE_SOURCE_DIR}/include")
    target_compile_features(${_target} INTERFACE cxx_std_20)
  else()
    if(NOT ARG_UNPARSED_ARGUMENTS)
      message(FATAL_ERROR "Compiled module ${name} requires an explicit source list")
    endif()
    add_library(${_target} STATIC ${ARG_UNPARSED_ARGUMENTS})
    target_include_directories(${_target}
      PUBLIC "${TENGINE_SOURCE_DIR}/include"
      PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}" "${CMAKE_CURRENT_BINARY_DIR}")
    target_compile_features(${_target} PUBLIC cxx_std_20)
    set_target_properties(${_target} PROPERTIES CXX_EXTENSIONS OFF)
    tengine_set_warnings(${_target})
  endif()

  add_library(tengine::${name} ALIAS ${_target})
  set_target_properties(${_target} PROPERTIES EXPORT_NAME ${name})
endfunction()

function(tengine_add_tool name)
  if(NOT ARGN)
    message(FATAL_ERROR "Tool ${name} requires an explicit source list")
  endif()
  add_executable(${name} ${ARGN})
  target_include_directories(${name} PRIVATE
    "${TENGINE_SOURCE_DIR}/include"
    "${CMAKE_CURRENT_SOURCE_DIR}"
    "${CMAKE_CURRENT_BINARY_DIR}")
  target_compile_features(${name} PRIVATE cxx_std_20)
  set_target_properties(${name} PROPERTIES CXX_EXTENSIONS OFF)
  tengine_set_warnings(${name})
endfunction()

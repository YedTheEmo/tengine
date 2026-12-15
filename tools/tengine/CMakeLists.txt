tengine_add_tool(tengine tengine.cpp)
target_link_libraries(tengine PRIVATE tengine::CLI)
add_dependencies(tengine tengine_Application)
if(WIN32)
  add_custom_command(TARGET tengine POST_BUILD
    COMMAND "${CMAKE_COMMAND}" "-DDLLS=$<TARGET_RUNTIME_DLLS:tengine>"
      "-DOUTPUT=$<TARGET_FILE_DIR:tengine>"
      -P "${TENGINE_BINARY_DIR}/sdk/CopyRuntime.cmake"
    VERBATIM)
endif()

set(_cli_license_files ${_engine_license_files}
  "${TENGINE_SOURCE_DIR}/third_party/ftxui/LICENSE")
foreach(_license IN LISTS _cli_license_files)
  get_filename_component(_license_name "${_license}" NAME)
  get_filename_component(_license_directory "${_license}" DIRECTORY)
  get_filename_component(_dependency "${_license_directory}" NAME)
  add_custom_command(TARGET tengine POST_BUILD
    COMMAND "${CMAKE_COMMAND}" -E make_directory
      "$<TARGET_FILE_DIR:tengine>/licenses/${_dependency}"
    COMMAND "${CMAKE_COMMAND}" -E copy_if_different "${_license}"
      "$<TARGET_FILE_DIR:tengine>/licenses/${_dependency}/${_license_name}"
    VERBATIM)
endforeach()

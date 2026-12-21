# Keep the upstream package intact. The embedded engine has a separate
# native build; the external connector never needs a second Cargo build.
if(NOT WIN32)
  return()
endif()
find_package(Python3 3.11 REQUIRED COMPONENTS Interpreter)
set(_connector_cache "${CMAKE_BINARY_DIR}/cx")
set(_connector_script "${CMAKE_CURRENT_SOURCE_DIR}/scripts/stage-codex-connector.py")
set(_connector_pin "${CMAKE_CURRENT_SOURCE_DIR}/scripts/windows-connector-release.json")
# Check the deployed inventory even on incremental builds. A missing DLL
# or license must not be hidden by a still-present entrypoint or stamp.
add_custom_target(maichat_windows_connector
  COMMAND "${Python3_EXECUTABLE}" "${_connector_script}" --platform windows --cache "${_connector_cache}"
          --output "$<TARGET_FILE_DIR:maichat>/connector"
  DEPENDS "${_connector_script}" "${_connector_pin}"
  COMMENT "Verifying the complete official OpenAI Codex Windows package"
  VERBATIM)
add_dependencies(maichat maichat_windows_connector)
set_property(TARGET maichat APPEND PROPERTY LINK_DEPENDS "${_connector_pin}" "${_connector_script}")
add_test(NAME windows_codex_connector_runtime
  COMMAND "${Python3_EXECUTABLE}" -B "${CMAKE_CURRENT_SOURCE_DIR}/tests/check_codex_connector_runtime.py"
          "$<TARGET_FILE_DIR:maichat>/connector/bin/codex.exe")

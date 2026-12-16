# Optional *use* of the external connector must not depend on PATH or a
# Store execution alias. Its build is separate from the in-process backend.
if(NOT WIN32)
  return()
endif()
find_package(Python3 3.11 REQUIRED COMPONENTS Interpreter)
set(_connector_cache "${CMAKE_BINARY_DIR}/cx")
set(_connector_script "${CMAKE_CURRENT_SOURCE_DIR}/scripts/build-windows-connector.py")
set(_connector_pin "${CMAKE_CURRENT_SOURCE_DIR}/scripts/windows-connector-release.json")
set(_connector_files codex.exe codex-code-mode-host.exe codex-command-runner.exe
    codex-windows-sandbox-setup.exe codex-exec-server.exe LICENSE NOTICE manifest.json)
list(TRANSFORM _connector_files PREPEND "${_connector_cache}/dist/")
add_custom_command(OUTPUT ${_connector_files}
  COMMAND "${Python3_EXECUTABLE}" "${_connector_script}" --cache "${_connector_cache}"
          --rustup "${MAICHAT_CODEX_RUSTUP}" --jobs "${MAICHAT_CODEX_BUILD_JOBS}"
  DEPENDS "${_connector_script}" "${_connector_pin}"
  COMMENT "Building the pinned standalone Windows Codex connector and helpers"
  VERBATIM)
add_custom_target(maichat_windows_connector DEPENDS ${_connector_files})
add_dependencies(maichat maichat_windows_connector)
set_property(TARGET maichat APPEND PROPERTY LINK_DEPENDS ${_connector_files})
add_custom_command(TARGET maichat POST_BUILD
  COMMAND "${CMAKE_COMMAND}" -E make_directory "$<TARGET_FILE_DIR:maichat>/connector"
  COMMAND "${CMAKE_COMMAND}" -E copy_if_different ${_connector_files} "$<TARGET_FILE_DIR:maichat>/connector"
  VERBATIM)

# Probe the deployed executable using an empty account profile. This runs
# separately from the build, without contacting a model or prompting a user.
add_test(NAME windows_codex_connector_runtime
  COMMAND "${Python3_EXECUTABLE}" -B "${CMAKE_CURRENT_SOURCE_DIR}/tests/check_codex_connector_runtime.py"
          "$<TARGET_FILE_DIR:maichat>/connector/codex.exe")

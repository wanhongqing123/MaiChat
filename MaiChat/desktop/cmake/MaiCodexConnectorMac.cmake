# The external CLI is a separate official distribution. It never uses the
# embedded agent's Cargo target directory, headers or runtime library.
if(NOT APPLE)
  return()
endif()
find_package(Python3 3.11 REQUIRED COMPONENTS Interpreter)
set(_host_cache "$ENV{HOME}/Library/Caches/MaiChat/HostConnector" CACHE PATH
    "Verified upstream archives for the external Codex connector")
set(_host_script "${CMAKE_CURRENT_SOURCE_DIR}/scripts/stage-codex-connector.py")
set(_host_pin "${CMAKE_CURRENT_SOURCE_DIR}/scripts/macos-connector-release.json")
set(_host_bundle "$<TARGET_BUNDLE_DIR:maichat>/Contents/Resources/connector")
add_custom_target(maichat_macos_connector
  COMMAND "${Python3_EXECUTABLE}" -B "${_host_script}" --platform macos
          --cache "${_host_cache}" --output "${_host_bundle}"
  DEPENDS "${_host_script}" "${_host_pin}"
  COMMENT "Verifying the official Codex package for macOS arm64"
  VERBATIM)
add_dependencies(maichat maichat_macos_connector)
add_test(NAME macos_codex_connector_runtime
  COMMAND "${Python3_EXECUTABLE}" -B "${CMAKE_CURRENT_SOURCE_DIR}/tests/check_codex_connector_runtime.py"
          "${_host_bundle}/bin/codex")

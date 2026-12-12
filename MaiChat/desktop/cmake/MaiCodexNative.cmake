# The product consumes the pinned sibling CodexAgent submodule, never a separate fork checkout or
# a prebuilt library with an unverified source identity. Rust remains in-process;
# no CLI/TUI/app-server executable is built or launched by this target.
set(MAICHAT_CODEX_CARGO_PROFILE "release" CACHE STRING "Pinned Codex native Cargo profile")
set(MAICHAT_CODEX_TARGET_DIRECTORY "${CMAKE_BINARY_DIR}/codex-native" CACHE PATH "Reusable Codex Cargo output cache")
set(MAICHAT_CODEX_BUILD_JOBS "3" CACHE STRING "Bound native compiler concurrency")
find_program(MAICHAT_CODEX_RUSTUP NAMES rustup HINTS "$ENV{HOME}/.cargo/bin" REQUIRED)
find_package(Python3 COMPONENTS Interpreter REQUIRED)
set(_codex_root "${CMAKE_CURRENT_SOURCE_DIR}/../../CodexAgent")
set(_codex_workspace "${_codex_root}/codex-rs")
if(NOT EXISTS "${_codex_workspace}/maichat-agent/Cargo.toml")
  message(FATAL_ERROR "CodexAgent is missing. Run git submodule update --init CodexAgent at the repository root.")
endif()
if(WIN32)
  set(_codex_name "codex_maichat_agent.dll")
  set(_codex_helper_name "maichat-codex-helper.exe")
elseif(APPLE)
  set(_codex_name "libcodex_maichat_agent.dylib")
else()
  set(_codex_name "libcodex_maichat_agent.so")
endif()
if(NOT WIN32)
  set(_codex_helper_name "maichat-codex-helper")
endif()
set(_codex_library "${MAICHAT_CODEX_TARGET_DIRECTORY}/${MAICHAT_CODEX_CARGO_PROFILE}/${_codex_name}")
set(_codex_environment "CARGO_TARGET_DIR=${MAICHAT_CODEX_TARGET_DIRECTORY}" "CARGO_INCREMENTAL=0")
if(APPLE AND CMAKE_OSX_DEPLOYMENT_TARGET)
  list(APPEND _codex_environment "MACOSX_DEPLOYMENT_TARGET=${CMAKE_OSX_DEPLOYMENT_TARGET}")
endif()
# Always ask Cargo to check its dependency graph. Cargo itself reuses unchanged
# outputs; a hand-maintained source glob could miss a retained path dependency.
add_custom_target(maichat_codex_native
  COMMAND ${CMAKE_COMMAND} -E env ${_codex_environment}
    "${MAICHAT_CODEX_RUSTUP}" run 1.99.1 cargo build --offline --locked
      --profile "${MAICHAT_CODEX_CARGO_PROFILE}" --jobs "${MAICHAT_CODEX_BUILD_JOBS}"
      -p codex-maichat-agent --lib --bin maichat-codex-helper
  COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/cmake/WriteCodexNotices.py"
    --source "${_codex_root}" --output "${CMAKE_CURRENT_BINARY_DIR}/CODEX_THIRD_PARTY_NOTICES.txt"
  WORKING_DIRECTORY "${_codex_workspace}"
  BYPRODUCTS "${_codex_library}" "${MAICHAT_CODEX_TARGET_DIRECTORY}/${MAICHAT_CODEX_CARGO_PROFILE}/${_codex_helper_name}"
  COMMENT "Building pinned in-process Codex engine (no frontend transport)"
  VERBATIM)
add_dependencies(maichat maichat_codex_native)
# A target-order dependency alone does not rerun the executable's POST_BUILD
# deployment when only Cargo outputs change. Track both dynamic artifacts so a
# Rust-only fix cannot leave the old library/helper inside an otherwise green App.
set_property(TARGET maichat APPEND PROPERTY LINK_DEPENDS
  "${_codex_library}"
  "${MAICHAT_CODEX_TARGET_DIRECTORY}/${MAICHAT_CODEX_CARGO_PROFILE}/${_codex_helper_name}")
if(APPLE)
  set(_codex_destination "$<TARGET_BUNDLE_DIR:maichat>/Contents/Frameworks")
  set(_codex_notices "$<TARGET_BUNDLE_DIR:maichat>/Contents/Resources/ThirdPartyLicenses")
  set(_codex_helper_destination "$<TARGET_BUNDLE_DIR:maichat>/Contents/Helpers")
else()
  set(_codex_destination "$<TARGET_FILE_DIR:maichat>")
  set(_codex_notices "$<TARGET_FILE_DIR:maichat>/ThirdPartyLicenses")
  set(_codex_helper_destination "$<TARGET_FILE_DIR:maichat>")
endif()
add_custom_command(TARGET maichat POST_BUILD
  COMMAND ${CMAKE_COMMAND} -E make_directory "${_codex_destination}" "${_codex_notices}" "${_codex_helper_destination}"
  COMMAND ${CMAKE_COMMAND} -E copy_if_different "${_codex_library}" "${_codex_destination}/${_codex_name}"
  COMMAND ${CMAKE_COMMAND} -E copy_if_different
    "${MAICHAT_CODEX_TARGET_DIRECTORY}/${MAICHAT_CODEX_CARGO_PROFILE}/${_codex_helper_name}"
    "${_codex_helper_destination}/${_codex_helper_name}"
  COMMAND ${CMAKE_COMMAND} -E copy_if_different "${_codex_root}/LICENSE" "${_codex_notices}/CODEX_LICENSE"
  COMMAND ${CMAKE_COMMAND} -E copy_if_different "${_codex_root}/NOTICE" "${_codex_notices}/CODEX_NOTICE"
  COMMAND ${CMAKE_COMMAND} -E copy_if_different "${_codex_root}/MAI_CRATES.json" "${_codex_notices}/CODEX_CRATES.json"
  COMMAND ${CMAKE_COMMAND} -E copy_if_different "${CMAKE_CURRENT_BINARY_DIR}/CODEX_THIRD_PARTY_NOTICES.txt"
    "${_codex_notices}/CODEX_THIRD_PARTY_NOTICES.txt"
  VERBATIM)
if(APPLE)
  # Cargo's cdylib ID defaults to its build path. Relocate only the copied
  # bundle artifact, then restore its ad-hoc signature. The original compiler
  # output remains available for source/artifact identity diagnostics.
  add_custom_command(TARGET maichat POST_BUILD
    COMMAND "${CMAKE_INSTALL_NAME_TOOL}" -id "@rpath/libcodex_maichat_agent.dylib"
      "${_codex_destination}/${_codex_name}"
    COMMAND /usr/bin/codesign --force --sign - "${_codex_destination}/${_codex_name}"
    COMMAND /usr/bin/codesign --force --sign - "${_codex_helper_destination}/${_codex_helper_name}"
    VERBATIM)
endif()

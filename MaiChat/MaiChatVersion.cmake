# Desktop packaging and standalone SDK builds use the same numeric version.
# Reconfigure existing build trees after changing the version file.
set(_maichat_version_file "${CMAKE_CURRENT_LIST_DIR}/VERSION")
set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${_maichat_version_file}")
file(READ "${_maichat_version_file}" MAICHAT_RELEASE_VERSION)
string(REGEX REPLACE "\r?\n$" "" MAICHAT_RELEASE_VERSION "${MAICHAT_RELEASE_VERSION}")
# file(READ) normalizes line endings, so also compare the original bytes.
file(READ "${_maichat_version_file}" _maichat_raw HEX)
string(HEX "${MAICHAT_RELEASE_VERSION}" _maichat_numeric)
if(NOT _maichat_raw MATCHES "^${_maichat_numeric}(0d0a|0a)?$" OR
   NOT MAICHAT_RELEASE_VERSION MATCHES "^(0|[1-9][0-9]*)[.](0|[1-9][0-9]*)[.](0|[1-9][0-9]*)$")
  message(FATAL_ERROR "Expected a numeric X.Y.Z version in ${_maichat_version_file}")
endif()
unset(_maichat_numeric)
unset(_maichat_raw)
unset(_maichat_version_file)

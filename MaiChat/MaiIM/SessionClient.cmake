# Native hosts supply their existing OpenSSL, SQLite, WebSocket++ and curl
# targets. Compile the SDK sources in that toolchain, including mobile archives.
# The lightweight Node-API package does not pull in those native dependencies.
if(NOT TARGET MaiIM::Sessions)
  add_library(maiim_native_sessions INTERFACE)
  add_library(MaiIM::Sessions ALIAS maiim_native_sessions)
  target_compile_features(maiim_native_sessions INTERFACE cxx_std_17)
  target_include_directories(maiim_native_sessions INTERFACE
    "${CMAKE_CURRENT_LIST_DIR}" "${CMAKE_CURRENT_LIST_DIR}/../SessionSync")
  target_sources(maiim_native_sessions INTERFACE
    "${CMAKE_CURRENT_LIST_DIR}/SessionClient.cpp"
    "${CMAKE_CURRENT_LIST_DIR}/SessionBindings.cpp")
endif()

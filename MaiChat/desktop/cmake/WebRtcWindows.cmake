# WindowsPeer is built by upstream GN alongside WebRTC. Qt links only
# the C import library and never shares C++ runtime objects with Chromium.
function(maichat_enable_windows_webrtc target)
  if(NOT MSVC OR NOT CMAKE_SIZEOF_VOID_P EQUAL 8)
    message(FATAL_ERROR "The Windows WebRTC peer requires MSVC x64.")
  endif()
  set(out "${MAICHAT_WEBRTC_SDK}")
  set(runtime "${EXECUTABLE_OUTPUT_PATH}")
  if(NOT runtime)
    set(runtime "${CMAKE_CURRENT_BINARY_DIR}")
  endif()
  add_custom_target(windows_peer
    COMMAND ${CMAKE_COMMAND} -E make_directory "${runtime}"
    COMMAND ${CMAKE_COMMAND} -E copy_if_different "${out}/maichat_webrtc.dll" "${runtime}"
    VERBATIM)
  add_dependencies(windows_peer maichat_verify_webrtc)
  add_dependencies(${target} windows_peer)
  target_sources(${target} PRIVATE src/remote/WebRtcEngineWindows.cpp)
  target_link_libraries(${target} PRIVATE "${out}/maichat_webrtc.lib" user32 gdi32 comctl32)
endfunction()

function(maichat_stage_windows_webrtc target)
  add_custom_command(TARGET ${target} POST_BUILD
    COMMAND ${CMAKE_COMMAND} -E copy_if_different "${MAICHAT_WEBRTC_SDK}/maichat_webrtc.dll"
      "$<TARGET_FILE_DIR:${target}>"
    COMMAND ${CMAKE_COMMAND} -E copy_if_different "${MAICHAT_WEBRTC_SDK}/LICENSE.md"
      "$<TARGET_FILE_DIR:${target}>/WebRTC-NOTICE.txt" VERBATIM)
endfunction()

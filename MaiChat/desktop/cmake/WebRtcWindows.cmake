# The WebRTC archive has Chromium's libc++ ABI. Keep that ABI (and its static
# BoringSSL/CRT) inside a DLL. Only borrowed C buffers cross into the Qt app.
set(MAICHAT_WEBRTC_WINDOWS_ROOT "${CMAKE_CURRENT_SOURCE_DIR}/../../.cache/webrtc/m161"
    CACHE PATH "SDK prepared by scripts/prepare-windows-webrtc.py")
function(maichat_enable_windows_webrtc target)
  set(sdk "${MAICHAT_WEBRTC_WINDOWS_ROOT}")
  if(NOT MSVC OR NOT CMAKE_SIZEOF_VOID_P EQUAL 8 OR NOT EXISTS "${sdk}/cxx/__config_site"
      OR NOT EXISTS "${sdk}/webrtc/lib/webrtc.lib")
    message(FATAL_ERROR "Windows x64 remote desktop requires the pinned SDK. Run scripts/prepare-windows-webrtc.py or explicitly disable MAICHAT_ENABLE_REMOTE_DESKTOP.")
  endif()
  file(STRINGS "${sdk}/webrtc/VERSIONS" revision REGEX "^WEBRTC_COMMIT=")
  if(NOT revision STREQUAL "WEBRTC_COMMIT=4861d8c0bf592de7af462ca4f507f86f9f281796")
    message(FATAL_ERROR "Unexpected Windows WebRTC revision")
  endif()
  find_program(WEBRTC_CLANG_CL clang-cl HINTS "$ENV{ProgramFiles}/LLVM/bin" "D:/Program Files/LLVM/bin" REQUIRED)
  set(inc "${sdk}/webrtc/include")
  set(src "${CMAKE_CURRENT_SOURCE_DIR}/src/remote")
  set(out "${CMAKE_CURRENT_BINARY_DIR}/windows-peer")
  file(MAKE_DIRECTORY "${out}")
  add_custom_command(OUTPUT "${out}/maichat_webrtc.lib" "${out}/maichat_webrtc.dll"
    COMMAND "${WEBRTC_CLANG_CL}" /nologo /MT /LD /std:c++20 /O2 /Zc:__cplusplus /bigobj
      /DNDEBUG /DNOMINMAX /DWEBRTC_WIN /D_WIN32_WINNT=0x0A00 /DWIN32_LEAN_AND_MEAN
      /DUNICODE /D_UNICODE /DRTC_ENABLE_WIN_WGC /DRTC_ENABLE_H265 /GR- /clang:-nostdinc++
      "/I${sdk}/cxx" "/I${inc}" "/I${inc}/third_party/abseil-cpp" "/I${inc}/third_party/libyuv/include"
      "${src}/WindowsPeer.cpp" /Fe:maichat_webrtc.dll /link /NODEFAULTLIB:libc++.lib
      "${sdk}/webrtc/lib/webrtc.lib" winmm.lib ws2_32.lib strmiids.lib crypt32.lib dmoguids.lib
      iphlpapi.lib msdmo.lib secur32.lib wmcodecdspuuid.lib ntdll.lib userenv.lib ole32.lib
      oleaut32.lib user32.lib gdi32.lib advapi32.lib bcrypt.lib shell32.lib Shlwapi.lib
      Dwmapi.lib dxgi.lib d3d11.lib synchronization.lib
    WORKING_DIRECTORY "${out}" VERBATIM
    DEPENDS "${src}/WindowsPeer.cpp" "${src}/WindowsPeer.h" "${sdk}/webrtc/lib/webrtc.lib"
            "${sdk}/cxx/__config_site" "${CMAKE_CURRENT_FUNCTION_LIST_FILE}")
  # Tests link the core without building maichat, so stage their DLL as well.
  set(runtime "${EXECUTABLE_OUTPUT_PATH}")
  if(NOT runtime)
    set(runtime "${CMAKE_CURRENT_BINARY_DIR}")
  endif()
  add_custom_target(windows_peer DEPENDS "${out}/maichat_webrtc.lib" "${out}/maichat_webrtc.dll"
    COMMAND ${CMAKE_COMMAND} -E make_directory "${runtime}"
    COMMAND ${CMAKE_COMMAND} -E copy_if_different "${out}/maichat_webrtc.dll" "${runtime}" VERBATIM)
  add_dependencies(${target} windows_peer)
  target_sources(${target} PRIVATE src/remote/WebRtcEngineWindows.cpp)
  target_link_libraries(${target} PRIVATE "${out}/maichat_webrtc.lib" user32 gdi32 comctl32)
endfunction()

function(maichat_stage_windows_webrtc target)
  add_custom_command(TARGET ${target} POST_BUILD
    COMMAND ${CMAKE_COMMAND} -E copy_if_different "${CMAKE_CURRENT_BINARY_DIR}/windows-peer/maichat_webrtc.dll"
      "$<TARGET_FILE_DIR:${target}>"
    COMMAND ${CMAKE_COMMAND} -E copy_if_different "${MAICHAT_WEBRTC_WINDOWS_ROOT}/webrtc/NOTICE"
      "$<TARGET_FILE_DIR:${target}>/WebRTC-NOTICE.txt" VERBATIM)
endfunction()

# 文件作用：配置 Qt 桌面端、IM、远程桌面、创作中心与 MaiAgent 的构建目标。
# 平台 SDK 和可选媒体能力由配置阶段检查；真实编译命令可导出给 clangd。
cmake_minimum_required(VERSION 3.25)
if(CMAKE_HOST_APPLE)
  # Keep the application's deployment target aligned with the pinned Qt SDK.
  if(NOT CMAKE_OSX_DEPLOYMENT_TARGET)
    set(CMAKE_OSX_DEPLOYMENT_TARGET "14.4" CACHE STRING "Minimum macOS version" FORCE)
  elseif(CMAKE_OSX_DEPLOYMENT_TARGET VERSION_LESS "14.4")
    message(FATAL_ERROR "The pinned Qt 6.12 SDK requires macOS 14.4 or later")
  endif()
endif()


# C 用于 MaiAgent/third_party/md4c（Markdown 解析，纯 C 实现）。
# Desktop release version; mobile product metadata is maintained independently.
include("${CMAKE_CURRENT_LIST_DIR}/../MaiChatVersion.cmake")
project(MaiChatDesktop VERSION ${MAICHAT_RELEASE_VERSION} LANGUAGES C CXX)
if(MSVC AND MSVC_VERSION LESS 1930)
  message(FATAL_ERROR "The source Qt 6 desktop build requires MSVC 2022 or later")
endif()
include(cmake/MaiChatMsvcIncludes.cmake)
if(APPLE)
  # Metal 使用 .m，桌面原生桥使用 .mm；先在宿主目录建立各自的语言规则。
  enable_language(OBJC OBJCXX)
endif()

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
if(MSVC)
  # Encoding is shared; dependency targets retain their own conformance and
  # exception settings (in particular OpenCV's explicit /EHa).
  add_compile_options("$<$<COMPILE_LANGUAGE:C,CXX>:/utf-8>")
endif()
set(CMAKE_AUTOMOC ON)
set(CMAKE_AUTORCC ON)

option(MAICHAT_LOCAL_PREVIEW "Use an isolated local-preview data/settings identity" OFF)
option(MAICHAT_USE_FAKE_CLIENT "Use the fake IM client for desktop UI development" OFF)
# The Windows DLL and macOS framework use the same WebRTC source pin.
option(MAICHAT_ENABLE_REMOTE_DESKTOP "Build remote desktop support" ON)

if(MAICHAT_ENABLE_REMOTE_DESKTOP AND (WIN32 OR APPLE))
  find_package(Python3 COMPONENTS Interpreter REQUIRED)
  if(WIN32)
    set(_rtc_platform windows)
    include(cmake/WebRtcWindows.cmake)
  else()
    set(_rtc_platform macos)
  endif()
  set(MAICHAT_WEBRTC_SDK "${CMAKE_CURRENT_SOURCE_DIR}/../../.cache/webrtc/${_rtc_platform}")
  set(_rtc_verify "${CMAKE_CURRENT_SOURCE_DIR}/../RemoteDesktop/webrtc/build.py")
  set(_rtc_pin "${CMAKE_CURRENT_SOURCE_DIR}/../RemoteDesktop/webrtc/REVISION")
  set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${_rtc_pin}")
  file(STRINGS "${_rtc_pin}" _rtc_revision LIMIT_COUNT 1)
  execute_process(COMMAND "${Python3_EXECUTABLE}" "${_rtc_verify}" verify "${_rtc_platform}"
                  COMMAND_ERROR_IS_FATAL ANY)
  add_custom_target(maichat_verify_webrtc
    COMMAND "${Python3_EXECUTABLE}" "${_rtc_verify}" verify "${_rtc_platform}" VERBATIM)
  if(APPLE)
    set(MAICHAT_WEBRTC "${MAICHAT_WEBRTC_SDK}/WebRTC.framework")
  endif()
endif()

# 所有桌面目标使用 desktop/qt 的同一份 UI 源码 SDK；网络和媒体使用普通 C++/原生后端。
include(cmake/MaiChatQt.cmake)
find_package(ZLIB REQUIRED)

# md4c：CommonMark + GFM 扩展的 Markdown 解析器（与 Qt 内嵌同源，MIT）。
# 来源 https://github.com/mity/md4c release-0.5.2，见 MaiAgent/third_party/md4c/LICENSE.md。
# ---- MaiAgent：agent 核心，纯 C++ 的库 ----
#
# 直接 add_subdirectory 源码编进来，不走预编译产物：
# 两边同一个工具链、同一套 Release 选项，省掉 ABI 对不上的一整类问题。
#
# 它自带的第三方依赖全在 MaiAgent/third_party 里，**构建过程不下载任何东西**。
# 和这边的依赖不打架：桌面账号与 MaiAgent 复用同一份 OpenSSL 版 curl；
# SQLite 复用核心的 amalgamation；桌面存储不再加载 Qt SQL 驱动。
#
# 测试关掉：那是 MaiAgent 自己仓库里跑的事，不该拖慢这边的构建。
set(MAIAGENT_BUILD_TESTS OFF CACHE BOOL "" FORCE)

# AUTOMOC/AUTOUIC/AUTORCC 是**目录属性**，会顺着 add_subdirectory 传染进去。
# MaiAgent 里一个 Q_OBJECT 都没有，让 moc 去扫它纯属浪费，还会给它每个目标
# 凭空多出一个 mocs_compilation.cpp。进去之前关掉，出来再恢复。
set(_maichat_automoc ${CMAKE_AUTOMOC})
set(_maichat_autouic ${CMAKE_AUTOUIC})
set(_maichat_autorcc ${CMAKE_AUTORCC})
set(CMAKE_AUTOMOC OFF)
set(CMAKE_AUTOUIC OFF)
set(CMAKE_AUTORCC OFF)

# 还要把 ZLIB_FOUND 一起藏起来。
#
# 上面那句 find_package(ZLIB REQUIRED) 把 ZLIB_FOUND 留在了当前作用域，
# 而子目录会继承它。curl 的 CMakeLists 是这么写的：
#
#     curl_dependency_option(ZLIB)   # 看 CURL_ZLIB，我们已经设成 OFF 了
#     if(ZLIB_FOUND)                 # 但这一句不看 CURL_ZLIB，只看有没有找到过
#       list(APPEND CURL_LIBS ZLIB::ZLIB)
#
# 所以光在 MaiAgent 那边设 CURL_ZLIB=OFF 是拦不住的。而这边的 ZLIB 指的是
# Qt 自带的私有副本（include/QtZlib），它的 zlib.h 第一行就 #include <qglobal.h>——
# curl 的 C 文件没有 Qt 的 include 路径，编译直接 C1083，报错还落在 curl 的源码里。
set(_maichat_zlib_found ${ZLIB_FOUND})
set(ZLIB_FOUND FALSE)

if(WIN32)
  option(MAICHAT_ENABLE_FFMPEG "Build shared MaiChat image filters with FFmpeg" ON)
  if(MAICHAT_ENABLE_FFMPEG)
    set(MAICHAT_FFMPEG_BUILD_DIR "${CMAKE_CURRENT_BINARY_DIR}/vendor/ffmpeg-windows"
      CACHE PATH "Windows FFmpeg build and install directory")
    set(MAIAGENT_BUILD_GRAPHICS ON CACHE BOOL "" FORCE)
    set(MAIAGENT_GRAPHICS_FFMPEG_INCLUDE_DIR
      "${MAICHAT_FFMPEG_BUILD_DIR}/install/include" CACHE PATH "" FORCE)
  endif()
elseif(APPLE)
  set(MAIAGENT_BUILD_GRAPHICS ON CACHE BOOL "" FORCE)
endif()
add_subdirectory(${CMAKE_CURRENT_SOURCE_DIR}/../../MaiAgent maiagent EXCLUDE_FROM_ALL)
add_subdirectory(${CMAKE_CURRENT_SOURCE_DIR}/../Conversation conversation)

set(ZLIB_FOUND ${_maichat_zlib_found})
set(CMAKE_AUTOMOC ${_maichat_automoc})
set(CMAKE_AUTOUIC ${_maichat_autouic})
set(CMAKE_AUTORCC ${_maichat_autorcc})

# Windows 用 MSVC 兼容的 FFmpeg 静态库构建本地滤镜。
if(WIN32)
  if(MAICHAT_ENABLE_FFMPEG)
    set(MAICHAT_FFMPEG_SOURCE "${CMAKE_CURRENT_SOURCE_DIR}/../../MaiAgent/third_party/ffmpeg")
    set(MAICHAT_FFMPEG_BUILD_DIR "${CMAKE_CURRENT_BINARY_DIR}/vendor/ffmpeg-windows"
      CACHE PATH "Windows FFmpeg build and install directory")
    find_program(MAICHAT_MSYS2_BASH NAMES bash.exe
      HINTS "$ENV{MSYS2_ROOT}/usr/bin" "C:/msys64/usr/bin"
            "C:/tools/msys64/usr/bin" "E:/OpenSource/msys64/usr/bin"
      NO_DEFAULT_PATH)
    if(NOT MAICHAT_MSYS2_BASH)
      message(FATAL_ERROR "MSYS2 bash is required for Windows FFmpeg; set MAICHAT_MSYS2_BASH")
    endif()
    find_program(MAICHAT_MESON NAMES meson.exe meson
      HINTS "${CMAKE_CURRENT_BINARY_DIR}/pytools/bin")
    if(NOT MAICHAT_MESON)
      message(FATAL_ERROR "Meson is required to build the vendored Windows dav1d library")
    endif()
    set(MAICHAT_MEDIA_CODEC_SOURCE
      "${CMAKE_CURRENT_SOURCE_DIR}/../../MaiAgent/third_party")
    set(MAICHAT_MEDIA_CODEC_BUILD_DIR
      "${CMAKE_CURRENT_BINARY_DIR}/vendor/media-codecs-windows")
    set(MAICHAT_MEDIA_CODEC_INSTALL_DIR
      "${MAICHAT_MEDIA_CODEC_BUILD_DIR}/install")
    set(MAICHAT_MEDIA_CODEC_ARCHIVES
      "${MAICHAT_MEDIA_CODEC_INSTALL_DIR}/lib/dav1d.lib"
      "${MAICHAT_MEDIA_CODEC_INSTALL_DIR}/lib/libx264.lib"
      "${MAICHAT_MEDIA_CODEC_INSTALL_DIR}/lib/mp3lame.lib"
      "${MAICHAT_MEDIA_CODEC_INSTALL_DIR}/lib/zlib.lib")
    set(MAICHAT_MEDIA_CODEC_SCRIPT
      "${CMAKE_CURRENT_SOURCE_DIR}/scripts/build-media-codecs-windows.ps1")
    add_custom_command(OUTPUT ${MAICHAT_MEDIA_CODEC_ARCHIVES}
      COMMAND powershell.exe -NoProfile -ExecutionPolicy Bypass
        -File "${MAICHAT_MEDIA_CODEC_SCRIPT}"
        -SourceDirectory "${MAICHAT_MEDIA_CODEC_SOURCE}"
        -BuildDirectory "${MAICHAT_MEDIA_CODEC_BUILD_DIR}"
        -MsysBash "${MAICHAT_MSYS2_BASH}"
        -Meson "${MAICHAT_MESON}"
      DEPENDS "${MAICHAT_MEDIA_CODEC_SCRIPT}"
        "${MAICHAT_MEDIA_CODEC_SOURCE}/dav1d/meson.build"
        "${MAICHAT_MEDIA_CODEC_SOURCE}/x264/configure"
        "${MAICHAT_MEDIA_CODEC_SOURCE}/lame/vc_solution/vs2019_libmp3lame.vcxproj"
        "${MAICHAT_MEDIA_CODEC_SOURCE}/opencv/3rdparty/zlib/zlib.h"
      VERBATIM)
    add_custom_target(maichat_media_codecs_build
      DEPENDS ${MAICHAT_MEDIA_CODEC_ARCHIVES})
    set(MAICHAT_FFMPEG_LIBRARIES avdevice avfilter avformat avcodec swresample swscale avutil)
    set(MAICHAT_FFMPEG_ARCHIVES)
    list(APPEND MAICHAT_FFMPEG_ARCHIVES
      "${MAICHAT_FFMPEG_BUILD_DIR}/libmaifftools.lib")
    foreach(library ${MAICHAT_FFMPEG_LIBRARIES})
      list(APPEND MAICHAT_FFMPEG_ARCHIVES
        "${MAICHAT_FFMPEG_BUILD_DIR}/lib${library}/${library}.lib")
    endforeach()
    set(MAICHAT_FFMPEG_SCRIPT "${CMAKE_CURRENT_SOURCE_DIR}/scripts/build-ffmpeg-windows.ps1")
    add_custom_command(OUTPUT ${MAICHAT_FFMPEG_ARCHIVES}
      COMMAND powershell.exe -NoProfile -ExecutionPolicy Bypass -File "${MAICHAT_FFMPEG_SCRIPT}"
        -SourceDirectory "${MAICHAT_FFMPEG_SOURCE}"
        -BuildDirectory "${MAICHAT_FFMPEG_BUILD_DIR}"
        -MsysBash "${MAICHAT_MSYS2_BASH}"
        -CodecInstallDirectory "${MAICHAT_MEDIA_CODEC_INSTALL_DIR}"
      DEPENDS "${MAICHAT_FFMPEG_SOURCE}/configure"
              "${MAICHAT_FFMPEG_SOURCE}/RELEASE" "${MAICHAT_FFMPEG_SCRIPT}"
              "${MAICHAT_FFMPEG_SOURCE}/fftools/Makefile"
              "${MAICHAT_FFMPEG_SOURCE}/fftools/ffmpeg.c"
              "${MAICHAT_FFMPEG_SOURCE}/fftools/ffprobe.c"
              "${MAICHAT_FFMPEG_SOURCE}/fftools/ffmpeg_opt.c"
              "${MAICHAT_FFMPEG_SOURCE}/fftools/cmdutils.c"
              "${MAICHAT_FFMPEG_SOURCE}/fftools/opt_common.c"
              "${MAICHAT_FFMPEG_SOURCE}/fftools/mai_fftools_embed.h"
              "${MAICHAT_FFMPEG_SOURCE}/fftools/mai_fftools_log.c"
              ${MAICHAT_MEDIA_CODEC_ARCHIVES}
      VERBATIM)
    add_custom_target(maichat_ffmpeg_build DEPENDS ${MAICHAT_FFMPEG_ARCHIVES})
    add_dependencies(maichat_ffmpeg_build maichat_media_codecs_build)
    add_dependencies(maiagent_obs_graphics_compile maichat_ffmpeg_build)
    add_dependencies(maiagent_graphics maichat_ffmpeg_build)
    target_link_libraries(maiagent_graphics PRIVATE
      ${MAICHAT_FFMPEG_ARCHIVES} ${MAICHAT_MEDIA_CODEC_ARCHIVES}
      psapi ole32 strmiids uuid oleaut32 shlwapi gdi32 vfw32 ws2_32 user32 bcrypt)
    add_library(maichat_ffmpeg_tools STATIC IMPORTED GLOBAL)
    set_target_properties(maichat_ffmpeg_tools PROPERTIES
      IMPORTED_LOCATION "${MAICHAT_FFMPEG_BUILD_DIR}/libmaifftools.lib")
    add_dependencies(maichat_ffmpeg_tools maichat_ffmpeg_build)
    foreach(library ${MAICHAT_FFMPEG_LIBRARIES})
      add_library(maichat_ffmpeg_${library} STATIC IMPORTED GLOBAL)
      set_target_properties(maichat_ffmpeg_${library} PROPERTIES
        IMPORTED_LOCATION "${MAICHAT_FFMPEG_BUILD_DIR}/lib${library}/${library}.lib")
      add_dependencies(maichat_ffmpeg_${library} maichat_ffmpeg_build)
    endforeach()
    add_library(maichat_image_filter STATIC ../MaiChatTools/MaiImageFilter.cpp)
    add_dependencies(maichat_image_filter maichat_ffmpeg_build)
    target_include_directories(maichat_image_filter PUBLIC ../MaiChatTools PRIVATE
      "${MAICHAT_FFMPEG_BUILD_DIR}/install/include"
      "${CMAKE_CURRENT_SOURCE_DIR}/../../MaiAgent/third_party/nlohmann")
    target_link_libraries(maichat_image_filter PUBLIC
      maichat_ffmpeg_avdevice maichat_ffmpeg_avfilter maichat_ffmpeg_avformat
      maichat_ffmpeg_avcodec maichat_ffmpeg_swresample maichat_ffmpeg_swscale
      maichat_ffmpeg_avutil ${MAICHAT_MEDIA_CODEC_ARCHIVES}
      psapi ole32 strmiids uuid oleaut32 shlwapi gdi32 vfw32 ws2_32 user32 bcrypt)
  endif()
endif()

# Desktop 人脸定位/人物分割使用仓库内同一份 OpenCV 4.14.0 源码。让 CMake
# 直接构建所需模块及其依赖，避免手工猜测 protobuf、图片编解码库的链接顺序。
if(WIN32 OR APPLE)
  option(MAICHAT_ENABLE_OPENCV "Build desktop vision with vendored OpenCV" ON)
  if(MAICHAT_ENABLE_OPENCV)
    set(_maichat_zlib_library_before_opencv "${ZLIB_LIBRARY}")
    set(_maichat_zlib_include_before_opencv "${ZLIB_INCLUDE_DIR}")
    set(_maichat_zlib_libraries_before_opencv "${ZLIB_LIBRARIES}")
    set(MAICHAT_OPENCV_SOURCE "${CMAKE_CURRENT_SOURCE_DIR}/../../MaiAgent/third_party/opencv")
    if(NOT EXISTS "${MAICHAT_OPENCV_SOURCE}/CMakeLists.txt")
      message(FATAL_ERROR "Vendored OpenCV 4.14.0 source is missing")
    endif()
    if(WIN32)
      set(BUILD_LIST "core,imgproc,imgcodecs,photo,dnn,objdetect" CACHE STRING "" FORCE)
    else()
      set(BUILD_LIST "core,imgproc,imgcodecs,photo" CACHE STRING "" FORCE)
    endif()
    set(BUILD_SHARED_LIBS OFF CACHE BOOL "" FORCE)
    set(BUILD_WITH_STATIC_CRT OFF CACHE BOOL "" FORCE)
    set(BUILD_TESTS OFF CACHE BOOL "" FORCE)
    set(BUILD_PERF_TESTS OFF CACHE BOOL "" FORCE)
    set(BUILD_EXAMPLES OFF CACHE BOOL "" FORCE)
    set(BUILD_opencv_apps OFF CACHE BOOL "" FORCE)
    set(BUILD_JAVA OFF CACHE BOOL "" FORCE)
    set(BUILD_opencv_python2 OFF CACHE BOOL "" FORCE)
    set(BUILD_opencv_python3 OFF CACHE BOOL "" FORCE)
    set(WITH_OPENCL OFF CACHE BOOL "" FORCE)
    set(WITH_IPP OFF CACHE BOOL "" FORCE)
    set(WITH_TBB OFF CACHE BOOL "" FORCE)
    set(WITH_FFMPEG OFF CACHE BOOL "" FORCE)
    set(WITH_MSMF OFF CACHE BOOL "" FORCE)
    set(WITH_QT OFF CACHE BOOL "" FORCE)
    set(BUILD_JPEG ON CACHE BOOL "" FORCE)
    set(BUILD_PNG ON CACHE BOOL "" FORCE)
    set(BUILD_ZLIB ON CACHE BOOL "" FORCE)
    set(WITH_TIFF OFF CACHE BOOL "" FORCE)
    set(WITH_WEBP OFF CACHE BOOL "" FORCE)
    set(WITH_OPENEXR OFF CACHE BOOL "" FORCE)
    set(OPENCV_DNN_OPENCL OFF CACHE BOOL "" FORCE)
    # OpenCV 自己的生成头不是 Qt 源文件；不能继承桌面工程的 AUTOMOC。
    set(_maichat_opencv_automoc ${CMAKE_AUTOMOC})
    set(_maichat_opencv_autouic ${CMAKE_AUTOUIC})
    set(_maichat_opencv_autorcc ${CMAKE_AUTORCC})
    set(CMAKE_AUTOMOC OFF)
    set(CMAKE_AUTOUIC OFF)
    set(CMAKE_AUTORCC OFF)
    add_subdirectory("${MAICHAT_OPENCV_SOURCE}"
      "${CMAKE_CURRENT_BINARY_DIR}/opencv" EXCLUDE_FROM_ALL)
    # OpenCV 的内置 zlib 会覆写顶层 ZLIB_* 缓存变量；MaiChat 原有 Qt zlib
    # 依赖仍须指向最初的库，否则已有桌面测试会在链接时去找 zlib.obj。
    set(ZLIB_LIBRARY "${_maichat_zlib_library_before_opencv}" CACHE FILEPATH "" FORCE)
    set(ZLIB_INCLUDE_DIR "${_maichat_zlib_include_before_opencv}" CACHE PATH "" FORCE)
    set(ZLIB_LIBRARIES "${_maichat_zlib_libraries_before_opencv}")
    set(CMAKE_AUTOMOC ${_maichat_opencv_automoc})
    set(CMAKE_AUTOUIC ${_maichat_opencv_autouic})
    set(CMAKE_AUTORCC ${_maichat_opencv_autorcc})
    add_library(maichat_opencv INTERFACE)
    target_include_directories(maichat_opencv INTERFACE
      "${CMAKE_CURRENT_BINARY_DIR}"
      "${MAICHAT_OPENCV_SOURCE}/modules/core/include"
      "${MAICHAT_OPENCV_SOURCE}/modules/imgproc/include"
      "${MAICHAT_OPENCV_SOURCE}/modules/imgcodecs/include")
    if(WIN32)
      target_include_directories(maichat_opencv INTERFACE
        "${MAICHAT_OPENCV_SOURCE}/modules/imgcodecs/include"
        "${MAICHAT_OPENCV_SOURCE}/modules/dnn/include"
        "${MAICHAT_OPENCV_SOURCE}/modules/objdetect/include")
      target_link_libraries(maichat_opencv INTERFACE
        opencv_objdetect opencv_dnn opencv_imgcodecs)
      add_library(maichat_image_vision STATIC src/MaiChatTools/MaiImageVision.cpp)
      target_include_directories(maichat_image_vision PUBLIC src/MaiChatTools)
      target_link_libraries(maichat_image_vision PUBLIC maichat_opencv)
      set(MAICHAT_FACE_MODEL
        "${CMAKE_CURRENT_SOURCE_DIR}/../MobileAgentAdapter/models/face_detection_yunet_2023mar.onnx")
      set(MAICHAT_PERSON_MODEL
        "${CMAKE_CURRENT_SOURCE_DIR}/../MobileAgentAdapter/models/human_segmentation_pphumanseg_2023mar.onnx")
    else()
      target_link_libraries(maichat_opencv INTERFACE opencv_imgcodecs)
    endif()
  endif()
endif()

# OCR 普通核心只依赖已有 ORT C API 和 OpenCV 几何，不借用 Qt 或模型工具协议。
if(MAICHAT_ENABLE_OPENCV)
  add_library(maichat_ocr STATIC ../Media/MaiOcr.cpp)
  target_include_directories(maichat_ocr PUBLIC ../Media PRIVATE
    ../../MaiAgent/third_party/onnxruntime/include/onnxruntime/core/session)
  target_include_directories(maichat_ocr PRIVATE
    "${CMAKE_CURRENT_BINARY_DIR}"
    "${MAICHAT_OPENCV_SOURCE}/modules/core/include"
    "${MAICHAT_OPENCV_SOURCE}/modules/imgproc/include"
    "${CMAKE_CURRENT_BINARY_DIR}/opencv")
  target_link_libraries(maichat_ocr PUBLIC maiagent opencv_core opencv_imgproc)
  if(WIN32)
    add_executable(mai_ocr_test ../Media/tests/MaiOcrTest.cpp)
    target_include_directories(mai_ocr_test PRIVATE
      "${CMAKE_CURRENT_BINARY_DIR}"
      "${MAICHAT_OPENCV_SOURCE}/modules/core/include"
      "${MAICHAT_OPENCV_SOURCE}/modules/imgproc/include"
      "${CMAKE_CURRENT_BINARY_DIR}/opencv")
    target_link_libraries(mai_ocr_test PRIVATE maichat_ocr gdi32 user32)
    add_test(NAME mai_ocr_test COMMAND mai_ocr_test
      "${CMAKE_CURRENT_SOURCE_DIR}/../../MaiAgent/build/vendor/onnxruntime-windows-x64/onnxruntime.dll"
      "${CMAKE_CURRENT_SOURCE_DIR}/../Media/data/ocr")
  endif()
endif()

# 人像核心和 ORT/四个感知模型与 RVM、FFmpeg 独立启用和打包。
option(MAICHAT_ENABLE_PORTRAIT "Build local desktop portrait service" ${MAICHAT_ENABLE_OPENCV})
if(MAICHAT_ENABLE_PORTRAIT)
  if(NOT MAICHAT_ENABLE_OPENCV OR NOT (WIN32 OR APPLE))
    message(FATAL_ERROR "Desktop portrait requires vendored OpenCV on Windows or macOS")
  endif()
  add_subdirectory(../Portrait maichat_portrait)
endif()

# MaiAgent 已编译仓库唯一一份 md4c；消息 Markdown 和 PDF 工具共用它。

# Markdown 的解析 + 排版 + 绘制。**两端共用这一套**（agent 和 IM）。
#
# 单独成库是被依赖方向逼出来的：绘制要 Qt6::Widgets，而 remote_im_core 是
# Core 的，给它加 Widgets 会把一批无头测试也拖进去要 QApplication。
# 反过来它又不能放进 remote_im_desktop_ui——maichat_agent 在那一层下面，也要用。
# 所以放在最底下，谁都能依赖，它谁也不依赖。
# The notification policy and widget renderer share the same parser. Keeping
# the document in a Core-only target avoids a GUI dependency for headless IM.
add_library(maichat_markdown_document STATIC
  ../Presentation/Markdown/MaiMarkdown.c
  src/markdown/MarkdownDocument.h
  src/markdown/MarkdownDocument.cpp
  src/markdown/PreviewText.h
)
target_include_directories(maichat_markdown_document PUBLIC src PRIVATE ../Presentation/Markdown)
target_link_libraries(maichat_markdown_document PUBLIC Qt6::Core PRIVATE mai_md4c)

add_library(maichat_markdown
  src/markdown/MarkdownTheme.h
  src/markdown/MarkdownTheme.cpp
  src/markdown/MarkdownLayout.h
  src/markdown/MarkdownLayout.cpp
  src/markdown/MarkdownLayoutCache.h
  src/markdown/MarkdownLayoutCache.cpp
  src/markdown/MarkdownView.h
  src/markdown/MarkdownView.cpp
  src/markdown/MarkdownLabel.h
  src/markdown/MarkdownLabel.cpp
)
target_include_directories(maichat_markdown PUBLIC src PRIVATE ../Presentation/Markdown)
target_link_libraries(maichat_markdown PUBLIC maichat_markdown_document Qt6::Gui Qt6::Widgets)

include(cmake/MaiPresentationFoundation.cmake)

add_library(maichat_pdf_preview STATIC
  src/ui/PdfPreviewDialog.h
  src/ui/PdfPreviewDialog.cpp)
target_include_directories(maichat_pdf_preview PUBLIC src)
target_link_libraries(maichat_pdf_preview PUBLIC Qt6::Widgets PRIVATE maichat_ui_foundation)
if(APPLE)
  enable_language(OBJCXX)
  target_sources(maichat_pdf_preview PRIVATE src/ui/PdfPreviewMac.mm)
  target_compile_definitions(maichat_pdf_preview PRIVATE MAICHAT_PDF_MAC_NATIVE=1)
  target_compile_options(maichat_pdf_preview PRIVATE
    $<$<COMPILE_LANGUAGE:OBJCXX>:-fobjc-arc>)
  target_link_libraries(maichat_pdf_preview PRIVATE "-framework Cocoa" "-framework PDFKit")
elseif(WIN32)
  find_package(Qt6 REQUIRED COMPONENTS Concurrent)
  target_sources(maichat_pdf_preview PRIVATE src/ui/PdfPreviewWindows.cpp)
  target_compile_definitions(maichat_pdf_preview PRIVATE MAICHAT_PDF_WINDOWS_NATIVE=1)
  target_link_libraries(maichat_pdf_preview PRIVATE
    Qt6::Concurrent windowsapp maichat_image_presentation)
endif()

add_library(maichat_agent_document_thumbnail STATIC
  src/agent/AgentDocumentThumbnail.h src/agent/AgentDocumentThumbnail.cpp
  src/agent/AgentDocumentThumbnailView.h src/agent/AgentDocumentThumbnailView.cpp)
target_include_directories(maichat_agent_document_thumbnail PUBLIC src)
target_link_libraries(maichat_agent_document_thumbnail PUBLIC
  Qt6::Widgets Qt6::Concurrent maichat_markdown maichat_pdf_preview)
if(APPLE)
  target_sources(maichat_agent_document_thumbnail PRIVATE src/agent/AgentDocumentThumbnailMac.cpp)
  target_link_libraries(maichat_agent_document_thumbnail PRIVATE "-framework CoreGraphics")
endif()

add_subdirectory(../Network "${CMAKE_CURRENT_BINARY_DIR}/maichat_network" EXCLUDE_FROM_ALL)
# 三端只共享路由控制与因果凭据；文件准备、SDK 派发和 UI 仍由各平台适配。
add_subdirectory(../SessionIM "${CMAKE_CURRENT_BINARY_DIR}/maichat_session_im" EXCLUDE_FROM_ALL)
add_subdirectory(../History "${CMAKE_CURRENT_BINARY_DIR}/maichat_im_history" EXCLUDE_FROM_ALL)

add_library(remote_im_core
  src/model/RemoteIMContact.h
  src/model/RemoteIMMessage.h
  src/model/RemoteIMVideoPayload.h
  src/model/ChatState.h
  src/model/ChatState.cpp
  src/model/ContactGroups.h
  src/model/ContactGroups.cpp
  src/model/MessageNotification.h
  src/model/MessageNotification.cpp
  src/model/MessageQuote.h
  src/model/MessageQuote.cpp
  src/model/MessageSearch.h
  src/model/MessageSearch.cpp
  src/model/PinyinInitials.cpp
  src/diagnostics/RemoteDiagnosticsEvidence.h
  src/diagnostics/RemoteDiagnosticsEvidence.cpp
  src/diagnostics/RemoteDiagnosticsProtocol.h
  src/diagnostics/RemoteDiagnosticsProtocol.cpp
  src/markdown/MarkdownRenderer.h
  src/markdown/PreviewText.h
  src/markdown/MarkdownRenderer.cpp
  src/im/RemoteIMClient.h
  src/im/RemoteIMCredentialDefaults.h
  src/im/TimSdkApi.h
  src/im/DynamicTimSdkApi.h
  src/im/DynamicTimSdkApi.cpp
  src/im/TimSdkRemoteIMClient.h
  src/im/TimSdkRemoteIMClient.cpp
  src/im/DesktopCurlAttachmentDownload.h
  src/im/DesktopCurlAttachmentDownload.cpp
  src/auth/AuthCertificates.qrc
  src/im/VideoFileMetadata.h
  src/im/VideoFileMetadata.cpp
  src/im/FakeRemoteIMClient.h
  src/im/FakeRemoteIMClient.cpp
  src/storage/LocalMessageDatabase.h
  src/storage/LocalMessageDatabase.cpp
  src/storage/LocalSettingsStore.h
  src/storage/LocalSettingsStore.cpp
  src/storage/RemoteIMMediaStore.h
  src/storage/RemoteIMMediaStore.cpp
  src/logging/AppLog.h
  src/logging/AppLog.cpp
  src/remote/CaptureGeometry.h
  src/remote/CaptureGeometry.cpp
  src/remote/RemoteDesktopSignal.h
  src/remote/RemoteDesktopSignal.cpp
  src/remote/RemoteInputProtocol.h
  src/remote/RemoteInputProtocol.cpp
  src/remote/RemoteKeyMapping.h
  src/remote/RemoteKeyMapping.cpp
  src/remote/RemoteInputInjector.h
  src/remote/RemoteInputInjector.cpp
  src/remote/RemoteInputSink.cpp
  src/remote/RemoteInputSender.h
  src/remote/RemoteInputSender.cpp
  src/remote/DisplaySleepBlocker.h
  src/remote/DisplaySleepBlocker.cpp
  src/remote/SecureDesktopMonitor.h
  src/remote/SecureDesktopMonitor.cpp
  src/remote/RemoteDesktopAuth.h
  src/remote/RemoteDesktopAuth.cpp
  src/remote/RemoteDesktopSession.h
  src/remote/RemoteDesktopSession.cpp
  src/remote/RemoteDesktopSettings.h
  src/remote/RemoteDesktopSettings.cpp
  src/remote/RemoteDesktopController.h
  src/remote/RemoteDesktopController.cpp
  src/remote/WebRtcEngine.h
  src/remote/WebRtcEngine.cpp
)
target_include_directories(remote_im_core PUBLIC src)
target_link_libraries(remote_im_core PUBLIC Qt6::Core ZLIB::ZLIB
  mai_curl_download
  PRIVATE maichat_markdown_document mai_md4c Qt6::Concurrent CURL::libcurl maichat_performance_metrics)
if(APPLE)
  target_link_libraries(remote_im_core PRIVATE
    "-framework ApplicationServices"
    "-framework IOKit")
endif()
if(TARGET maichat_verify_webrtc)
  # Report the exact same pin that was verified before linking on both desktops.
  target_compile_definitions(remote_im_core PRIVATE MAICHAT_WEBRTC_SOURCE_REVISION="${_rtc_revision}")
endif()
if(COMMAND maichat_enable_windows_webrtc)
  maichat_enable_windows_webrtc(remote_im_core)
  target_compile_definitions(remote_im_core PUBLIC MAICHAT_REMOTE_WEBRTC=1)
elseif(APPLE AND MAICHAT_ENABLE_REMOTE_DESKTOP)
  add_dependencies(remote_im_core maichat_verify_webrtc)
  target_sources(remote_im_core PRIVATE ../RemoteDesktop/MCRemotePeer.m src/remote/WebRtcEngineMac.mm)
  set_source_files_properties(../RemoteDesktop/MCRemotePeer.m src/remote/WebRtcEngineMac.mm
    PROPERTIES COMPILE_OPTIONS "-fobjc-arc")
  target_link_libraries(remote_im_core PRIVATE "${MAICHAT_WEBRTC}" "-framework ScreenCaptureKit"
      "-framework CoreMedia" "-framework CoreVideo" "-framework AppKit")
  target_compile_definitions(remote_im_core PUBLIC MAICHAT_REMOTE_WEBRTC=1)
endif()

if(WIN32)
  add_library(maichat_desktop_service_route STATIC
    src/network/DesktopServiceRoute.h
    src/network/DesktopServiceRoute.cpp)
  target_include_directories(maichat_desktop_service_route PUBLIC src)
  target_link_libraries(maichat_desktop_service_route PUBLIC Qt6::Core)
endif()

include(cmake/MaiImageComponents.cmake)
include(cmake/MaiConversationPresentation.cmake)
# The on-device text capsule uses the existing SQLite build, independent of Codex.
target_link_libraries(maichat_conversation_presentation PRIVATE mai_sqlite)

add_library(remote_im_desktop_app
  src/auth/DesktopAuthClient.h
  src/voice/DesktopSpeech.cpp
  src/auth/DesktopAuthClient.cpp
  src/auth/DesktopCurlAuthTransport.h
  src/auth/DesktopCurlAuthTransport.cpp
  src/auth/SecureRefreshTokenStore.h
  src/auth/SecureRefreshTokenStore.cpp
  src/diagnostics/RemoteDiagnosticsController.h
  src/diagnostics/RemoteDiagnosticsController.cpp
  src/app/RemoteIMApplication.h
  src/app/RemoteIMApplication.cpp
  src/MaiChatTools/MaiChatHostTools.h
  src/MaiChatTools/MaiChatHostTools.cpp
  ../MaiChatTools/MaiChangePasswordTool.h
  ../MaiChatTools/MaiChangePasswordTool.cpp
  ../MaiChatTools/MaiAccountTools.h
  ../MaiChatTools/MaiAccountTools.cpp
  src/app/VideoCoverImage.h
  src/app/VideoCoverImage.cpp
)
target_include_directories(remote_im_desktop_app PUBLIC src PRIVATE ../MaiChatTools
  ../../MaiAgent/third_party/nlohmann)
# Qt6::Gui：视频封面要用 QImage/QPainter 画（并在 Windows 上把系统缩略图的 HBITMAP
# 转成 QImage）。remote_im_core 保持无 GUI 依赖，封面这层留在应用层。
target_link_libraries(remote_im_desktop_app PUBLIC remote_im_core Qt6::Gui maiagent mai_session_im mai_im_history
  PRIVATE Qt6::Concurrent CURL::libcurl mai_avatar_client maichat_image_presentation)
if(WIN32)
  # IShellItemImageFactory（资源管理器的缩略图提供程序）取视频首帧。
  target_link_libraries(remote_im_desktop_app PRIVATE shell32 ole32 Advapi32
    maichat_desktop_service_route)
elseif(APPLE)
  target_link_libraries(remote_im_desktop_app PRIVATE
    "-framework Security" "-framework CoreFoundation")
endif()

# The optional external client depends only on the shared display contract,
# QtCore and our existing WebSocket codec. It never hosts an embedded engine.
add_library(maichat_host_connector STATIC
  src/connector/HostCodexTransport.cpp
  src/connector/HostCodexTransport.h
  src/connector/HostCodexSource.h
  src/connector/HostCodexSource.cpp
  src/connector/HostCodexCommands.cpp
)
target_include_directories(maichat_host_connector PUBLIC src PRIVATE ../../MaiAgent/third_party/websocketpp)
target_compile_definitions(maichat_host_connector PRIVATE _WEBSOCKETPP_CPP11_STRICT_ NOMINMAX)
target_link_libraries(maichat_host_connector PUBLIC Qt6::Core maichat_conversation_protocol PRIVATE mai_sqlite Qt6::Concurrent)
if(WIN32)
  target_link_libraries(maichat_host_connector PRIVATE ws2_32)
endif()

add_subdirectory(../MaiIM maiim-sdk)
target_link_libraries(remote_im_desktop_app PRIVATE MaiIM::MaiIM)
add_library(remote_im_desktop_ui
  resources/resources.qrc
  src/app/DesktopPasswordChangeRequests.h
  src/app/DesktopPasswordChangeRequests.cpp
  src/ui/PasswordChangeDialog.h
  src/ui/PasswordChangeDialog.cpp
  src/ui/RemoteDiagnosticsDialog.h
  src/ui/RemoteDiagnosticsDialog.cpp
  src/ui/BroadcastDialog.h
  src/ui/BroadcastDialog.cpp
  src/ui/AddContactDialog.h
  src/ui/AddContactDialog.cpp
  src/ui/FriendQrDecoder.h
  src/ui/FriendQrDecoder.cpp
  src/ui/LoginDialog.h
  src/ui/LoginDialog.cpp
  src/ui/MainWindow.h
  src/app/StudioSessions.cpp
  ../SessionIM/MaiStudioConversation.cpp
  src/app/StudioMaiIM.cpp
  src/app/StudioSessions.h
  src/ui/MainWindow.cpp
  src/ui/DesktopStorageDialog.cpp
  src/ui/DesktopStorageDialog.h
  src/ui/FriendSessionsDialog.cpp
  src/ui/FriendSessionsDialog.h
  src/connector/HostCodexPage.h
  src/connector/HostCodexPage.cpp
  src/connector/AntigravityInstall.cpp
  src/connector/AntigravitySession.cpp
  src/connector/AntigravityPanel.cpp
  src/connector/ConnectorTools.cpp
  src/connector/ConnectorTaskResult.h
  src/connector/ConnectorTools.h
  src/connector/ConnectorMcp.cpp
  src/connector/ConnectorMcp.h
  src/connector/HostCodexTools.cpp
  src/connector/HostCodexTools.h
  src/MaiChatTools/DesktopRemoteSessionTools.h
  src/MaiChatTools/DesktopRemoteSessionTools.cpp
  src/MaiChatTools/DesktopCloudDriveTools.h
  src/MaiChatTools/DesktopCloudDriveTools.cpp
  ../MaiChatTools/MaiCloudDriveTools.h
  ../MaiChatTools/MaiCloudDriveTools.cpp
  src/ui/FilePreviewDialog.h
  src/ui/FilePreviewDialog.cpp
  src/ui/ImagePreviewDialog.h
  src/ui/ImagePreviewDialog.cpp
  src/ui/VideoCircleDialog.h
  src/ui/VideoCircleDialog.cpp
  src/ui/CloudDriveDialog.h
  src/ui/CloudDriveDialog.cpp
  src/ui/DesktopCloudDriveThumbnail.h
  src/ui/DesktopCloudDriveThumbnail.cpp
  src/ui/DesktopCameraDialog.h
  src/ui/DesktopCameraDialog.cpp
  src/ui/DesktopMusicPlayerDialog.h
  src/ui/DesktopMusicPlayerDialog.cpp
  src/ui/RemoteDesktopConsentDialog.h
  src/ui/RemoteDesktopDeviceDialog.cpp
  src/ui/RemoteDesktopDeviceDialog.h
  src/ui/RemoteDesktopConsentDialog.cpp
  src/ui/SharingIndicatorBar.h
  src/ui/SharingIndicatorBar.cpp
  src/ui/RemoteDesktopViewPanel.h
  src/ui/RemoteDesktopViewPanel.cpp
  src/ui/RemoteDesktopSessionCard.h
  src/ui/RemoteDesktopSessionCard.cpp
  src/ui/RemoteInputCapture.h
  src/ui/RemoteInputCapture.cpp
)
set(MAICHAT_QUIRC_DIR "${CMAKE_CURRENT_SOURCE_DIR}/third_party/quirc")
target_sources(remote_im_desktop_ui PRIVATE
  "${MAICHAT_QUIRC_DIR}/identify.c"
  "${MAICHAT_QUIRC_DIR}/quirc.c"
  "${MAICHAT_QUIRC_DIR}/decode.c"
  "${MAICHAT_QUIRC_DIR}/version_db.c")
target_include_directories(remote_im_desktop_ui PRIVATE "${MAICHAT_QUIRC_DIR}"
  ../MaiChatTools ../../MaiAgent/third_party/nlohmann)
# Speech recording is opt-in. Capture is platform-specific; both products
# use the same PCM contract, AAC muxer and composer state machine.
target_sources(remote_im_desktop_ui PRIVATE
  src/platform/DesktopMicrophone.h src/voice/DesktopVoiceAudio.cpp
  src/voice/DesktopVoiceInput.cpp src/voice/DesktopVoiceInput.h)
if(APPLE)
  target_sources(remote_im_desktop_ui PRIVATE src/platform/DesktopMicrophoneMac.mm)
  set_source_files_properties(src/platform/DesktopMicrophoneMac.mm PROPERTIES COMPILE_OPTIONS "-fobjc-arc")
  target_link_libraries(remote_im_desktop_ui PRIVATE "-framework AVFoundation" "-framework CoreMedia")
elseif(WIN32)
  target_sources(remote_im_desktop_ui PRIVATE src/platform/DesktopMicrophoneWin.cpp)
  target_link_libraries(remote_im_desktop_ui PRIVATE ole32)
endif()

target_include_directories(remote_im_desktop_ui PUBLIC src)
target_link_libraries(remote_im_desktop_ui PUBLIC remote_im_desktop_app remote_im_core
  maichat_conversation_protocol
  maichat_agent maichat_conversation_presentation Qt6::Widgets Qt6::Svg
  maichat_pdf_preview)
target_link_libraries(remote_im_desktop_ui PRIVATE MaiIM::MaiIM Qt6::Concurrent CURL::libcurl maichat_host_connector)
# Existing bundled HTTP implementation, scoped to the desktop CLI adapter.
target_include_directories(remote_im_desktop_ui PRIVATE ../../MaiAgent/third_party/httplib)
# The local Antigravity journal uses the same SQLite target as the Codex connector.
target_link_libraries(remote_im_desktop_ui PRIVATE maichat_image_presentation mai_sqlite)
target_link_libraries(remote_im_desktop_ui PRIVATE mai_video_circle_client
  mai_cloud_drive_client mai_curl_download mai_cloud_vod)
if(APPLE AND TARGET maiagent_embedded_fftools)
  target_sources(remote_im_desktop_ui PRIVATE
    ../Media/MaiVideoCircleMark.cpp)
  target_include_directories(remote_im_desktop_ui PUBLIC ../Media)
  target_include_directories(remote_im_desktop_ui PRIVATE
    "${CMAKE_CURRENT_BINARY_DIR}/maiagent/Graphics/ffmpeg-runtime/install/include"
    ../../MaiAgent/include ../../MaiAgent/third_party/ffmpeg/fftools)
  target_link_libraries(remote_im_desktop_ui PRIVATE maiagent_embedded_fftools)
  target_compile_definitions(remote_im_desktop_ui PRIVATE MAICHAT_FFMPEG_IMAGE_DECODE=1)
  target_compile_definitions(remote_im_desktop_ui PRIVATE MAICHAT_VIDEO_CIRCLE_MARK_AVAILABLE=1)
endif()
if(WIN32 AND TARGET maichat_ffmpeg_tools)
  target_sources(remote_im_desktop_ui PRIVATE
    ../Media/MaiVideoCircleMark.cpp)
  target_include_directories(remote_im_desktop_ui PUBLIC ../Media)
  target_include_directories(remote_im_desktop_ui PRIVATE
    "${MAICHAT_FFMPEG_BUILD_DIR}/install/include"
    ../../MaiAgent/include ../../MaiAgent/third_party/ffmpeg/fftools)
  target_link_libraries(remote_im_desktop_ui PRIVATE
    maichat_ffmpeg_tools maichat_ffmpeg_avfilter
    maichat_ffmpeg_avformat maichat_ffmpeg_avcodec
    maichat_ffmpeg_swscale maichat_ffmpeg_avutil)
  target_compile_definitions(remote_im_desktop_ui PRIVATE MAICHAT_VIDEO_CIRCLE_MARK_AVAILABLE=1)
  target_compile_definitions(remote_im_desktop_ui PRIVATE MAICHAT_FFMPEG_IMAGE_DECODE=1)
endif()

if(TARGET maichat_image_codec)
  add_executable(MaiImageDecodeTest tests/MaiImageDecodeTest.cpp)
  target_link_libraries(MaiImageDecodeTest PRIVATE maichat_image_codec Qt6::Gui)
  add_test(NAME MaiImageDecodeTest COMMAND MaiImageDecodeTest)
  add_executable(MaiRasterImageTest tests/MaiRasterImageTest.cpp)
  target_include_directories(MaiRasterImageTest PRIVATE "${_maichat_image_ffmpeg_include_dir}")
  target_compile_definitions(MaiRasterImageTest PRIVATE
    MAI_RASTER_FIXTURE_DIR="${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures/raster")
  target_link_libraries(MaiRasterImageTest PRIVATE maichat_image_codec Qt6::Gui Qt6::Test)
  add_test(NAME MaiRasterImageTest COMMAND MaiRasterImageTest
    -o "${CMAKE_CURRENT_BINARY_DIR}/raster-image-qtest.txt,txt")
endif()
if(APPLE AND TARGET maiagent_embedded_fftools)
  add_executable(MaiVideoCircleMarkTest tests/MaiVideoCircleMarkTest.cpp)
  target_link_libraries(MaiVideoCircleMarkTest PRIVATE remote_im_desktop_ui Qt6::Core)
  add_test(NAME MaiVideoCircleMarkTest COMMAND MaiVideoCircleMarkTest
    "${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures/video-lifecycle.mp4"
    "${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures/video-circle-61s.mp4")
endif()
if(TARGET maiagent_obs_metal OR TARGET maiagent_obs_d3d11)
  target_link_libraries(remote_im_desktop_ui PRIVATE maiagent_graphics)
  target_sources(remote_im_desktop_ui PRIVATE
    ../Media/MaiGraphicsPresenter.cpp ../Media/MaiVideoPlayback.cpp
    ../Media/MaiVideoColorParameters.cpp)
  target_include_directories(remote_im_desktop_ui PUBLIC ../Media)
  target_compile_definitions(remote_im_desktop_ui PRIVATE MAICHAT_HAS_GRAPHICS=1)
  if(APPLE)
    target_sources(remote_im_desktop_ui PRIVATE src/ui/MaiGraphicsMacLayer.mm
      src/ui/MaiMacVideoPlayback.mm)
    target_link_libraries(remote_im_desktop_ui PRIVATE
      "-framework AppKit" "-framework QuartzCore" "-framework AVFoundation")
  endif()
endif()

# Qt finalization imports the macOS static camera permission plugin from Info.plist.
qt6_add_executable(maichat
  src/main.cpp
  src/platform/DesktopRemoteIMClientFactory.h
  src/platform/DesktopRemoteIMClientFactory.cpp
  src/platform/UnsupportedRemoteIMClient.h
  src/platform/UnsupportedRemoteIMClient.cpp
  src/platform/MacRemoteIMClient.h
  src/platform/MacRemoteIMClient.cpp
  src/platform/WindowsRemoteIMClient.h
  src/platform/WindowsRemoteIMClient.cpp
)
# 版本号带进运行时：日志第一行就得答出"用户跑的到底是哪个包"，
# 这个问题每次排障都要问一遍。
target_compile_definitions(maichat PRIVATE MAICHAT_VERSION="${PROJECT_VERSION}")
include(cmake/MaiCodexNative.cmake)
include(cmake/MaiCodexConnectorWindows.cmake)
include(cmake/MaiCodexConnectorMac.cmake)
if(MAICHAT_LOCAL_PREVIEW)
  target_compile_definitions(maichat PRIVATE MAICHAT_LOCAL_PREVIEW=1)
endif()
if(WIN32)
  add_custom_command(TARGET maichat POST_BUILD
    COMMAND ${CMAKE_COMMAND} -E make_directory
      "$<TARGET_FILE_DIR:maichat>/ThirdPartyLicenses"
    COMMAND ${CMAKE_COMMAND} -E copy_if_different
      "${CMAKE_CURRENT_SOURCE_DIR}/third_party/quirc/LICENSE"
      "$<TARGET_FILE_DIR:maichat>/ThirdPartyLicenses/QUIRC_LICENSE"
    COMMAND ${CMAKE_COMMAND} -E copy_if_different
      "${CMAKE_CURRENT_SOURCE_DIR}/../../MaiAgent/third_party/qpdf/LICENSE.txt"
      "$<TARGET_FILE_DIR:maichat>/ThirdPartyLicenses/QPDF_LICENSE.txt"
    COMMAND ${CMAKE_COMMAND} -E copy_if_different
      "${CMAKE_CURRENT_SOURCE_DIR}/../../MaiAgent/third_party/qpdf/NOTICE.md"
      "$<TARGET_FILE_DIR:maichat>/ThirdPartyLicenses/QPDF_NOTICE.md"
    # 移植的 shell 启动脚本随产品保留上游 Apache 许可及相关声明，无新增运行库。
    COMMAND ${CMAKE_COMMAND} -E copy_if_different
      "${CMAKE_CURRENT_SOURCE_DIR}/../../MaiAgent/third_party/codex-shell/LICENSE"
      "$<TARGET_FILE_DIR:maichat>/ThirdPartyLicenses/CODEX_SHELL_LICENSE.txt"
    COMMAND ${CMAKE_COMMAND} -E copy_if_different
      "${CMAKE_CURRENT_SOURCE_DIR}/../../MaiAgent/third_party/codex-shell/NOTICE"
      "$<TARGET_FILE_DIR:maichat>/ThirdPartyLicenses/CODEX_SHELL_NOTICE.txt")
elseif(APPLE)
  add_custom_command(TARGET maichat POST_BUILD
    COMMAND ${CMAKE_COMMAND} -E make_directory
      "$<TARGET_BUNDLE_DIR:maichat>/Contents/Resources/ThirdPartyLicenses"
    COMMAND ${CMAKE_COMMAND} -E copy_if_different
      "${CMAKE_CURRENT_SOURCE_DIR}/third_party/quirc/LICENSE"
      "$<TARGET_BUNDLE_DIR:maichat>/Contents/Resources/ThirdPartyLicenses/QUIRC_LICENSE"
    COMMAND ${CMAKE_COMMAND} -E copy_if_different
      "${CMAKE_CURRENT_SOURCE_DIR}/../../MaiAgent/third_party/qpdf/LICENSE.txt"
      "$<TARGET_BUNDLE_DIR:maichat>/Contents/Resources/ThirdPartyLicenses/QPDF_LICENSE.txt"
    COMMAND ${CMAKE_COMMAND} -E copy_if_different
      "${CMAKE_CURRENT_SOURCE_DIR}/../../MaiAgent/third_party/qpdf/NOTICE.md"
      "$<TARGET_BUNDLE_DIR:maichat>/Contents/Resources/ThirdPartyLicenses/QPDF_NOTICE.md"
    COMMAND ${CMAKE_COMMAND} -E copy_if_different
      "${CMAKE_CURRENT_SOURCE_DIR}/../../MaiAgent/third_party/codex-shell/LICENSE"
      "$<TARGET_BUNDLE_DIR:maichat>/Contents/Resources/ThirdPartyLicenses/CODEX_SHELL_LICENSE.txt"
    COMMAND ${CMAKE_COMMAND} -E copy_if_different
      "${CMAKE_CURRENT_SOURCE_DIR}/../../MaiAgent/third_party/codex-shell/NOTICE"
      "$<TARGET_BUNDLE_DIR:maichat>/Contents/Resources/ThirdPartyLicenses/CODEX_SHELL_NOTICE.txt"
    # 静态链接的 QUIC 与 HTTP/3 库要求随产品保留各自的 MIT 许可。
    COMMAND ${CMAKE_COMMAND} -E copy_if_different
      "${CMAKE_CURRENT_SOURCE_DIR}/../../MaiAgent/third_party/ngtcp2/COPYING"
      "$<TARGET_BUNDLE_DIR:maichat>/Contents/Resources/ThirdPartyLicenses/NGTCP2_LICENSE.txt"
    COMMAND ${CMAKE_COMMAND} -E copy_if_different
      "${CMAKE_CURRENT_SOURCE_DIR}/../../MaiAgent/third_party/nghttp3/COPYING"
      "$<TARGET_BUNDLE_DIR:maichat>/Contents/Resources/ThirdPartyLicenses/NGHTTP3_LICENSE.txt"
    COMMAND ${CMAKE_COMMAND} -E copy_if_different
      "${CMAKE_CURRENT_SOURCE_DIR}/../../MaiAgent/third_party/curl-apple/COPYING"
      "$<TARGET_BUNDLE_DIR:maichat>/Contents/Resources/ThirdPartyLicenses/CURL_LICENSE.txt")
endif()
if(WIN32)
  # GUI 子系统（/SUBSYSTEM:WINDOWS）：不加时 exe 是控制台程序，双击启动会先弹一个
  # 黑色控制台窗口再出界面。Qt6::Core 会为 WIN32_EXECUTABLE 目标传递
  # Qt6::EntryPoint（WinMain → main 转发），main() 无需改动。
  set_target_properties(maichat PROPERTIES WIN32_EXECUTABLE TRUE)
  # 应用图标（任务栏/资源管理器/快捷方式）。
  enable_language(RC)
  # Explorer version metadata follows the same version as the installer.
  set_property(SOURCE resources/windows/app.rc APPEND PROPERTY COMPILE_DEFINITIONS
    "MAICHAT_RC_VERSION=${PROJECT_VERSION_MAJOR},${PROJECT_VERSION_MINOR},${PROJECT_VERSION_PATCH},0")
  target_sources(maichat PRIVATE resources/windows/app.rc)
  # Ninja 增量构建也要随 ICO 变化重编资源，避免安装器和主程序显示不同图标。
  set_property(SOURCE resources/windows/app.rc APPEND PROPERTY OBJECT_DEPENDS
    "${CMAKE_CURRENT_SOURCE_DIR}/resources/windows/AppIcon.ico")
  if(MAICHAT_ENABLE_FFMPEG AND MAICHAT_ENABLE_OPENCV)
    set(MAICHAT_RVM_MODEL
      "${CMAKE_CURRENT_SOURCE_DIR}/../../MaiAgent/models/rvm_mobilenetv3_fp32.onnx")
    set(MAICHAT_ORT_RUNTIME
      "${CMAKE_CURRENT_SOURCE_DIR}/../../MaiAgent/build/vendor/onnxruntime-windows-x64/onnxruntime.dll")
    set(MAICHAT_ORT_PROVIDER
      "${CMAKE_CURRENT_SOURCE_DIR}/../../MaiAgent/build/vendor/onnxruntime-windows-x64/onnxruntime_providers_shared.dll")
    if(EXISTS "${MAICHAT_RVM_MODEL}" AND EXISTS "${MAICHAT_ORT_RUNTIME}")
      set(MAICHAT_RVM_WINDOWS_ASSETS_AVAILABLE ON)
      add_custom_command(TARGET maichat POST_BUILD
        COMMAND ${CMAKE_COMMAND} -E make_directory
          "$<TARGET_FILE_DIR:maichat>/MaiAgentModels"
        COMMAND ${CMAKE_COMMAND} -E copy_if_different
          "${MAICHAT_RVM_MODEL}"
          "$<TARGET_FILE_DIR:maichat>/MaiAgentModels/rvm_mobilenetv3_fp32.onnx"
        COMMAND ${CMAKE_COMMAND} -E copy_if_different
          "${CMAKE_CURRENT_SOURCE_DIR}/../../MaiAgent/models/RVM_LICENSE"
          "$<TARGET_FILE_DIR:maichat>/MaiAgentModels/RVM_LICENSE"
        COMMAND ${CMAKE_COMMAND} -E copy_if_different
          "${CMAKE_CURRENT_SOURCE_DIR}/../../MaiAgent/third_party/onnxruntime/LICENSE"
          "$<TARGET_FILE_DIR:maichat>/MaiAgentModels/ONNXRUNTIME_LICENSE"
        COMMAND ${CMAKE_COMMAND} -E copy_if_different
          "${CMAKE_CURRENT_SOURCE_DIR}/../../MaiAgent/third_party/onnxruntime/ThirdPartyNotices.txt"
          "$<TARGET_FILE_DIR:maichat>/MaiAgentModels/ONNXRUNTIME_ThirdPartyNotices.txt"
        COMMAND ${CMAKE_COMMAND} -E copy_if_different
          "${MAICHAT_ORT_RUNTIME}"
          "$<TARGET_FILE_DIR:maichat>/onnxruntime.dll")
      # 共享 provider 库仅在所选后端产生它时打包；DirectML 构建可内置后端。
      if(EXISTS "${MAICHAT_ORT_PROVIDER}")
        add_custom_command(TARGET maichat POST_BUILD
          COMMAND ${CMAKE_COMMAND} -E copy_if_different
            "${MAICHAT_ORT_PROVIDER}"
            "$<TARGET_FILE_DIR:maichat>/onnxruntime_providers_shared.dll")
      endif()
    else()
      message(STATUS "Windows RVM assets are incomplete; cv_video_matting will be unavailable")
    endif()
  endif()
endif()
if(APPLE)
  if(MAICHAT_ENABLE_OPENCV AND TARGET maiagent_embedded_fftools AND
     CMAKE_SYSTEM_PROCESSOR STREQUAL "arm64")
    set(MAICHAT_RVM_MODEL
      "${CMAKE_CURRENT_SOURCE_DIR}/../../MaiAgent/models/rvm_mobilenetv3_fp32.onnx")
    set(MAICHAT_ORT_RUNTIME
      "${CMAKE_CURRENT_SOURCE_DIR}/../../MaiAgent/build/vendor/onnxruntime-macos/libonnxruntime.1.26.0.dylib")
    if(EXISTS "${MAICHAT_RVM_MODEL}" AND EXISTS "${MAICHAT_ORT_RUNTIME}")
      add_custom_command(TARGET maichat POST_BUILD
        COMMAND ${CMAKE_COMMAND} -E make_directory
                "$<TARGET_BUNDLE_DIR:maichat>/Contents/Resources/MaiAgentModels"
        COMMAND ${CMAKE_COMMAND} -E make_directory
                "$<TARGET_BUNDLE_DIR:maichat>/Contents/Frameworks"
        COMMAND ${CMAKE_COMMAND} -E copy_if_different
                "${MAICHAT_RVM_MODEL}"
                "$<TARGET_BUNDLE_DIR:maichat>/Contents/Resources/MaiAgentModels/rvm_mobilenetv3_fp32.onnx"
        COMMAND ${CMAKE_COMMAND} -E copy_if_different
                "${CMAKE_CURRENT_SOURCE_DIR}/../../MaiAgent/models/RVM_LICENSE"
                "$<TARGET_BUNDLE_DIR:maichat>/Contents/Resources/MaiAgentModels/RVM_LICENSE"
        COMMAND ${CMAKE_COMMAND} -E copy_if_different
                "${MAICHAT_ORT_RUNTIME}"
                "$<TARGET_BUNDLE_DIR:maichat>/Contents/Frameworks/libonnxruntime.1.26.0.dylib")
    endif()
  endif()
  set(APP_ICON_MACOS "${CMAKE_CURRENT_SOURCE_DIR}/resources/macos/AppIcon.icns")
  set_source_files_properties("${APP_ICON_MACOS}" PROPERTIES MACOSX_PACKAGE_LOCATION "Resources")
  target_sources(maichat PRIVATE "${APP_ICON_MACOS}")
  set_target_properties(maichat PROPERTIES
    MACOSX_BUNDLE TRUE
    # Keep the bundle path and executable stable across display-name changes.
    OUTPUT_NAME "MaiChat"
    MACOSX_BUNDLE_BUNDLE_NAME "麦作"
    MACOSX_BUNDLE_INFO_STRING "麦作 ${PROJECT_VERSION}"
    MACOSX_BUNDLE_GUI_IDENTIFIER "com.kongshang.maichat"
    MACOSX_BUNDLE_ICON_FILE "AppIcon.icns"
    MACOSX_BUNDLE_SHORT_VERSION_STRING "${PROJECT_VERSION}"
    MACOSX_BUNDLE_BUNDLE_VERSION "${PROJECT_VERSION}"
    MACOSX_BUNDLE_INFO_PLIST "${CMAKE_CURRENT_SOURCE_DIR}/resources/macos/Info.plist.in"
    # Development bundles find the source SDK; macdeployqt removes that SDK rpath
    # when assembling the self-contained distribution bundle.
    BUILD_WITH_INSTALL_RPATH FALSE
    BUILD_RPATH "@executable_path/../Frameworks;${MAICHAT_QT_PREFIX}/lib"
    INSTALL_RPATH "@executable_path/../Frameworks"
  )
  # Finder localizes a bundle only when its unlocalized display name
  # matches the filename. Use the final target property for preview builds too.
  foreach(locale IN ITEMS en zh-Hans)
    set(name_file "${CMAKE_CURRENT_BINARY_DIR}/macos/${locale}.lproj/InfoPlist.strings")
    file(GENERATE OUTPUT "${name_file}"
      CONTENT "\"CFBundleDisplayName\" = \"$<TARGET_PROPERTY:maichat,MACOSX_BUNDLE_BUNDLE_NAME>\";\n")
    set_source_files_properties("${name_file}" PROPERTIES
      GENERATED TRUE MACOSX_PACKAGE_LOCATION "Resources/${locale}.lproj")
    target_sources(maichat PRIVATE "${name_file}")
  endforeach()
  if(MAICHAT_WEBRTC)
    add_custom_command(TARGET maichat POST_BUILD
      COMMAND /usr/bin/ditto "${MAICHAT_WEBRTC}" "$<TARGET_BUNDLE_DIR:maichat>/Contents/Frameworks/WebRTC.framework"
      COMMAND ${CMAKE_COMMAND} -E copy_if_different "${MAICHAT_WEBRTC_SDK}/LICENSE.md"
              "$<TARGET_BUNDLE_DIR:maichat>/Contents/Resources/WebRTC-LICENSE"
      COMMENT "Embedding native WebRTC for remote desktop")
  endif()
  if(TARGET maiagent_obs_metal)
    target_link_libraries(maichat PRIVATE maiagent_graphics)
    add_dependencies(maichat maiagent_obs_metal)
    add_custom_command(TARGET maichat POST_BUILD
      COMMAND ${CMAKE_COMMAND} -E make_directory
              "$<TARGET_BUNDLE_DIR:maichat>/Contents/Frameworks"
      COMMAND ${CMAKE_COMMAND} -E copy_if_different
              "$<TARGET_FILE:maiagent_graphics>"
              "$<TARGET_BUNDLE_DIR:maichat>/Contents/Frameworks"
      COMMAND ${CMAKE_COMMAND} -E copy_if_different
              "$<TARGET_FILE:maiagent_obs_metal>"
              "$<TARGET_BUNDLE_DIR:maichat>/Contents/Frameworks"
      COMMAND ${CMAKE_COMMAND} -E copy_directory
              "${CMAKE_CURRENT_SOURCE_DIR}/../../MaiAgent/Graphics/data"
              "$<TARGET_BUNDLE_DIR:maichat>/Contents/Resources/MaiAgentGraphics"
      COMMAND ${CMAKE_COMMAND} -E copy_if_different
              "${CMAKE_CURRENT_SOURCE_DIR}/../Media/data/video_conversion.effect"
              "$<TARGET_BUNDLE_DIR:maichat>/Contents/Resources/MaiAgentGraphics/video_conversion.effect")
  endif()
endif()
target_link_libraries(maichat PRIVATE remote_im_desktop_ui remote_im_desktop_app remote_im_core maichat_agent Qt6::Widgets)
if(WIN32 AND MAICHAT_ENABLE_FFMPEG)
  target_link_libraries(maichat PRIVATE maichat_image_filter)
endif()
if(WIN32 AND MAICHAT_ENABLE_OPENCV)
  target_link_libraries(maichat PRIVATE maichat_image_vision)
endif()
if(WIN32)
  # SetCurrentProcessExplicitAppUserModelID：没有它系统通知会被静默丢弃。
  target_link_libraries(maichat PRIVATE shell32)
endif()
if(MAICHAT_USE_FAKE_CLIENT)
  target_compile_definitions(maichat PRIVATE MAICHAT_USE_FAKE_CLIENT=1)
endif()

# ---- agent 接入层 ----
add_library(maichat_shared_tool_service STATIC ../MaiChatTools/MaiSharedToolService.cpp)
set_target_properties(maichat_shared_tool_service PROPERTIES AUTOMOC OFF AUTOUIC OFF AUTORCC OFF)
target_include_directories(maichat_shared_tool_service PUBLIC ../MaiChatTools)
target_link_libraries(maichat_shared_tool_service PUBLIC maiagent)
# 只做一件事：把 MaiAgent 的事件搬到 Qt 主线程。界面代码不直接碰 MaiAgent 的事件总线。
add_library(maichat_agent
  src/agent/AgentController.h
  src/agent/AgentController.cpp
  src/agent/AgentContextUsagePresentation.h
  src/agent/AgentContextUsagePresentation.cpp
  src/agent/DesktopAgentStoragePreparation.h
  src/agent/DesktopAgentStoragePreparation.cpp
  src/agent/DesktopSessionDatabaseUseCheck.h
  src/agent/DesktopSessionDatabaseUseCheck.cpp
  src/agent/DesktopScreenCaptureControl.h
  src/agent/DesktopScreenCaptureControl.cpp
  src/agent/DesktopScreenCaptureBar.h
  src/agent/DesktopScreenCaptureBar.cpp
  ../MaiChatTools/MaiQrCode.h
  ../MaiChatTools/MaiQrCode.cpp
  ../MaiChatTools/MaiQuestionTranscript.h
  ../MaiChatTools/MaiQuestionTranscript.cpp
  ../MaiChatTools/MaiSessionSchedule.h
  ../MaiChatTools/MaiSessionSchedule.cpp
  ../MaiChatTools/MaiSessionScheduleTools.cpp
  ../MaiChatTools/MaiSessionTaskManagement.h
  ../MaiChatTools/MaiSessionTaskManagement.cpp
  ../MaiChatTools/MaiScheduleTime.cpp
  ../MaiChatTools/MaiCalendarTools.h
  ../MaiChatTools/MaiCalendarTools.cpp
  src/MaiChatTools/DesktopCalendarEvents.h
  src/MaiChatTools/DesktopCalendarEvents.cpp
  src/MaiChatTools/DesktopComputerPlatform.h
  src/MaiChatTools/DesktopComputerBackend.h
  src/MaiChatTools/DesktopComputerKeys.h
  src/MaiChatTools/DesktopComputerKeys.cpp
  src/MaiChatTools/DesktopComputerTools.h
  src/MaiChatTools/DesktopComputerTools.cpp
  src/MaiChatTools/DesktopComputerSkyTool.cpp
  src/MaiChatTools/DesktopComputerInputTool.cpp
  src/MaiChatTools/DesktopComputerInputOwnership.h
  src/MaiChatTools/DesktopComputerInputOwnership.cpp
  src/MaiChatTools/DesktopComputerInputTypes.h
  src/MaiChatTools/DesktopComputerInputSession.h
  src/MaiChatTools/DesktopComputerInputSession.cpp
  src/MaiChatTools/DesktopComputerInputProtocol.h
  src/MaiChatTools/DesktopComputerInputProtocol.cpp
  ../third_party/qrcodegen/qrcodegen.c
  src/agent/DesktopSessionSyncHost.h
  src/agent/DesktopSessionSyncHost.cpp
  src/agent/DesktopSessionAttachments.h
  src/agent/DesktopSessionAttachments.cpp
  src/agent/DesktopSessionSyncCoordinator.h
  src/agent/DesktopSessionSyncCoordinator.cpp
  src/agent/DesktopSessionSyncChannel.h
  src/agent/DesktopSessionSyncChannel.cpp
  src/agent/DesktopAccountModelClient.h
  src/agent/DesktopAccountModelClient.cpp
  src/agent/DesktopCodexBackend.cpp
  src/agent/DesktopCodexSessionTools.cpp
  src/agent/DesktopCodexBackend.h
  src/agent/DesktopCodexSyncHost.cpp
  src/agent/DesktopCodexSyncHost.h
  src/agent/DesktopCodexRuntime.cpp
  src/agent/DesktopMaiAgentConversationSource.cpp
  src/agent/DesktopMaiAgentConversationSource.h
  src/agent/DesktopCodexConversationSource.cpp
  src/agent/DesktopCodexConversationSource.h
  src/agent/DesktopCodexRuntime.h
  src/MaiChatTools/DesktopPdfRenderer.h
  src/MaiChatTools/DesktopPdfRenderer.cpp
  src/MaiChatTools/DesktopPdfPasswordPrompt.h
  src/MaiChatTools/DesktopPdfPasswordPrompt.cpp
  src/agent/CreatorWelcome.h
  src/agent/CreatorWelcome.cpp
  src/agent/CreatorMediaProjection.h
  src/agent/CreatorMediaProjection.cpp
  src/agent/CreatorToolSourceDisplay.h
  src/agent/CreatorToolSourceDisplay.cpp
  src/agent/StarterCatalog.h
  src/agent/StarterCatalog.cpp
  src/agent/RemoteAgentPanel.h
  src/agent/RemoteAgentPanel.cpp
  src/agent/AgentSessionList.h
  src/agent/AgentSessionList.cpp
)
include(../MaiIM/SessionClient.cmake)
target_link_libraries(maichat_agent PRIVATE MaiIM::Sessions maichat_conversation_maiagent)
target_compile_features(maichat_agent PRIVATE c_std_11)
target_link_libraries(maichat_agent PUBLIC maichat_shared_tool_service)
# Keep DTO validation independent of Qt/the model host and usable by each native
# backend and its recording receiver, without a static-library dependency cycle.
add_library(maichat_desktop_input_types STATIC src/MaiChatTools/DesktopComputerInputTypes.cpp)
set_target_properties(maichat_desktop_input_types PROPERTIES AUTOMOC OFF AUTOUIC OFF AUTORCC OFF)
target_include_directories(maichat_desktop_input_types PUBLIC src)
target_link_libraries(maichat_desktop_input_types PUBLIC maiagent)
target_link_libraries(maichat_agent PRIVATE maichat_desktop_input_types)
# The system pointer adapters are project-owned C++17 and call Win32 directly.
# Keyboard and mouse execution stay in the single native session below.
if(WIN32)
  add_library(maichat_desktop_pointer STATIC
    src/MaiChatTools/DesktopComputerWindowsTouch.cpp
    src/MaiChatTools/DesktopComputerWindowsPen.cpp)
  set_target_properties(maichat_desktop_pointer PROPERTIES AUTOMOC OFF AUTOUIC OFF AUTORCC OFF)
  target_include_directories(maichat_desktop_pointer PRIVATE src ../../MaiAgent/include)
  target_link_libraries(maichat_desktop_pointer PRIVATE maichat_desktop_input_types user32)
  target_link_libraries(maichat_agent PRIVATE maichat_desktop_pointer)
endif()
if(APPLE)
  target_sources(maichat_agent PRIVATE
    src/agent/MaiDesktopGpu.h src/agent/MaiDesktopGpuMac.mm
    src/MaiChatTools/DesktopComputerMac.mm)
  target_sources(maichat_agent PRIVATE src/MaiChatTools/DesktopComputerAppsMac.mm)
  target_link_libraries(maichat_agent PRIVATE "-framework Metal"
    "-framework ApplicationServices" "-framework AppKit" "-framework Carbon")
elseif(WIN32)
  target_sources(maichat_agent PRIVATE
    src/agent/MaiDesktopGpu.h src/agent/MaiDesktopGpuWindows.cpp
    src/MaiChatTools/DesktopComputerWindows.cpp
    src/MaiChatTools/DesktopComputerWindowsInputInternal.h
    src/MaiChatTools/DesktopComputerWindowsKeyMap.cpp)
  target_sources(maichat_agent PRIVATE src/MaiChatTools/DesktopComputerAppsWindows.cpp)
  target_compile_definitions(maichat_agent PRIVATE NOMINMAX)
  target_link_libraries(maichat_agent PRIVATE dxgi dwmapi uiautomationcore ole32 shell32 advapi32 propsys)
endif()
target_include_directories(maichat_agent PUBLIC src ../MaiIM)
target_include_directories(maichat_agent PRIVATE ../Media ../MaiChatTools
  ../third_party/qrcodegen ../../MaiAgent/third_party/nlohmann
  ../../MaiAgent/third_party/sqlite
  ../../MaiAgent/third_party/websocketpp
  ../../MaiAgent/third_party/asio/asio/include
  ${OPENSSL_INCLUDE_DIR}
  ../../MaiAgent/third_party/openssl/include)
target_compile_definitions(maichat_agent PRIVATE ASIO_STANDALONE _WEBSOCKETPP_CPP11_STRICT_)
target_link_libraries(maichat_agent PUBLIC
  maichat_conversation_protocol maichat_codex_credentials maichat_conversation_codex
  Qt6::Core Qt6::Widgets Qt6::Concurrent
  maiagent maichat_markdown maichat_conversation_presentation maichat_pdf_preview mai_video_circle_client)
target_link_libraries(maichat_agent PRIVATE ${OPENSSL_SSL_LIBRARY} ${OPENSSL_CRYPTO_LIBRARY})
# 历史显示投影是普通共享能力；面板/远端快照直接链接它，不依赖最终 App 的偶然链接顺序。
target_link_libraries(maichat_agent PRIVATE maichat_image_presentation Qt6::Svg mai_im_history)
if(WIN32)
  target_link_libraries(maichat_agent PRIVATE ws2_32 mswsock
    maichat_desktop_service_route)
endif()
if(TARGET maiagent_embedded_fftools OR TARGET maichat_ffmpeg_tools)
  target_include_directories(maichat_agent PRIVATE
    "${CMAKE_CURRENT_SOURCE_DIR}/../../MaiAgent/third_party/ffmpeg/fftools")
  target_compile_definitions(maichat_agent PRIVATE MAICHAT_EMBEDDED_FFMPEG=1)
  if(APPLE)
    target_link_libraries(maichat_agent PRIVATE maiagent_embedded_fftools)
  elseif(WIN32)
    target_link_libraries(maichat_agent PRIVATE
      maichat_ffmpeg_tools
      maichat_ffmpeg_avdevice maichat_ffmpeg_avfilter maichat_ffmpeg_avformat
      maichat_ffmpeg_avcodec maichat_ffmpeg_swresample maichat_ffmpeg_swscale
      maichat_ffmpeg_avutil ${MAICHAT_MEDIA_CODEC_ARCHIVES}
      psapi ole32 strmiids uuid oleaut32 shlwapi gdi32 vfw32 ws2_32 user32 bcrypt)
  endif()
endif()
if(WIN32 AND MAICHAT_ENABLE_OPENCV)
  target_sources(maichat_agent PRIVATE
    src/MaiChatTools/DesktopVisionTools.h src/MaiChatTools/DesktopVisionTools.cpp)
  target_compile_definitions(maichat_agent PRIVATE MAICHAT_DESKTOP_VISION=1)
  target_link_libraries(maichat_agent PRIVATE maichat_image_vision)
endif()
if(TARGET maichat_ocr)
  target_sources(maichat_agent PRIVATE
    src/MaiChatTools/DesktopOcrTools.h src/MaiChatTools/DesktopOcrTools.cpp)
  target_compile_definitions(maichat_agent PRIVATE MAICHAT_DESKTOP_OCR=1)
  target_link_libraries(maichat_agent PRIVATE maichat_ocr)
  # 模型嵌在资源中；运行时和许可仍须独立随 App/ZIP 交付，不能借 RVM 的启用条件。
  set(_maichat_ocr_assets "${CMAKE_CURRENT_SOURCE_DIR}/../Media/data/ocr")
  if(WIN32)
    set(_maichat_ocr_runtime "${CMAKE_CURRENT_SOURCE_DIR}/../../MaiAgent/build/vendor/onnxruntime-windows-x64/onnxruntime.dll")
    set(_maichat_ocr_destination "$<TARGET_FILE_DIR:maichat>")
    set(_maichat_ocr_runtime_destination "${_maichat_ocr_destination}/onnxruntime.dll")
  elseif(APPLE)
    set(_maichat_ocr_runtime "${CMAKE_CURRENT_SOURCE_DIR}/../../MaiAgent/build/vendor/onnxruntime-macos/libonnxruntime.1.26.0.dylib")
    set(_maichat_ocr_destination "$<TARGET_BUNDLE_DIR:maichat>/Contents/Resources")
    set(_maichat_ocr_runtime_destination "$<TARGET_BUNDLE_DIR:maichat>/Contents/Frameworks/libonnxruntime.1.26.0.dylib")
  endif()
  if(EXISTS "${_maichat_ocr_runtime}")
    add_custom_command(TARGET maichat POST_BUILD
      COMMAND ${CMAKE_COMMAND} -E make_directory "${_maichat_ocr_destination}/OcrModels"
      COMMAND ${CMAKE_COMMAND} -E copy_if_different "${_maichat_ocr_runtime}" "${_maichat_ocr_runtime_destination}"
      COMMAND ${CMAKE_COMMAND} -E copy_if_different "${_maichat_ocr_assets}/LICENSE" "${_maichat_ocr_destination}/OcrModels/PP-OCRv5_LICENSE.txt"
      COMMAND ${CMAKE_COMMAND} -E copy_if_different "${_maichat_ocr_assets}/PROVENANCE.md" "${_maichat_ocr_destination}/OcrModels/PROVENANCE.md"
      COMMAND ${CMAKE_COMMAND} -E copy_if_different "${CMAKE_CURRENT_SOURCE_DIR}/../../MaiAgent/third_party/onnxruntime/LICENSE" "${_maichat_ocr_destination}/OcrModels/ONNXRUNTIME_LICENSE.txt"
      COMMAND ${CMAKE_COMMAND} -E copy_if_different "${CMAKE_CURRENT_SOURCE_DIR}/../../MaiAgent/third_party/onnxruntime/ThirdPartyNotices.txt" "${_maichat_ocr_destination}/OcrModels/ONNXRUNTIME_ThirdPartyNotices.txt")
  else()
    message(STATUS "Local OCR runtime absent; ordinary/tool initialization will report NotConfigured")
  endif()
endif()
if(MAICHAT_ENABLE_PORTRAIT)
  add_library(maichat_desktop_portrait STATIC
    src/MaiChatTools/DesktopPortraitService.cpp
    src/MaiChatTools/DesktopPortraitTools.cpp
    ../MaiChatTools/MaiPortraitHostTools.cpp)
  target_include_directories(maichat_desktop_portrait PUBLIC src PRIVATE ../MaiChatTools)
  target_link_libraries(maichat_desktop_portrait PUBLIC maichat_portrait Qt6::Widgets
    PRIVATE maichat_image_presentation)
  if(APPLE)
    target_sources(maichat_desktop_portrait PRIVATE src/MaiChatTools/DesktopPortraitFacesMac.mm)
    set_source_files_properties(src/MaiChatTools/DesktopPortraitFacesMac.mm
      PROPERTIES COMPILE_FLAGS "-fobjc-arc")
    target_link_libraries(maichat_desktop_portrait PRIVATE
      "-framework Foundation" "-framework Vision" "-framework CoreGraphics")
  elseif(WIN32)
    target_sources(maichat_desktop_portrait PRIVATE src/MaiChatTools/DesktopPortraitFacesWindows.cpp)
    target_link_libraries(maichat_desktop_portrait PRIVATE maichat_image_vision)
  endif()
  target_link_libraries(maichat_agent PRIVATE maichat_desktop_portrait)
  target_compile_definitions(maichat_agent PRIVATE MAICHAT_DESKTOP_PORTRAIT=1)
  include(cmake/PortraitAssets.cmake)
endif()
if(MAICHAT_ENABLE_OPENCV AND
   (TARGET maiagent_embedded_fftools OR TARGET maichat_ffmpeg_tools))
  add_library(maiagent_cv_video_analysis STATIC
    ../../MaiAgent/AgentTools/MaiCvImageAnalysis.cpp
    ../../MaiAgent/AgentTools/MaiCvVideoAnalysis.cpp
    ../../MaiAgent/AgentTools/MaiVideoMatting.cpp
    ../../MaiAgent/AgentTools/MaiTemporalWatermark.cpp)
  target_include_directories(maiagent_cv_video_analysis PRIVATE
    ../../MaiAgent/include
    ../../MaiAgent/third_party/onnxruntime/include/onnxruntime/core/session)
  target_link_libraries(maiagent_cv_video_analysis PRIVATE maichat_opencv)
  if(APPLE)
    target_include_directories(maiagent_cv_video_analysis PRIVATE
      "${CMAKE_CURRENT_BINARY_DIR}/maiagent/Graphics/ffmpeg-runtime/install/include")
    add_dependencies(maiagent_cv_video_analysis maiagent_ffmpeg_runtime)
    target_link_libraries(maiagent_cv_video_analysis PRIVATE maiagent_embedded_fftools)
  elseif(WIN32)
    target_include_directories(maiagent_cv_video_analysis PRIVATE
      "${MAICHAT_FFMPEG_BUILD_DIR}/install/include")
    add_dependencies(maiagent_cv_video_analysis maichat_ffmpeg_build)
    target_link_libraries(maiagent_cv_video_analysis PRIVATE
      maichat_ffmpeg_avformat maichat_ffmpeg_avcodec
      maichat_ffmpeg_swresample maichat_ffmpeg_swscale maichat_ffmpeg_avutil
      ${MAICHAT_MEDIA_CODEC_ARCHIVES}
      psapi ole32 strmiids uuid oleaut32 shlwapi gdi32 vfw32 ws2_32 user32 bcrypt)
  endif()
  target_link_libraries(maichat_agent PRIVATE maiagent_cv_video_analysis)
  target_compile_definitions(maichat_agent PRIVATE MAICHAT_CV_VIDEO_ANALYSIS=1)
  if(MAICHAT_RVM_WINDOWS_ASSETS_AVAILABLE OR
     (APPLE AND CMAKE_SYSTEM_PROCESSOR STREQUAL "arm64" AND
      EXISTS "${MAICHAT_RVM_MODEL}" AND EXISTS "${MAICHAT_ORT_RUNTIME}"))
    target_compile_definitions(maichat_agent PRIVATE MAICHAT_RVM_BUNDLED=1)
  endif()
  add_executable(MaiCvVideoAnalysisTests
    ../../MaiAgent/tests/MaiCvVideoAnalysisTests.cpp)
  target_include_directories(MaiCvVideoAnalysisTests PRIVATE
    ../../MaiAgent/include ../../MaiAgent/third_party/nlohmann)
  target_link_libraries(MaiCvVideoAnalysisTests PRIVATE
    maiagent_cv_video_analysis maiagent)
  add_test(NAME MaiCvVideoAnalysisTests COMMAND MaiCvVideoAnalysisTests
    ${CMAKE_CURRENT_SOURCE_DIR}/../../MaiAgent/tests/fixtures/cv-video-analysis.mp4)
  add_executable(MaiCvImageAnalysisTests
    ../../MaiAgent/tests/MaiCvImageAnalysisTests.cpp)
  target_include_directories(MaiCvImageAnalysisTests PRIVATE
    ../../MaiAgent/include ../../MaiAgent/third_party/nlohmann)
  target_link_libraries(MaiCvImageAnalysisTests PRIVATE
    maiagent_cv_video_analysis maiagent)
  add_test(NAME MaiCvImageAnalysisTests COMMAND MaiCvImageAnalysisTests)
  add_executable(MaiVideoMattingTests tests/MaiVideoMattingTests.cpp)
  target_include_directories(MaiVideoMattingTests PRIVATE ../../MaiAgent/include)
  target_link_libraries(MaiVideoMattingTests PRIVATE maiagent_cv_video_analysis maiagent Qt6::Gui)
  if(APPLE)
    target_include_directories(MaiVideoMattingTests PRIVATE
      "${CMAKE_CURRENT_BINARY_DIR}/maiagent/Graphics/ffmpeg-runtime/install/include")
  elseif(WIN32)
    target_include_directories(MaiVideoMattingTests PRIVATE
      "${MAICHAT_FFMPEG_BUILD_DIR}/install/include")
  endif()
  if(WIN32 AND MAICHAT_RVM_WINDOWS_ASSETS_AVAILABLE)
    add_dependencies(MaiVideoMattingTests maichat)
    add_test(NAME MaiVideoMattingTests COMMAND ${CMAKE_COMMAND} -E env
      "MAI_ONNXRUNTIME_LIBRARY=$<TARGET_FILE_DIR:maichat>/onnxruntime.dll"
      $<TARGET_FILE:MaiVideoMattingTests>
      ${CMAKE_CURRENT_SOURCE_DIR}/../Media/tests/fixtures/ffplay-av-subtitles.mkv
      $<TARGET_FILE_DIR:maichat>/MaiAgentModels/rvm_mobilenetv3_fp32.onnx)
  else()
    add_test(NAME MaiVideoMattingTests COMMAND MaiVideoMattingTests
      ${CMAKE_CURRENT_SOURCE_DIR}/../Media/tests/fixtures/ffplay-av-subtitles.mkv
      ${CMAKE_CURRENT_SOURCE_DIR}/../../MaiAgent/models/rvm_mobilenetv3_fp32.onnx)
  endif()
  if(APPLE)
    # 实盘媒体样本由命令行显式提供，绝不写进仓库测试夹具或常规 ctest。
    add_executable(MaiTemporalWatermarkLive
      tests/MaiTemporalWatermarkLive.cpp
      ../../MaiAgent/AgentTools/MaiTemporalWatermark.cpp)
    target_include_directories(MaiTemporalWatermarkLive PRIVATE
      ../../MaiAgent/include
      ../../MaiAgent/third_party/onnxruntime/include/onnxruntime/core/session
      ../../MaiAgent/third_party/opencv/modules/core/include
      ../../MaiAgent/third_party/opencv/modules/imgproc/include
      "${CMAKE_CURRENT_BINARY_DIR}"
      "${CMAKE_CURRENT_BINARY_DIR}/maiagent/Graphics/ffmpeg-runtime/install/include")
    target_link_libraries(MaiTemporalWatermarkLive PRIVATE
      maiagent opencv_imgproc opencv_core maiagent_embedded_fftools Qt6::Gui)
  endif()
endif()

add_executable(markdown_document_test tests/MarkdownDocumentTest.cpp)
target_link_libraries(markdown_document_test PRIVATE maichat_markdown Qt6::Test)

add_executable(markdown_layout_test tests/MarkdownLayoutTest.cpp)
target_link_libraries(markdown_layout_test PRIVATE maichat_markdown Qt6::Widgets Qt6::Test)

add_executable(markdown_view_test tests/MarkdownViewTest.cpp)
target_link_libraries(markdown_view_test PRIVATE maichat_markdown Qt6::Widgets Qt6::Test)

add_executable(markdown_label_test tests/MarkdownLabelTest.cpp)
target_link_libraries(markdown_label_test PRIVATE maichat_markdown Qt6::Widgets Qt6::Test)

add_executable(agent_controller_test tests/AgentControllerTest.cpp)
add_executable(playwright_skill_integration_test tests/PlaywrightSkillIntegrationTest.cpp)
target_include_directories(playwright_skill_integration_test PRIVATE
  ${CMAKE_CURRENT_SOURCE_DIR}/../../MaiAgent/third_party/httplib
  ${CMAKE_CURRENT_SOURCE_DIR}/../../MaiAgent/third_party/nlohmann)
target_link_libraries(playwright_skill_integration_test PRIVATE remote_im_desktop_ui remote_im_desktop_app
  remote_im_core maichat_agent maichat_markdown Qt6::Widgets Qt6::Test)
add_executable(agent_context_usage_presentation_test tests/AgentContextUsagePresentationTest.cpp)
target_link_libraries(agent_context_usage_presentation_test PRIVATE maichat_agent Qt6::Core)
add_test(NAME agent_context_usage_presentation_test COMMAND agent_context_usage_presentation_test)
add_executable(agent_storage_preparation_test tests/AgentStoragePreparationTest.cpp)
target_link_libraries(agent_storage_preparation_test PRIVATE remote_im_desktop_ui
  remote_im_desktop_app maichat_agent Qt6::Widgets Qt6::Concurrent)
add_test(NAME agent_storage_preparation_test COMMAND agent_storage_preparation_test)
if(APPLE AND NOT IOS)
  add_executable(desktop_session_database_use_check_test
    tests/DesktopSessionDatabaseUseCheckTest.cpp
    src/agent/DesktopSessionDatabaseUseCheck.cpp
    src/agent/DesktopAgentStoragePreparation.cpp)
  target_include_directories(desktop_session_database_use_check_test PRIVATE src)
  target_link_libraries(desktop_session_database_use_check_test PRIVATE maiagent Qt6::Widgets Qt6::Concurrent)
  add_test(NAME desktop_session_database_use_check_test COMMAND desktop_session_database_use_check_test)
endif()

target_include_directories(agent_controller_test PRIVATE
  ${CMAKE_CURRENT_SOURCE_DIR}/../../MaiAgent/third_party/httplib
  ../MaiChatTools)
target_link_libraries(agent_controller_test PRIVATE remote_im_desktop_ui remote_im_desktop_app
  remote_im_core maichat_agent maichat_markdown Qt6::Widgets Qt6::Test)

# Exercise the actual sidebar with owned sessions, without a provider or account database.
add_executable(agent_session_list_scrollbar_test tests/AgentSessionListScrollBarTest.cpp)
target_link_libraries(agent_session_list_scrollbar_test PRIVATE remote_im_desktop_ui
  remote_im_desktop_app remote_im_core maichat_agent maichat_markdown Qt6::Widgets Qt6::Test)
add_test(NAME agent_session_list_scrollbar_test COMMAND agent_session_list_scrollbar_test)

add_executable(desktop_session_sync_host_test tests/DesktopSessionSyncHostTest.cpp)
target_include_directories(desktop_session_sync_host_test PRIVATE ../MaiChatTools)
target_link_libraries(desktop_session_sync_host_test PRIVATE remote_im_desktop_ui
  remote_im_desktop_app remote_im_core maichat_agent maichat_markdown Qt6::Widgets Qt6::Test)
add_test(NAME desktop_session_sync_host_test COMMAND desktop_session_sync_host_test)
add_executable(remote_tool_detail_test tests/RemoteToolDetailTest.cpp)
target_include_directories(remote_tool_detail_test PRIVATE ../MaiChatTools)
target_link_libraries(remote_tool_detail_test PRIVATE remote_im_desktop_ui
  remote_im_desktop_app remote_im_core maichat_agent maichat_markdown Qt6::Widgets Qt6::Test)
add_test(NAME remote_tool_detail_test COMMAND remote_tool_detail_test)

# Owned MIME attachment tests; never touch the system clipboard.
add_executable(remote_composer_attachment_test tests/RemoteComposerAttachmentTest.cpp)
target_include_directories(remote_composer_attachment_test PRIVATE src)
target_link_libraries(remote_composer_attachment_test PRIVATE remote_im_desktop_ui maichat_agent Qt6::Widgets Qt6::Test)
add_test(NAME remote_composer_attachment_test COMMAND remote_composer_attachment_test)

# Shared editor drag routing uses owned files and synthetic Qt events, without the clipboard.
add_executable(composer_text_edit_drop_test tests/ComposerTextEditDropTest.cpp)
target_include_directories(composer_text_edit_drop_test PRIVATE src)
target_link_libraries(composer_text_edit_drop_test PRIVATE remote_im_desktop_ui maichat_agent Qt6::Widgets Qt6::Test)
add_test(NAME composer_text_edit_drop_test COMMAND composer_text_edit_drop_test
  -o "${CMAKE_CURRENT_BINARY_DIR}/composer-text-edit-drop-results.txt,txt")

# Opt-in integration exercise. Only the explicit runner supplies temporary
# TURN credentials, so ordinary builds and CTest never use the public relays.
if(APPLE AND MAICHAT_WEBRTC)
  add_executable(remote_desktop_relay_smoke EXCLUDE_FROM_ALL tests/RemoteDesktopRelaySmoke.mm)
  target_compile_options(remote_desktop_relay_smoke PRIVATE -fobjc-arc)
  target_link_libraries(remote_desktop_relay_smoke PRIVATE maichat_agent remote_im_desktop_app
    Qt6::Widgets Qt6::Test "${MAICHAT_WEBRTC}" "-framework CoreVideo")
endif()

add_executable(desktop_session_sync_channel_test
  tests/DesktopSessionSyncChannelTest.cpp)
target_include_directories(desktop_session_sync_channel_test PRIVATE
  ${OPENSSL_INCLUDE_DIR} ../../MaiAgent/third_party/openssl/include
  ../../MaiAgent/third_party/websocketpp ../../MaiAgent/third_party/asio/asio/include)
target_compile_definitions(desktop_session_sync_channel_test PRIVATE ASIO_STANDALONE _WEBSOCKETPP_CPP11_STRICT_)
target_link_libraries(desktop_session_sync_channel_test PRIVATE maichat_agent
  remote_im_desktop_app Qt6::Test ${OPENSSL_SSL_LIBRARY} ${OPENSSL_CRYPTO_LIBRARY})
add_test(NAME desktop_session_sync_channel_test COMMAND desktop_session_sync_channel_test
  -o "${CMAKE_CURRENT_BINARY_DIR}/desktop_session_sync_channel_test.txt,txt")
if(TARGET maiagent_cv_video_analysis)
  target_compile_definitions(agent_controller_test PRIVATE MAICHAT_TEST_CV_VIDEO_ANALYSIS=1)
endif()
if(WIN32 AND MAICHAT_RVM_WINDOWS_ASSETS_AVAILABLE)
  add_dependencies(agent_controller_test maichat)
  target_compile_definitions(agent_controller_test PRIVATE MAICHAT_TEST_RVM_BUNDLED=1)
endif()

add_executable(maiagent_conversation_source_test tests/MaiAgentConversationSourceTest.cpp)
target_link_libraries(maiagent_conversation_source_test PRIVATE maichat_agent remote_im_desktop_ui Qt6::Test)
add_test(NAME maiagent_conversation_source_test COMMAND maiagent_conversation_source_test)
set_tests_properties(maiagent_conversation_source_test PROPERTIES ENVIRONMENT "QT_QPA_PLATFORM=offscreen")

# MaiAgent session tests exercise the production conversation view directly.
add_executable(agent_panel_session_test tests/AgentPanelSessionTest.cpp)
target_link_libraries(agent_panel_session_test PRIVATE remote_im_desktop_ui remote_im_desktop_app
  remote_im_core maichat_agent maichat_markdown Qt6::Widgets Qt6::Test)

# Starter copy and tool-family availability are pure catalog behavior. Keep
# this regression independent of the full App and any native desktop input.
add_executable(starter_catalog_test
  tests/StarterCatalogTest.cpp src/agent/StarterCatalog.cpp)
target_include_directories(starter_catalog_test PRIVATE src)
target_link_libraries(starter_catalog_test PRIVATE Qt6::Core maiagent)
add_test(NAME starter_catalog_test COMMAND starter_catalog_test)

# The capture lifecycle is independent of chat turns; owned backends exercise
# blocking native-stop behavior without touching the user's desktop session.
add_executable(desktop_screen_capture_control_test
  tests/DesktopScreenCaptureControlTest.cpp
  src/agent/DesktopScreenCaptureControl.h
  src/agent/DesktopScreenCaptureControl.cpp)
target_include_directories(desktop_screen_capture_control_test PRIVATE src)
target_link_libraries(desktop_screen_capture_control_test PRIVATE
  maiagent Qt6::Widgets Qt6::Concurrent Qt6::Test)
add_test(NAME desktop_screen_capture_control_test COMMAND desktop_screen_capture_control_test)

add_executable(desktop_screen_capture_bar_test
  tests/DesktopScreenCaptureBarTest.cpp
  src/agent/DesktopScreenCaptureBar.h
  src/agent/DesktopScreenCaptureBar.cpp
  src/agent/DesktopScreenCaptureControl.h
  src/agent/DesktopScreenCaptureControl.cpp)
target_include_directories(desktop_screen_capture_bar_test PRIVATE src)
target_link_libraries(desktop_screen_capture_bar_test PRIVATE
  maiagent maichat_ui_foundation Qt6::Widgets Qt6::Concurrent Qt6::Test)
add_test(NAME desktop_screen_capture_bar_test COMMAND desktop_screen_capture_bar_test)

# Exercise automatic history against the same authoritative backend, including
# blocked reads, real upward input and callbacks after switching owners.
foreach(history_test IN ITEMS CreatorAutomaticHistory RemoteCreatorAutomaticHistory)
  if(history_test STREQUAL "CreatorAutomaticHistory")
    set(history_target creator_automatic_history_test)
  else()
    set(history_target remote_creator_automatic_history_test)
  endif()
  add_executable(${history_target} "tests/${history_test}Test.cpp")
  target_link_libraries(${history_target} PRIVATE
    remote_im_desktop_ui remote_im_desktop_app remote_im_core maichat_agent
    maichat_markdown Qt6::Widgets Qt6::Test)
  add_test(NAME ${history_target} COMMAND ${history_target}
    -o "${CMAKE_CURRENT_BINARY_DIR}/${history_target}.txt,txt")
endforeach()

add_executable(agent_session_task_dialog_test tests/AgentSessionTaskDialogTest.cpp)
target_link_libraries(agent_session_task_dialog_test PRIVATE remote_im_desktop_ui remote_im_desktop_app
  remote_im_core maichat_agent maichat_markdown Qt6::Widgets Qt6::Test)
add_test(NAME agent_session_task_dialog_test COMMAND agent_session_task_dialog_test)

add_executable(agent_document_thumbnail_test tests/AgentDocumentThumbnailTest.cpp)
target_link_libraries(agent_document_thumbnail_test PRIVATE maichat_agent_document_thumbnail)
add_test(NAME agent_document_thumbnail_test COMMAND agent_document_thumbnail_test)
set_tests_properties(agent_document_thumbnail_test PROPERTIES ENVIRONMENT "QT_QPA_PLATFORM=offscreen")

add_executable(agent_file_delivery_ui_test tests/AgentFileDeliveryUiTest.cpp)
target_link_libraries(agent_file_delivery_ui_test PRIVATE remote_im_desktop_ui maichat_agent
  maichat_agent_document_thumbnail Qt6::Test)
add_test(NAME agent_file_delivery_ui_test COMMAND agent_file_delivery_ui_test)

find_package(Python3 COMPONENTS Interpreter REQUIRED)
add_executable(video_circle_dialog_test tests/VideoCircleDialogTest.cpp)
target_compile_definitions(video_circle_dialog_test PRIVATE
  MAICHAT_VIDEO_CIRCLE_FIXTURE="${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures/video-lifecycle.mp4")
target_link_libraries(video_circle_dialog_test PRIVATE remote_im_desktop_ui
  remote_im_desktop_app remote_im_core maichat_agent maichat_markdown Qt6::Widgets Qt6::Test)
add_test(NAME video_circle_dialog_local_tls COMMAND "${Python3_EXECUTABLE}"
  "${CMAKE_CURRENT_SOURCE_DIR}/../Network/tests/run_video_circle_local_tls.py"
  "$<TARGET_FILE:video_circle_dialog_test>")
set_tests_properties(video_circle_dialog_local_tls PROPERTIES
  ENVIRONMENT "QT_QPA_PLATFORM=offscreen" TIMEOUT 60)

add_executable(cloud_drive_dialog_test tests/CloudDriveDialogTest.cpp)
target_include_directories(cloud_drive_dialog_test PRIVATE ../Media/FfplayCompat)
target_link_libraries(cloud_drive_dialog_test PRIVATE remote_im_desktop_ui
  remote_im_desktop_app remote_im_core maichat_agent maichat_markdown Qt6::Widgets Qt6::Test)
add_test(NAME cloud_drive_dialog_local_tls COMMAND "${Python3_EXECUTABLE}"
  "${CMAKE_CURRENT_SOURCE_DIR}/tests/run_cloud_drive_dialog_local_tls.py"
  "$<TARGET_FILE:cloud_drive_dialog_test>"
  "${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures/video-lifecycle.mp4")
set_tests_properties(cloud_drive_dialog_local_tls PROPERTIES
  ENVIRONMENT "QT_QPA_PLATFORM=offscreen" TIMEOUT 60)

# Explicit opt-in real-account test. It uses a disposable account and its own
# Qt test-mode paths; CTest never invokes it against production. Its credential
# file ownership/mode checks use POSIX lstat/geteuid and cannot compile on MSVC.
if(UNIX)
  add_executable(cloud_drive_dialog_live_test tests/CloudDriveDialogLiveTest.cpp)
  target_link_libraries(cloud_drive_dialog_live_test PRIVATE remote_im_desktop_ui
    remote_im_desktop_app remote_im_core maichat_agent maichat_markdown Qt6::Widgets)
endif()

add_executable(cloud_drive_agent_tools_test
  ../MaiChatTools/tests/MaiCloudDriveToolsTest.cpp
  ../MaiChatTools/MaiCloudDriveTools.cpp)
target_include_directories(cloud_drive_agent_tools_test PRIVATE
  ../MaiChatTools ../Network ../../MaiAgent/include ../../MaiAgent/third_party/nlohmann)
target_link_libraries(cloud_drive_agent_tools_test PRIVATE maiagent mai_cloud_drive_client
  mai_cloud_vod)
add_test(NAME cloud_drive_agent_tools COMMAND cloud_drive_agent_tools_test)

# 密码工具的输入/输出白名单与在途状态三端共用；此目标不打开 UI、不提交真实账号密码。
add_executable(change_password_tool_test
  ../MaiChatTools/tests/MaiChangePasswordToolTest.cpp
  ../MaiChatTools/MaiChangePasswordTool.cpp)
target_include_directories(change_password_tool_test PRIVATE
  ../MaiChatTools ../../MaiAgent/include ../../MaiAgent/third_party/nlohmann)
target_link_libraries(change_password_tool_test PRIVATE maiagent)
add_test(NAME change_password_tool COMMAND change_password_tool_test)

add_executable(account_tools_test
  ../MaiChatTools/tests/MaiAccountToolsTest.cpp
  ../MaiChatTools/MaiAccountTools.cpp)
target_include_directories(account_tools_test PRIVATE
  ../MaiChatTools ../../MaiAgent/include ../../MaiAgent/third_party/nlohmann)
target_link_libraries(account_tools_test PRIVATE maiagent)
add_test(NAME account_tools COMMAND account_tools_test)

add_executable(mai_qr_code_test
  ../MaiChatTools/tests/MaiQrCodeTest.cpp
  ../MaiChatTools/MaiQrCode.cpp
  ../third_party/qrcodegen/qrcodegen.c
  third_party/quirc/identify.c
  third_party/quirc/quirc.c
  third_party/quirc/decode.c
  third_party/quirc/version_db.c)
target_compile_features(mai_qr_code_test PRIVATE c_std_11)
target_include_directories(mai_qr_code_test PRIVATE
  ../MaiChatTools ../third_party/qrcodegen third_party/quirc
  ../../MaiAgent/include ../../MaiAgent/third_party/nlohmann)
target_link_libraries(mai_qr_code_test PRIVATE maiagent Qt6::Gui)
add_test(NAME mai_qr_code COMMAND mai_qr_code_test)

add_executable(mai_session_schedule_test
  ../MaiChatTools/tests/MaiSessionScheduleTest.cpp
  ../MaiChatTools/MaiSessionSchedule.cpp
  ../MaiChatTools/MaiSessionScheduleTools.cpp
  ../MaiChatTools/MaiScheduleTime.cpp)
target_include_directories(mai_session_schedule_test PRIVATE
  ../MaiChatTools ../../MaiAgent/include
  ../../MaiAgent/third_party/nlohmann ../../MaiAgent/third_party/sqlite)
target_link_libraries(mai_session_schedule_test PRIVATE maiagent mai_sqlite)
add_test(NAME mai_session_schedule COMMAND mai_session_schedule_test)

add_executable(desktop_computer_tools_test tests/DesktopComputerToolsTest.cpp)
target_link_libraries(desktop_computer_tools_test PRIVATE maichat_agent Qt6::Widgets)
target_include_directories(desktop_computer_tools_test PRIVATE
  src ../../MaiAgent/third_party/nlohmann)
add_test(NAME desktop_computer_tools COMMAND desktop_computer_tools_test)
set_tests_properties(desktop_computer_tools PROPERTIES SKIP_RETURN_CODE 77)

# Pure controller/tool contracts run without sending input to the desktop.
add_executable(desktop_computer_contracts_test tests/DesktopComputerContractsTest.cpp)
target_link_libraries(desktop_computer_contracts_test PRIVATE maichat_agent Qt6::Core)
target_include_directories(desktop_computer_contracts_test PRIVATE ../../MaiAgent/third_party/nlohmann)
add_test(NAME desktop_computer_contracts COMMAND desktop_computer_contracts_test)
add_executable(desktop_computer_sky_test tests/DesktopComputerSkyTest.cpp)
target_link_libraries(desktop_computer_sky_test PRIVATE maichat_agent Qt6::Core)
target_include_directories(desktop_computer_sky_test PRIVATE ../../MaiAgent/third_party/nlohmann)
add_test(NAME desktop_computer_sky COMMAND desktop_computer_sky_test)
add_executable(desktop_computer_input_tool_test tests/DesktopComputerInputToolTest.cpp)
target_link_libraries(desktop_computer_input_tool_test PRIVATE maichat_agent Qt6::Core)
target_include_directories(desktop_computer_input_tool_test PRIVATE ../../MaiAgent/third_party/nlohmann)
add_test(NAME desktop_computer_input_tool COMMAND desktop_computer_input_tool_test)
if(WIN32)
  add_executable(desktop_computer_element_windows_test tests/DesktopComputerElementWindowsTest.cpp)
  target_link_libraries(desktop_computer_element_windows_test PRIVATE maichat_agent user32 comctl32)
  add_test(NAME desktop_computer_element_windows COMMAND desktop_computer_element_windows_test)
  add_executable(desktop_computer_apps_windows_test tests/DesktopComputerAppsWindowsTest.cpp
    src/MaiChatTools/DesktopComputerAppsWindows.cpp ../../MaiAgent/Agent/MaiError.cpp)
  target_include_directories(desktop_computer_apps_windows_test PRIVATE src ../../MaiAgent/include)
  target_compile_definitions(desktop_computer_apps_windows_test PRIVATE NOMINMAX)
  target_link_libraries(desktop_computer_apps_windows_test PRIVATE shell32 ole32 advapi32 user32 propsys)
  add_test(NAME desktop_computer_apps_windows COMMAND desktop_computer_apps_windows_test)
endif()
add_executable(desktop_computer_input_ownership_test tests/DesktopComputerInputOwnershipTest.cpp)
target_link_libraries(desktop_computer_input_ownership_test PRIVATE maichat_agent Qt6::Core)
add_test(NAME desktop_computer_input_ownership COMMAND desktop_computer_input_ownership_test)
add_executable(desktop_computer_input_events_test tests/DesktopComputerInputEventsTest.cpp)
target_link_libraries(desktop_computer_input_events_test PRIVATE maichat_agent)
add_test(NAME desktop_computer_input_events COMMAND desktop_computer_input_events_test)
add_executable(desktop_computer_input_session_test tests/DesktopComputerInputSessionTest.cpp)
target_link_libraries(desktop_computer_input_session_test PRIVATE maichat_agent)
add_test(NAME desktop_computer_input_session COMMAND desktop_computer_input_session_test)
add_executable(desktop_computer_agent_integration_test tests/DesktopComputerAgentIntegrationTest.cpp)
target_link_libraries(desktop_computer_agent_integration_test PRIVATE remote_im_desktop_ui remote_im_desktop_app
  remote_im_core maichat_agent maichat_markdown Qt6::Widgets Qt6::Test)
target_include_directories(desktop_computer_agent_integration_test PRIVATE ../../MaiAgent/third_party/nlohmann)
# Keep deterministic conversation coverage independent of interactive desktop readiness.
add_test(NAME desktop_computer_agent_integration COMMAND desktop_computer_agent_integration_test
  chinesePromptTraversesRealAgentAndReadsBackEditor -o -,txt)

add_executable(desktop_computer_native_integration_test tests/DesktopComputerNativeIntegrationTest.cpp)
target_link_libraries(desktop_computer_native_integration_test PRIVATE maichat_agent Qt6::Widgets)
target_include_directories(desktop_computer_native_integration_test PRIVATE ../../MaiAgent/third_party/nlohmann)
add_test(NAME desktop_computer_native_integration COMMAND desktop_computer_native_integration_test)
set_tests_properties(desktop_computer_native_integration PROPERTIES SKIP_RETURN_CODE 77 TIMEOUT 180)

if(WIN32)
  add_executable(desktop_computer_window_list_native_test tests/DesktopComputerWindowListNativeTest.cpp)
  set_target_properties(desktop_computer_window_list_native_test PROPERTIES AUTOMOC OFF AUTOUIC OFF AUTORCC OFF)
  target_compile_definitions(desktop_computer_window_list_native_test PRIVATE _WIN32_WINNT=0x0A00 NOMINMAX)
  target_link_libraries(desktop_computer_window_list_native_test PRIVATE maichat_agent Qt6::Widgets user32)
  add_test(NAME desktop_computer_window_list_native COMMAND desktop_computer_window_list_native_test)
  set_tests_properties(desktop_computer_window_list_native PROPERTIES SKIP_RETURN_CODE 77 TIMEOUT 90)
  add_executable(desktop_computer_actions_native_test tests/DesktopComputerActionsNativeTest.cpp)
  set_target_properties(desktop_computer_actions_native_test PROPERTIES AUTOMOC OFF AUTOUIC OFF AUTORCC OFF)
  target_compile_definitions(desktop_computer_actions_native_test PRIVATE _WIN32_WINNT=0x0A00 NOMINMAX)
  target_include_directories(desktop_computer_actions_native_test PRIVATE ../../MaiAgent/third_party/nlohmann)
  target_link_libraries(desktop_computer_actions_native_test PRIVATE maichat_agent Qt6::Widgets user32 dwmapi)
  add_test(NAME desktop_computer_actions_native COMMAND desktop_computer_actions_native_test)
  set_tests_properties(desktop_computer_actions_native PROPERTIES SKIP_RETURN_CODE 77 TIMEOUT 180
    ENVIRONMENT "QT_QPA_PLATFORM=windows")
  add_test(NAME desktop_computer_actions_native_state COMMAND desktop_computer_actions_native_test --native-state-only)
  add_executable(desktop_computer_window_image_test tests/DesktopComputerWindowImageTest.cpp)
  target_link_libraries(desktop_computer_window_image_test PRIVATE maichat_agent Qt6::Widgets Qt6::Test user32 dwmapi)
  target_include_directories(desktop_computer_window_image_test PRIVATE ../../MaiAgent/third_party/nlohmann)
  add_test(NAME desktop_computer_window_image COMMAND desktop_computer_window_image_test)
  set_tests_properties(desktop_computer_window_image PROPERTIES SKIP_RETURN_CODE 77
    ENVIRONMENT "QT_QPA_PLATFORM=windows")
  set_tests_properties(desktop_computer_actions_native_state PROPERTIES SKIP_RETURN_CODE 77 TIMEOUT 90
    ENVIRONMENT "QT_QPA_PLATFORM=windows")
  add_executable(desktop_computer_windows_touch_test tests/DesktopComputerWindowsTouchTest.cpp)
  set_target_properties(desktop_computer_windows_touch_test PROPERTIES AUTOMOC OFF AUTOUIC OFF AUTORCC OFF)
  target_link_libraries(desktop_computer_windows_touch_test PRIVATE maichat_desktop_pointer maichat_desktop_input_types)
  add_test(NAME desktop_computer_windows_touch COMMAND desktop_computer_windows_touch_test)
  add_executable(desktop_computer_windows_pen_test tests/DesktopComputerWindowsPenTest.cpp)
  set_target_properties(desktop_computer_windows_pen_test PROPERTIES AUTOMOC OFF AUTOUIC OFF AUTORCC OFF)
  target_link_libraries(desktop_computer_windows_pen_test PRIVATE maichat_desktop_pointer maichat_desktop_input_types)
  add_test(NAME desktop_computer_windows_pen COMMAND desktop_computer_windows_pen_test)
  add_executable(desktop_computer_pen_native_test tests/DesktopComputerPenNativeTest.cpp)
  set_target_properties(desktop_computer_pen_native_test PROPERTIES AUTOMOC OFF AUTOUIC OFF AUTORCC OFF)
  target_compile_definitions(desktop_computer_pen_native_test PRIVATE _WIN32_WINNT=0x0A00 NOMINMAX)
  target_include_directories(desktop_computer_pen_native_test PRIVATE ../../MaiAgent/third_party/nlohmann)
  target_link_libraries(desktop_computer_pen_native_test PRIVATE maichat_agent Qt6::Widgets user32)
  add_test(NAME desktop_computer_pen_native COMMAND desktop_computer_pen_native_test)
  set_tests_properties(desktop_computer_pen_native PROPERTIES SKIP_RETURN_CODE 77 TIMEOUT 90)
  add_executable(desktop_computer_touch_native_test tests/DesktopComputerTouchNativeTest.cpp)
  set_target_properties(desktop_computer_touch_native_test PROPERTIES AUTOMOC OFF AUTOUIC OFF AUTORCC OFF)
  target_compile_definitions(desktop_computer_touch_native_test PRIVATE _WIN32_WINNT=0x0A00 NOMINMAX)
  target_include_directories(desktop_computer_touch_native_test PRIVATE ../../MaiAgent/third_party/nlohmann)
  target_link_libraries(desktop_computer_touch_native_test PRIVATE maichat_agent Qt6::Widgets user32)
  add_test(NAME desktop_computer_touch_native COMMAND desktop_computer_touch_native_test)
  set_tests_properties(desktop_computer_touch_native PROPERTIES SKIP_RETURN_CODE 77 TIMEOUT 90)
  # No input SDK, virtual controller or driver is involved in this contract test.
  add_executable(desktop_computer_windows_native_session_test tests/DesktopComputerWindowsNativeSessionTest.cpp)
  set_target_properties(desktop_computer_windows_native_session_test PROPERTIES AUTOMOC OFF AUTOUIC OFF AUTORCC OFF)
  target_link_libraries(desktop_computer_windows_native_session_test PRIVATE maichat_agent)
  add_test(NAME desktop_computer_windows_native_session COMMAND desktop_computer_windows_native_session_test)
  add_executable(desktop_computer_system_input_native_test tests/DesktopComputerSystemInputNativeTest.cpp)
  set_target_properties(desktop_computer_system_input_native_test PROPERTIES AUTOMOC OFF AUTOUIC OFF AUTORCC OFF)
  target_compile_definitions(desktop_computer_system_input_native_test PRIVATE _WIN32_WINNT=0x0A00 NOMINMAX)
  target_link_libraries(desktop_computer_system_input_native_test PRIVATE maichat_agent Qt6::Widgets user32 gdi32)
  add_test(NAME desktop_computer_system_input_native COMMAND desktop_computer_system_input_native_test)
  set_tests_properties(desktop_computer_system_input_native PROPERTIES SKIP_RETURN_CODE 77 TIMEOUT 90)
  add_executable(DesktopComputerDragNativeTest tests/DesktopComputerDragNativeTest.cpp)
  target_link_libraries(DesktopComputerDragNativeTest PRIVATE maichat_agent Qt6::Widgets Qt6::Test)
  target_include_directories(DesktopComputerDragNativeTest PRIVATE ../../MaiAgent/third_party/nlohmann)
  add_test(NAME DesktopComputerDragNativeTest COMMAND DesktopComputerDragNativeTest)
  add_executable(DesktopComputerScreenshotChainNativeTest tests/DesktopComputerScreenshotChainNativeTest.cpp
    src/agent/DesktopScreenCaptureControl.cpp src/agent/DesktopScreenCaptureControl.h)
  target_link_libraries(DesktopComputerScreenshotChainNativeTest PRIVATE maichat_agent Qt6::Widgets Qt6::Test Qt6::Concurrent dwmapi)
  target_include_directories(DesktopComputerScreenshotChainNativeTest PRIVATE ../../MaiAgent/third_party/nlohmann)
  add_test(NAME DesktopComputerScreenshotChainNativeTest COMMAND DesktopComputerScreenshotChainNativeTest)
endif()

# Whole-display capture/input uses a separate opt-in owned fullscreen fixture.
# Default runs skip; a failed action after input starts remains a failure.
add_executable(desktop_computer_display_native_test tests/DesktopComputerDisplayNativeTest.cpp)
target_link_libraries(desktop_computer_display_native_test PRIVATE maichat_agent Qt6::Widgets)
target_include_directories(desktop_computer_display_native_test PRIVATE ../../MaiAgent/third_party/nlohmann)
add_test(NAME desktop_computer_display_native COMMAND desktop_computer_display_native_test)
set_tests_properties(desktop_computer_display_native PROPERTIES SKIP_RETURN_CODE 77 TIMEOUT 90)

# This separate entry uses the same Creation Center UI and real native backend against
# an owned editor process. A missing foreground/OS permission is visible as a CTest skip.
add_dependencies(desktop_computer_agent_integration_test desktop_computer_native_integration_test)
add_test(NAME desktop_computer_creation_native COMMAND desktop_computer_agent_integration_test
  nativePromptTraversesRealAgentAndReadsBackOwnedProcess -o -,txt)
set_tests_properties(desktop_computer_creation_native PROPERTIES
  SKIP_RETURN_CODE 77 TIMEOUT 240)

# Exercise the real native capture and same-file media path from the Creation
# Center UI without shell helpers, external providers or OS input injection.
add_executable(desktop_screenshot_integration_test tests/DesktopScreenshotIntegrationTest.cpp)
target_link_libraries(desktop_screenshot_integration_test PRIVATE remote_im_desktop_ui remote_im_desktop_app
  remote_im_core maichat_agent maichat_markdown Qt6::Widgets Qt6::Test)
target_include_directories(desktop_screenshot_integration_test PRIVATE ../../MaiAgent/third_party/nlohmann)
if(APPLE)
  target_link_libraries(desktop_screenshot_integration_test PRIVATE "-framework CoreGraphics")
endif()
add_test(NAME desktop_screenshot_integration COMMAND desktop_screenshot_integration_test)
set_tests_properties(desktop_screenshot_integration PROPERTIES SKIP_RETURN_CODE 77 TIMEOUT 60)

add_executable(desktop_calendar_events_test
  tests/DesktopCalendarEventsTest.cpp
  src/MaiChatTools/DesktopCalendarEvents.cpp
  ../MaiChatTools/MaiCalendarTools.cpp
  ../MaiChatTools/MaiScheduleTime.cpp)
target_include_directories(desktop_calendar_events_test PRIVATE
  src ../MaiChatTools ../../MaiAgent/include ../../MaiAgent/third_party/nlohmann)
target_link_libraries(desktop_calendar_events_test PRIVATE maiagent Qt6::Gui)
add_test(NAME desktop_calendar_events COMMAND desktop_calendar_events_test)

add_executable(cloud_drive_agent_tools_integration_test
  tests/CloudDriveAgentToolsIntegrationTest.cpp)
target_link_libraries(cloud_drive_agent_tools_integration_test PRIVATE
  remote_im_desktop_ui remote_im_desktop_app remote_im_core maichat_agent
  Qt6::Widgets)
add_test(NAME cloud_drive_agent_tools_local_tls COMMAND "${Python3_EXECUTABLE}"
  "${CMAKE_CURRENT_SOURCE_DIR}/tests/run_cloud_drive_dialog_local_tls.py"
  "$<TARGET_FILE:cloud_drive_agent_tools_integration_test>"
  "${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures/video-lifecycle.mp4")
set_tests_properties(cloud_drive_agent_tools_local_tls PROPERTIES
  ENVIRONMENT "QT_QPA_PLATFORM=offscreen" TIMEOUT 60)

add_executable(desktop_music_player_dialog_test tests/DesktopMusicPlayerDialogTest.cpp)
target_include_directories(desktop_music_player_dialog_test PRIVATE ../Media/FfplayCompat)
target_link_libraries(desktop_music_player_dialog_test PRIVATE
  remote_im_desktop_ui Qt6::Widgets Qt6::Test)

add_executable(desktop_pdf_renderer_test tests/DesktopPdfRendererTest.cpp)
target_link_libraries(desktop_pdf_renderer_test PRIVATE maichat_agent Qt6::Widgets Qt6::Test)

set(ffplay_ffmpeg_source ${CMAKE_CURRENT_SOURCE_DIR}/../../MaiAgent/third_party/ffmpeg)
set(INTEGER_SAMPLES ON CACHE BOOL "Use SoundTouch 16-bit PCM samples" FORCE)
set(SOUNDSTRETCH OFF CACHE BOOL "Do not build SoundTouch CLI" FORCE)
add_subdirectory(../../MaiAgent/third_party/soundtouch
  ${CMAKE_CURRENT_BINARY_DIR}/vendor/soundtouch EXCLUDE_FROM_ALL)
set_target_properties(SoundTouch PROPERTIES POSITION_INDEPENDENT_CODE ON)
add_executable(MaiFfplayAudioTempoTests
  ../Media/tests/MaiFfplayAudioTempoTests.cpp
  ../Media/FfplayCompat/MaiFfplayAudioTempo.cpp)
target_include_directories(MaiFfplayAudioTempoTests PRIVATE ../Media/FfplayCompat)
target_compile_definitions(MaiFfplayAudioTempoTests PRIVATE SOUNDTOUCH_INTEGER_SAMPLES=1)
target_link_libraries(MaiFfplayAudioTempoTests PRIVATE SoundTouch)
add_test(NAME MaiFfplayAudioTempoTests COMMAND MaiFfplayAudioTempoTests)
set(maichat_ffplay_common_sources
  ../Media/FfplayCompat/MaiFfplayEntry.c
  ../Media/FfplayCompat/MaiFfplayAudioSession.cpp
  ../Media/FfplayCompat/MaiFfplayAudioTempo.cpp
  ../Media/FfplayCompat/MaiFfplayThreading.cpp
  ../Media/FfplayCompat/MaiFfplayRenderer.cpp
  ../Media/FfplayCompat/MaiFfplayAudioMix.cpp
  ../Media/FfplayCompat/MaiFfplayRendererBackend.cpp
  ${ffplay_ffmpeg_source}/fftools/cmdutils.c
  ${ffplay_ffmpeg_source}/fftools/opt_common.c)
if(APPLE AND TARGET maiagent_obs_metal)
  set(ffplay_ffmpeg_build ${CMAKE_CURRENT_BINARY_DIR}/maiagent/Graphics/ffmpeg-runtime)
  add_library(maichat_ffplay_hosted SHARED
    ${maichat_ffplay_common_sources}
    ../Media/FfplayCompat/MaiFfplayAudioApple.cpp)
  add_dependencies(maichat_ffplay_hosted maiagent_ffmpeg_runtime)
  set_target_properties(maichat_ffplay_hosted PROPERTIES
    C_VISIBILITY_PRESET hidden CXX_VISIBILITY_PRESET hidden
    VISIBILITY_INLINES_HIDDEN YES)
  target_include_directories(maichat_ffplay_hosted PRIVATE
    ../Media ../Media/FfplayCompat
    ${ffplay_ffmpeg_source}/fftools
    ${ffplay_ffmpeg_build} ${ffplay_ffmpeg_build}/install/include)
  target_compile_definitions(maichat_ffplay_hosted PRIVATE SOUNDTOUCH_INTEGER_SAMPLES=1)
  set_source_files_properties(
    ../Media/FfplayCompat/MaiFfplayEntry.c
    ${ffplay_ffmpeg_source}/fftools/cmdutils.c
    ${ffplay_ffmpeg_source}/fftools/opt_common.c
    PROPERTIES INCLUDE_DIRECTORIES ${ffplay_ffmpeg_source})
  target_link_libraries(maichat_ffplay_hosted PRIVATE
    SoundTouch
    ${ffplay_ffmpeg_build}/libavdevice/libavdevice.a
    ${ffplay_ffmpeg_build}/libavfilter/libavfilter.a
    ${ffplay_ffmpeg_build}/libavformat/libavformat.a
    ${ffplay_ffmpeg_build}/libavcodec/libavcodec.a
    ${ffplay_ffmpeg_build}/libswresample/libswresample.a
    ${ffplay_ffmpeg_build}/libswscale/libswscale.a
    ${ffplay_ffmpeg_build}/libavutil/libavutil.a
    ${ffplay_ffmpeg_build}/vendor-install/lib/libdav1d.a
    ${ffplay_ffmpeg_build}/vendor-install/lib/libx264.a
    ${ffplay_ffmpeg_build}/vendor-install/lib/libmp3lame.a
    z "-framework AudioToolbox" "-framework CoreAudio"
    "-framework CoreFoundation"
    "-framework CoreMedia" "-framework CoreVideo" "-framework VideoToolbox")
  target_sources(remote_im_desktop_ui PRIVATE
    src/ui/MaiFfplayVideoDialog.h src/ui/MaiFfplayVideoDialog.cpp
    src/ui/MaiVideoSeekSlider.h src/ui/MaiVideoSeekSlider.cpp
    src/MaiChatTools/DesktopMediaTools.h src/MaiChatTools/DesktopMediaTools.cpp)
  target_include_directories(remote_im_desktop_ui PRIVATE ../Media/FfplayCompat)
  target_link_libraries(remote_im_desktop_ui PRIVATE maichat_ffplay_hosted)
  target_compile_definitions(remote_im_desktop_ui PRIVATE MAICHAT_HAS_FFPLAY=1)
  add_custom_command(TARGET maichat POST_BUILD
    COMMAND ${CMAKE_COMMAND} -E copy_if_different
      $<TARGET_FILE:maichat_ffplay_hosted>
      $<TARGET_BUNDLE_DIR:maichat>/Contents/Frameworks)
  enable_language(OBJCXX)
  add_executable(MaiFfplayHostMacTests ../Media/tests/MaiFfplayHostMacTests.mm)
  target_include_directories(MaiFfplayHostMacTests PRIVATE
    ../Media ../Media/FfplayCompat)
  target_link_libraries(MaiFfplayHostMacTests PRIVATE maichat_ffplay_hosted
    remote_im_desktop_ui maiagent_graphics "-framework AppKit" "-framework QuartzCore")
  add_test(NAME MaiFfplayHostMacTests COMMAND MaiFfplayHostMacTests
    $<TARGET_FILE:maiagent_obs_metal>
    ${CMAKE_CURRENT_BINARY_DIR}/maiagent/Graphics/data
    ${CMAKE_CURRENT_SOURCE_DIR}/../Media/tests/fixtures/ffplay-av-subtitles.mkv)
  add_executable(MaiFfplayCustomInputTests
    ../Media/tests/MaiFfplayCustomInputTests.cpp)
  target_include_directories(MaiFfplayCustomInputTests PRIVATE
    ../Media/FfplayCompat)
  target_link_libraries(MaiFfplayCustomInputTests PRIVATE maichat_ffplay_hosted)
  add_test(NAME MaiFfplayCustomInputTests COMMAND MaiFfplayCustomInputTests
    ${CMAKE_CURRENT_SOURCE_DIR}/../../MaiAgent/Graphics/tests/fixtures/tiny-red.mp4)
  find_program(MAICHAT_FFMPEG_TEST_CLI ffmpeg)
  if(MAICHAT_FFMPEG_TEST_CLI)
    add_executable(MaiFfplayVodPlaybackMacTests
      ../Media/tests/MaiFfplayVodPlaybackMacTests.mm)
    target_include_directories(MaiFfplayVodPlaybackMacTests PRIVATE
      ../Media ../Media/FfplayCompat ../Network)
    target_link_libraries(MaiFfplayVodPlaybackMacTests PRIVATE
      maichat_ffplay_hosted mai_cloud_vod remote_im_desktop_ui
      maiagent_graphics "-framework AppKit" "-framework QuartzCore")
    add_test(NAME MaiFfplayVodPlaybackMacTests COMMAND
      "${Python3_EXECUTABLE}"
      "${CMAKE_CURRENT_SOURCE_DIR}/../Media/tests/run_cloud_vod_ffplay_local_tls.py"
      "$<TARGET_FILE:MaiFfplayVodPlaybackMacTests>"
      "$<TARGET_FILE:maiagent_obs_metal>"
      "${CMAKE_CURRENT_BINARY_DIR}/maiagent/Graphics/data"
      "${MAICHAT_FFMPEG_TEST_CLI}")
  endif()
  add_executable(MaiFfplayVideoDialogTest tests/MaiFfplayVideoDialogTest.cpp)
  target_sources(MaiFfplayVideoDialogTest PRIVATE tests/MaiFfplayVideoDialogTestMac.mm)
  target_compile_definitions(MaiFfplayVideoDialogTest PRIVATE
    MAICHAT_FFPLAY_VIDEO_FIXTURE="${CMAKE_CURRENT_SOURCE_DIR}/../Media/tests/fixtures/ffplay-av-subtitles.mkv"
    MAICHAT_FFPLAY_H264_FIXTURE="${CMAKE_CURRENT_SOURCE_DIR}/../../MaiAgent/Graphics/tests/fixtures/tiny-red.mp4"
    MAICHAT_FFPLAY_AV1_FIXTURE="${CMAKE_CURRENT_SOURCE_DIR}/../../MaiAgent/Graphics/tests/fixtures/tiny-red-av1.webm")
  target_include_directories(MaiFfplayVideoDialogTest PRIVATE ../Media/FfplayCompat)
  target_link_libraries(MaiFfplayVideoDialogTest PRIVATE remote_im_desktop_ui Qt6::Test)
  add_test(NAME MaiFfplayVideoDialogTest COMMAND MaiFfplayVideoDialogTest)
  add_custom_target(maichat_media_effects
    COMMAND ${CMAKE_COMMAND} -E copy_if_different
      ${CMAKE_CURRENT_SOURCE_DIR}/../Media/data/video_conversion.effect
      ${CMAKE_CURRENT_BINARY_DIR}/maiagent/Graphics/data/video_conversion.effect
    DEPENDS maiagent_graphics_data)
  add_dependencies(MaiFfplayVideoDialogTest maiagent_obs_metal maichat_media_effects)
  # 在 Cocoa 下云盘用例同样通过原生播放器渲染真实视频帧。
  add_dependencies(cloud_drive_dialog_test maiagent_obs_metal maichat_media_effects)
  enable_language(OBJC)
  add_executable(MaiGraphicsPresenterMacTests
    ../Media/tests/MaiGraphicsPresenterMacTests.m)
  target_link_libraries(MaiGraphicsPresenterMacTests PRIVATE
    remote_im_desktop_ui maiagent_graphics "-framework AppKit" "-framework QuartzCore")
  add_dependencies(MaiGraphicsPresenterMacTests maiagent_obs_metal maichat_media_effects)
  add_test(NAME MaiGraphicsPresenterMacTests
    COMMAND MaiGraphicsPresenterMacTests $<TARGET_FILE:maiagent_obs_metal>
      ${CMAKE_CURRENT_BINARY_DIR}/maiagent/Graphics/data
      ${CMAKE_CURRENT_SOURCE_DIR}/resources/macos/AppIcon-1024.png
      ${CMAKE_CURRENT_SOURCE_DIR}/../../MaiAgent/Graphics/tests/fixtures/tiny-red.mp4)
  add_executable(MaiGraphicsHlgMacTests ../Media/tests/MaiGraphicsHlgMacTests.mm)
  target_link_libraries(MaiGraphicsHlgMacTests PRIVATE remote_im_desktop_ui maiagent_graphics
    "-framework AppKit" "-framework QuartzCore" "-framework Metal")
  add_dependencies(MaiGraphicsHlgMacTests maiagent_obs_metal maichat_media_effects)
  add_test(NAME MaiGraphicsHlgMacTests COMMAND MaiGraphicsHlgMacTests
    $<TARGET_FILE:maiagent_obs_metal> ${CMAKE_CURRENT_BINARY_DIR}/maiagent/Graphics/data)
endif()

if(WIN32 AND MAICHAT_ENABLE_FFMPEG)
  add_library(maichat_ffplay_hosted SHARED
    ${maichat_ffplay_common_sources}
    ../Media/FfplayCompat/MaiFfplayAudioWindows.cpp)
  add_dependencies(maichat_ffplay_hosted maichat_ffmpeg_build)
  set_target_properties(maichat_ffplay_hosted PROPERTIES
    C_STANDARD 11 C_VISIBILITY_PRESET hidden CXX_VISIBILITY_PRESET hidden
    VISIBILITY_INLINES_HIDDEN YES)
  target_compile_definitions(maichat_ffplay_hosted PRIVATE
    NOMINMAX WIN32_LEAN_AND_MEAN MAI_FFPLAY_HOSTED SOUNDTOUCH_INTEGER_SAMPLES=1)
  target_include_directories(maichat_ffplay_hosted PRIVATE
    ../Media ../Media/FfplayCompat
    ${ffplay_ffmpeg_source}/fftools
    ${MAICHAT_FFMPEG_BUILD_DIR} ${MAICHAT_FFMPEG_BUILD_DIR}/install/include)
  set_source_files_properties(
    ../Media/FfplayCompat/MaiFfplayEntry.c
    ${ffplay_ffmpeg_source}/fftools/cmdutils.c
    ${ffplay_ffmpeg_source}/fftools/opt_common.c
    PROPERTIES INCLUDE_DIRECTORIES ${ffplay_ffmpeg_source})
  target_link_libraries(maichat_ffplay_hosted PRIVATE
    SoundTouch
    maichat_ffmpeg_avdevice maichat_ffmpeg_avfilter maichat_ffmpeg_avformat
    maichat_ffmpeg_avcodec maichat_ffmpeg_swresample maichat_ffmpeg_swscale
    maichat_ffmpeg_avutil ${MAICHAT_MEDIA_CODEC_ARCHIVES}
    winmm psapi ole32 strmiids uuid oleaut32 shlwapi
    gdi32 vfw32 ws2_32 user32 bcrypt)

  target_sources(remote_im_desktop_ui PRIVATE
    src/ui/MaiFfplayVideoDialog.h src/ui/MaiFfplayVideoDialog.cpp
    src/ui/MaiVideoSeekSlider.h src/ui/MaiVideoSeekSlider.cpp
    src/MaiChatTools/DesktopMediaTools.h src/MaiChatTools/DesktopMediaTools.cpp)
  target_include_directories(remote_im_desktop_ui PRIVATE ../Media/FfplayCompat)
  target_link_libraries(remote_im_desktop_ui PRIVATE maichat_ffplay_hosted)
  target_compile_definitions(remote_im_desktop_ui PRIVATE
    MAICHAT_HAS_FFPLAY=1 NOMINMAX WIN32_LEAN_AND_MEAN)

  add_dependencies(maichat maiagent_obs_d3d11)
  add_custom_command(TARGET maichat POST_BUILD
    COMMAND ${CMAKE_COMMAND} -E copy_if_different
      $<TARGET_FILE:maichat_ffplay_hosted>
      $<TARGET_FILE_DIR:maichat>
    COMMAND ${CMAKE_COMMAND} -E copy_if_different
      $<TARGET_FILE:maiagent_graphics>
      $<TARGET_FILE_DIR:maichat>
    COMMAND ${CMAKE_COMMAND} -E copy_if_different
      $<TARGET_FILE:maiagent_obs_d3d11>
      $<TARGET_FILE_DIR:maichat>
    COMMAND ${CMAKE_COMMAND} -E copy_if_different
      $<TARGET_FILE:maiagent_obs_pthreads>
      $<TARGET_FILE_DIR:maichat>
    COMMAND ${CMAKE_COMMAND} -E copy_directory
      ${CMAKE_CURRENT_BINARY_DIR}/maiagent/Graphics/data
      $<TARGET_FILE_DIR:maichat>/MaiAgentGraphics
    COMMAND ${CMAKE_COMMAND} -E copy_if_different
      ${CMAKE_CURRENT_SOURCE_DIR}/../Media/data/video_conversion.effect
      $<TARGET_FILE_DIR:maichat>/MaiAgentGraphics/video_conversion.effect)

  add_executable(MaiFfplayVideoDialogTest tests/MaiFfplayVideoDialogTest.cpp)
  add_custom_target(maichat_ffplay_test_runtime
    COMMAND ${CMAKE_COMMAND} -E make_directory
      $<TARGET_FILE_DIR:MaiFfplayVideoDialogTest>/MaiAgentGraphics
    # Qt Test is a dependency of this executable, independent from the normal App runtime.
    COMMAND ${CMAKE_COMMAND} -E copy_if_different
      $<TARGET_FILE:Qt6::Test>
      $<TARGET_FILE_DIR:MaiFfplayVideoDialogTest>
    COMMAND ${CMAKE_COMMAND} -E copy_if_different
      $<TARGET_FILE:maichat_ffplay_hosted>
      $<TARGET_FILE_DIR:MaiFfplayVideoDialogTest>
    COMMAND ${CMAKE_COMMAND} -E copy_if_different
      $<TARGET_FILE:maiagent_graphics>
      $<TARGET_FILE_DIR:MaiFfplayVideoDialogTest>
    COMMAND ${CMAKE_COMMAND} -E copy_if_different
      $<TARGET_FILE:maiagent_obs_d3d11>
      $<TARGET_FILE_DIR:MaiFfplayVideoDialogTest>
    COMMAND ${CMAKE_COMMAND} -E copy_if_different
      $<TARGET_FILE:maiagent_obs_pthreads>
      $<TARGET_FILE_DIR:MaiFfplayVideoDialogTest>
    COMMAND ${CMAKE_COMMAND} -E copy_directory
      ${CMAKE_CURRENT_BINARY_DIR}/maiagent/Graphics/data
      $<TARGET_FILE_DIR:MaiFfplayVideoDialogTest>/MaiAgentGraphics
    COMMAND ${CMAKE_COMMAND} -E copy_if_different
      ${CMAKE_CURRENT_SOURCE_DIR}/../Media/data/video_conversion.effect
      $<TARGET_FILE_DIR:MaiFfplayVideoDialogTest>/MaiAgentGraphics/video_conversion.effect
    DEPENDS maichat_ffplay_hosted maiagent_graphics
      maiagent_obs_d3d11 maiagent_obs_pthreads)
  add_dependencies(MaiFfplayVideoDialogTest maichat_ffplay_test_runtime)
  target_compile_definitions(MaiFfplayVideoDialogTest PRIVATE
    MAICHAT_FFPLAY_VIDEO_FIXTURE="${CMAKE_CURRENT_SOURCE_DIR}/../Media/tests/fixtures/ffplay-av-subtitles.mkv"
    MAICHAT_FFPLAY_H264_FIXTURE="${CMAKE_CURRENT_SOURCE_DIR}/../../MaiAgent/Graphics/tests/fixtures/tiny-red.mp4"
    MAICHAT_FFPLAY_AV1_FIXTURE="${CMAKE_CURRENT_SOURCE_DIR}/../../MaiAgent/Graphics/tests/fixtures/tiny-red-av1.webm")
  target_include_directories(MaiFfplayVideoDialogTest PRIVATE ../Media/FfplayCompat)
  target_link_libraries(MaiFfplayVideoDialogTest PRIVATE remote_im_desktop_ui Qt6::Test)
  add_test(NAME MaiFfplayVideoDialogTest COMMAND MaiFfplayVideoDialogTest)
  set_tests_properties(MaiFfplayVideoDialogTest PROPERTIES
    PASS_REGULAR_EXPRESSION "Seek to 50([.][0-9]+)?%"
    FAIL_REGULAR_EXPRESSION "Seek to (inf|nan)%")
  add_executable(MaiFfplayWindowsGeometryTest tests/MaiFfplayWindowsGeometryTest.cpp)
  add_dependencies(MaiFfplayWindowsGeometryTest maichat_ffplay_test_runtime)
  target_compile_definitions(MaiFfplayWindowsGeometryTest PRIVATE
    MAICHAT_WINDOWS_VIDEO_FIXTURE="${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures/video-circle-61s.mp4")
  target_include_directories(MaiFfplayWindowsGeometryTest PRIVATE ../Media/FfplayCompat)
  target_link_libraries(MaiFfplayWindowsGeometryTest PRIVATE remote_im_desktop_ui Qt6::Test)
  add_test(NAME MaiFfplayWindowsGeometryTest COMMAND MaiFfplayWindowsGeometryTest)
endif()

if(WIN32)
  # A raw build/bin/maichat.exe must be runnable before anyone starts a GUI
  # smoke test. Missing PE imports otherwise create a system dialog before main().
  if(COMMAND maichat_stage_windows_webrtc)
    maichat_stage_windows_webrtc(maichat)
  endif()
  get_filename_component(maichat_qt_bin "${Qt6_DIR}/../../../bin" ABSOLUTE)
  set(maichat_windeployqt "${maichat_qt_bin}/windeployqt.exe")
  get_filename_component(maichat_linker_bin "${CMAKE_LINKER}" DIRECTORY)
  set(maichat_dumpbin "${maichat_linker_bin}/dumpbin.exe")
  if(NOT EXISTS "${maichat_windeployqt}" OR NOT EXISTS "${maichat_dumpbin}")
    message(FATAL_ERROR "Windows MaiChat runtime verification requires windeployqt and dumpbin")
  endif()
  add_custom_command(TARGET maichat POST_BUILD
    COMMAND "${maichat_windeployqt}" --release --no-translations
      --skip-plugin-types generic,networkinformation,tls
      --dir "$<TARGET_FILE_DIR:maichat>" "$<TARGET_FILE:maichat>"
    COMMAND powershell -NoProfile -ExecutionPolicy Bypass -File
      "${CMAKE_CURRENT_SOURCE_DIR}/scripts/verify-windows-runtime.ps1"
      -AppDir "$<TARGET_FILE_DIR:maichat>" -DumpbinPath "${maichat_dumpbin}"
    VERBATIM)
endif()

if((APPLE AND TARGET maiagent_embedded_fftools) OR
   (WIN32 AND TARGET maichat_ffmpeg_tools))
  add_executable(MaiEmbeddedFfmpegToolsTest tests/MaiEmbeddedFfmpegToolsTest.cpp)
  target_include_directories(MaiEmbeddedFfmpegToolsTest PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/../../MaiAgent/third_party/ffmpeg/fftools
    ${CMAKE_CURRENT_SOURCE_DIR}/../../MaiAgent/third_party/nlohmann)
  target_link_libraries(MaiEmbeddedFfmpegToolsTest PRIVATE maiagent)
  if(APPLE)
    target_link_libraries(MaiEmbeddedFfmpegToolsTest PRIVATE maiagent_embedded_fftools)
  else()
    target_include_directories(MaiEmbeddedFfmpegToolsTest PRIVATE
      ${MAICHAT_FFMPEG_BUILD_DIR}/install/include)
    target_link_libraries(MaiEmbeddedFfmpegToolsTest PRIVATE
      maichat_ffmpeg_tools maichat_image_filter)
  endif()
  add_test(NAME MaiEmbeddedFfmpegToolsTest COMMAND MaiEmbeddedFfmpegToolsTest
    ${CMAKE_CURRENT_SOURCE_DIR}/../../MaiAgent/Graphics/tests/fixtures/tiny-red.mp4)
  add_test(NAME MaiEmbeddedFfmpegHelpSmokeTest COMMAND ${CMAKE_COMMAND}
    "-DHELP_EXECUTABLE=$<TARGET_FILE:MaiEmbeddedFfmpegToolsTest>"
    "-DHELP_EVIDENCE_DIRECTORY=${CMAKE_CURRENT_BINARY_DIR}/ffmpeg-help-evidence"
    -P ${CMAKE_CURRENT_SOURCE_DIR}/scripts/verify-ffmpeg-help.cmake)
endif()

add_executable(pdf_preview_dialog_test tests/PdfPreviewDialogTest.cpp)
target_link_libraries(pdf_preview_dialog_test PRIVATE maichat_pdf_preview Qt6::Test)


if(WIN32 AND MAICHAT_ENABLE_FFMPEG)
  add_executable(desktop_ffmpeg_filter_test tests/DesktopFfmpegFilterTest.cpp)
  target_link_libraries(desktop_ffmpeg_filter_test PRIVATE maichat_image_filter)
endif()
if(WIN32 AND MAICHAT_ENABLE_OPENCV)
  add_executable(desktop_opencv_model_test tests/DesktopOpenCvModelTest.cpp)
  target_link_libraries(desktop_opencv_model_test PRIVATE maichat_image_vision Qt6::Core)
  add_executable(desktop_vision_tools_test
    tests/DesktopVisionToolsTest.cpp resources/resources.qrc)
  target_compile_definitions(desktop_vision_tools_test PRIVATE
    MAICHAT_LENA_PATH="${MAICHAT_OPENCV_SOURCE}/samples/data/lena.jpg")
  target_link_libraries(desktop_vision_tools_test PRIVATE
    maichat_agent Qt6::Widgets Qt6::Test)
  add_executable(desktop_ocr_tools_test
    tests/DesktopOcrToolsTest.cpp resources/resources.qrc)
  target_link_libraries(desktop_ocr_tools_test PRIVATE
    maichat_agent Qt6::Widgets Qt6::Test)
endif()

add_executable(remote_diagnostics_controller_test tests/RemoteDiagnosticsControllerTest.cpp)
target_link_libraries(remote_diagnostics_controller_test PRIVATE remote_im_desktop_app Qt6::Test)
target_compile_definitions(remote_diagnostics_controller_test PRIVATE
  MAICHAT_DIAGNOSTICS_REPORT_FIXTURE="${CMAKE_CURRENT_SOURCE_DIR}/../../tests/fixtures/remote-diagnostics-report.json")

add_executable(attachment_download_evidence_test tests/AttachmentDownloadEvidenceTest.cpp)
target_include_directories(attachment_download_evidence_test PRIVATE
  ${OPENSSL_INCLUDE_DIR} ../../MaiAgent/third_party/openssl/include ../../MaiAgent/third_party/httplib)
target_compile_definitions(attachment_download_evidence_test PRIVATE CPPHTTPLIB_OPENSSL_SUPPORT)
target_link_libraries(attachment_download_evidence_test PRIVATE
  remote_im_core maiagent Qt6::Test ${OPENSSL_SSL_LIBRARY} ${OPENSSL_CRYPTO_LIBRARY})

add_executable(remote_diagnostics_ui_test tests/RemoteDiagnosticsUiTest.cpp)
target_link_libraries(remote_diagnostics_ui_test PRIVATE remote_im_desktop_ui remote_im_desktop_app Qt6::Widgets Qt6::Test)

add_executable(remote_diagnostics_evidence_test tests/RemoteDiagnosticsEvidenceTest.cpp)
target_link_libraries(remote_diagnostics_evidence_test PRIVATE remote_im_core Qt6::Test)

add_executable(remote_diagnostics_protocol_test tests/RemoteDiagnosticsProtocolTest.cpp)
target_link_libraries(remote_diagnostics_protocol_test PRIVATE remote_im_core Qt6::Test)
# 回绝样例是三端共用的同一份文件，测试直接读它，不再各自抄一份提示串。
target_compile_definitions(remote_diagnostics_protocol_test PRIVATE
  MAICHAT_FAILURE_RECEIPT_FIXTURE="${CMAKE_CURRENT_SOURCE_DIR}/../../tests/fixtures/remote-diagnostics-failure-receipts.json")

add_executable(chat_state_test tests/ChatStateTest.cpp)
target_link_libraries(chat_state_test PRIVATE remote_im_core Qt6::Test)

add_executable(fake_remote_im_client_test tests/FakeRemoteIMClientTest.cpp)
target_link_libraries(fake_remote_im_client_test PRIVATE remote_im_core Qt6::Test)

add_executable(tencent_user_sig_generator_test
  tests/TencentUserSigGeneratorTest.cpp
  src/im/TencentUserSigGenerator.h
  src/im/TencentUserSigGenerator.cpp)
target_link_libraries(tencent_user_sig_generator_test PRIVATE remote_im_core Qt6::Test ZLIB::ZLIB)

add_executable(tim_sdk_remote_im_client_test tests/TimSdkRemoteIMClientTest.cpp)
target_link_libraries(tim_sdk_remote_im_client_test PRIVATE remote_im_core Qt6::Test)

add_executable(markdown_renderer_test tests/MarkdownRendererTest.cpp)
target_link_libraries(markdown_renderer_test PRIVATE remote_im_core Qt6::Test)

add_executable(group_automatic_history_test tests/GroupAutomaticHistoryTest.cpp)
target_link_libraries(group_automatic_history_test PRIVATE remote_im_desktop_ui Qt6::Widgets Qt6::Test)
add_test(NAME group_automatic_history_test COMMAND group_automatic_history_test)
set_tests_properties(group_automatic_history_test PROPERTIES ENVIRONMENT "QT_QPA_PLATFORM=offscreen")

# Owned, headless keyset/order regression for ordinary group history.
add_executable(group_history_order_test tests/GroupHistoryOrderTest.cpp)
target_link_libraries(group_history_order_test PRIVATE remote_im_desktop_app Qt6::Test)
add_test(NAME group_history_order_test COMMAND group_history_order_test)

add_executable(local_message_database_test tests/LocalMessageDatabaseTest.cpp)
target_include_directories(local_message_database_test PRIVATE ../../MaiAgent/third_party/sqlite)
target_link_libraries(local_message_database_test PRIVATE remote_im_core mai_sqlite Qt6::Test)

# Logic-only tests never expose a window; they may run with the offscreen plugin.
# Backend integration is a separate consumer; the standalone presentation test
# below deliberately remains free of the Agent/Core dependency.
add_executable(conversation_tool_backend_test tests/ConversationToolBackendTest.cpp)
target_include_directories(conversation_tool_backend_test PRIVATE src)
target_link_libraries(conversation_tool_backend_test PRIVATE maichat_conversation_presentation maiagent Qt6::Widgets Qt6::Test)
add_test(NAME conversation_tool_backend_test COMMAND conversation_tool_backend_test)
set_tests_properties(conversation_tool_backend_test PROPERTIES ENVIRONMENT "QT_QPA_PLATFORM=offscreen")

# Shared IM row contracts run without showing widgets or invoking a real App.
add_executable(conversation_message_view_test tests/ConversationMessageViewTest.cpp)
target_include_directories(conversation_message_view_test PRIVATE src)
target_link_libraries(conversation_message_view_test PRIVATE maichat_conversation_presentation Qt6::Widgets Qt6::Test)
add_test(NAME conversation_message_view_test COMMAND conversation_message_view_test)
set_tests_properties(conversation_message_view_test PROPERTIES ENVIRONMENT "QT_QPA_PLATFORM=offscreen")

# The shared production row is checked through both real Creator source adapters.
add_executable(creator_shared_message_row_test tests/CreatorSharedMessageRowTest.cpp)
target_link_libraries(creator_shared_message_row_test PRIVATE
  remote_im_desktop_ui maichat_agent maichat_conversation_presentation Qt6::Widgets Qt6::Test)
add_test(NAME creator_shared_message_row_test COMMAND creator_shared_message_row_test
  -o "${CMAKE_BINARY_DIR}/creator_shared_message_row_test.txt,txt")
set_tests_properties(creator_shared_message_row_test PROPERTIES ENVIRONMENT "QT_QPA_PLATFORM=offscreen")

add_executable(creator_host_binding_test tests/CreatorHostBindingTest.cpp)
target_link_libraries(creator_host_binding_test PRIVATE
  remote_im_desktop_ui remote_im_desktop_app remote_im_core maichat_agent
  maichat_conversation_presentation Qt6::Widgets Qt6::Test)
add_test(NAME creator_host_binding_test COMMAND creator_host_binding_test
  -o "${CMAKE_BINARY_DIR}/creator_host_binding_test.txt,txt")
set_tests_properties(creator_host_binding_test PROPERTIES ENVIRONMENT "QT_QPA_PLATFORM=offscreen")

add_executable(conversation_history_trigger_test tests/ConversationHistoryTriggerTest.cpp)
target_include_directories(conversation_history_trigger_test PRIVATE src)
target_link_libraries(conversation_history_trigger_test PRIVATE Qt6::Widgets Qt6::Test)
add_test(NAME conversation_history_trigger_test COMMAND conversation_history_trigger_test)
set_tests_properties(conversation_history_trigger_test PROPERTIES ENVIRONMENT "QT_QPA_PLATFORM=offscreen")

add_executable(mobile_model_retry_state_test
  ../MobileAgentAdapter/tests/MaiMobileModelRetryStateTests.cpp
  ../MobileAgentAdapter/MaiMobileModelRetryState.cpp)
target_include_directories(mobile_model_retry_state_test PRIVATE ../MobileAgentAdapter ../../MaiAgent/include)
add_test(NAME mobile_model_retry_state_test COMMAND mobile_model_retry_state_test)

add_executable(remote_im_application_test tests/RemoteIMApplicationTest.cpp)
target_link_libraries(remote_im_application_test PRIVATE remote_im_desktop_app remote_im_core Qt6::Test)

add_executable(maichat_host_tools_test tests/MaiChatHostToolsTest.cpp)
# Use the in-process scripted model to exercise the real send gate without a live account.
target_link_libraries(maichat_host_tools_test PRIVATE remote_im_desktop_app remote_im_core maiagent mai_context_regression_support Qt6::Test)

add_executable(conversation_source_view_test tests/ConversationSourceViewTest.cpp)
# Test the production terminal SVG without embedding the full font bundle.
qt6_add_resources(conversation_source_view_test connector_test_icons
    PREFIX "/maichat/icons" BASE "resources/icons/tabler"
    FILES "resources/icons/tabler/terminal-2.svg"
          "resources/icons/tabler/message-circle.svg"
          "resources/icons/tabler/message-circle-filled.svg")
target_link_libraries(conversation_source_view_test PRIVATE maichat_conversation_presentation mai_sqlite Qt6::Test)
add_test(NAME conversation_source_view_test COMMAND conversation_source_view_test)

add_executable(conversation_protocol_integration_test tests/ConversationProtocolIntegrationTest.cpp)
target_link_libraries(conversation_protocol_integration_test PRIVATE maichat_conversation_presentation maichat_conversation_maiagent maichat_conversation_codex Qt6::Test)
target_include_directories(conversation_protocol_integration_test PRIVATE ../../MaiAgent/include)
target_compile_definitions(conversation_protocol_integration_test PRIVATE MAICHAT_CODEX_MESSAGE_FIXTURE="${CMAKE_CURRENT_SOURCE_DIR}/../Conversation/tests/fixtures/owned_codex_message_events.json")
add_test(NAME conversation_protocol_integration_test COMMAND conversation_protocol_integration_test)

add_executable(desktop_codex_runtime_test tests/DesktopCodexRuntimeTest.cpp)
target_link_libraries(desktop_codex_runtime_test PRIVATE remote_im_desktop_ui Qt6::Test)
target_include_directories(desktop_codex_runtime_test PRIVATE ../../MaiAgent/third_party/httplib)
target_compile_definitions(desktop_codex_runtime_test PRIVATE MAICHAT_CODEX_MESSAGE_FIXTURE="${CMAKE_CURRENT_SOURCE_DIR}/../Conversation/tests/fixtures/owned_codex_message_events.json")
add_test(NAME desktop_codex_runtime_test COMMAND desktop_codex_runtime_test)
add_executable(host_codex_connector_test tests/HostCodexConnectorTest.cpp)
target_link_libraries(host_codex_connector_test PRIVATE maichat_host_connector Qt6::Test)
add_test(NAME host_codex_connector_test COMMAND host_codex_connector_test)

add_executable(desktop_codex_host_tools_test tests/DesktopCodexHostToolsTest.cpp)
add_dependencies(desktop_codex_host_tools_test host_codex_connector_test)
target_link_libraries(desktop_codex_host_tools_test PRIVATE remote_im_desktop_ui Qt6::Test)
# Exercise reconnects with the same local MaiSessionTimeline used by the viewer.
target_include_directories(desktop_codex_host_tools_test PRIVATE ../../MaiAgent/third_party/httplib
  ${OPENSSL_INCLUDE_DIR} ../../MaiAgent/third_party/openssl/include)
add_test(NAME desktop_codex_host_tools_test COMMAND desktop_codex_host_tools_test)

add_executable(login_dialog_test tests/LoginDialogTest.cpp)
if(WIN32)
  add_executable(desktop_service_route_test tests/DesktopServiceRouteTest.cpp)
  target_link_libraries(desktop_service_route_test PRIVATE
    maichat_desktop_service_route Qt6::Test)
  add_test(NAME desktop_service_route_test COMMAND desktop_service_route_test)
endif()
target_link_libraries(login_dialog_test PRIVATE remote_im_desktop_ui remote_im_desktop_app remote_im_core Qt6::Widgets Qt6::Test)
target_link_libraries(login_dialog_test PRIVATE maichat_conversation_protocol maichat_codex_credentials)

add_executable(secure_refresh_token_store_test
  tests/SecureRefreshTokenStoreTest.cpp
  src/auth/SecureRefreshTokenStore.cpp)
target_include_directories(secure_refresh_token_store_test PRIVATE src)
target_link_libraries(secure_refresh_token_store_test PRIVATE Qt6::Core Qt6::Test)
if(APPLE)
  target_link_libraries(secure_refresh_token_store_test PRIVATE
    "-framework Security" "-framework CoreFoundation")
elseif(WIN32)
  target_link_libraries(secure_refresh_token_store_test PRIVATE Advapi32)
endif()


add_executable(app_message_dialog_test tests/AppMessageDialogTest.cpp)
target_link_libraries(app_message_dialog_test PRIVATE remote_im_desktop_ui remote_im_core Qt6::Widgets Qt6::Test)

add_executable(message_notification_test tests/MessageNotificationTest.cpp)
target_link_libraries(message_notification_test PRIVATE remote_im_core Qt6::Test)

# 视觉自检程序：手工跑起来截图用，不进 ctest。
add_executable(agent_page_visual_probe tests/AgentPageVisualProbe.cpp)
target_link_libraries(agent_page_visual_probe PRIVATE remote_im_desktop_ui remote_im_desktop_app
  remote_im_core maichat_agent maichat_markdown Qt6::Widgets Qt6::Test)

add_executable(im_markdown_visual_probe tests/ImMarkdownVisualProbe.cpp)
target_compile_definitions(im_markdown_visual_probe PRIVATE MAICHAT_TEST_FONTS_DIR="${CMAKE_CURRENT_SOURCE_DIR}/../Presentation/fonts")
target_link_libraries(im_markdown_visual_probe PRIVATE remote_im_desktop_ui remote_im_desktop_app
  remote_im_core maichat_markdown Qt6::Widgets Qt6::Test)

# Visual probes load the product code face even though they bypass product main.
foreach(probe agent_page_visual_probe im_markdown_visual_probe)
  target_compile_definitions(${probe} PRIVATE
    MAICHAT_CODE_FONT_FILE="${CMAKE_CURRENT_SOURCE_DIR}/../Resources/fonts/SarasaFixedSC-Regular.ttf")
endforeach()

add_executable(im_stress_probe tests/ImStressProbe.cpp)
target_link_libraries(im_stress_probe PRIVATE remote_im_desktop_ui remote_im_desktop_app
  remote_im_core maichat_markdown Qt6::Widgets Qt6::Test)

add_executable(markdown_text_probe tests/MarkdownTextProbe.cpp)
target_link_libraries(markdown_text_probe PRIVATE maichat_markdown Qt6::Widgets)

add_executable(markdown_visual_probe tests/MarkdownVisualProbe.cpp)
target_link_libraries(markdown_visual_probe PRIVATE maichat_markdown Qt6::Widgets)

add_executable(quote_visual_probe tests/QuoteVisualProbe.cpp)
target_link_libraries(quote_visual_probe PRIVATE remote_im_desktop_ui remote_im_desktop_app remote_im_core Qt6::Widgets)

add_executable(message_quote_test tests/MessageQuoteTest.cpp)
target_link_libraries(message_quote_test PRIVATE remote_im_core Qt6::Test)

add_executable(broadcast_dialog_test tests/BroadcastDialogTest.cpp)
target_link_libraries(broadcast_dialog_test PRIVATE remote_im_desktop_ui remote_im_desktop_app remote_im_core Qt6::Widgets Qt6::Test)

add_executable(app_text_input_dialog_test tests/AppTextInputDialogTest.cpp)
target_link_libraries(app_text_input_dialog_test PRIVATE remote_im_desktop_ui remote_im_core Qt6::Widgets Qt6::Test)

add_executable(file_preview_dialog_test tests/FilePreviewDialogTest.cpp)
target_link_libraries(file_preview_dialog_test PRIVATE remote_im_desktop_ui remote_im_core Qt6::Widgets Qt6::Test)

add_executable(add_contact_dialog_test tests/AddContactDialogTest.cpp)
target_link_libraries(add_contact_dialog_test PRIVATE remote_im_desktop_ui remote_im_desktop_app remote_im_core Qt6::Widgets Qt6::Test)
target_compile_definitions(add_contact_dialog_test PRIVATE
  MAICHAT_FRIEND_QR_FIXTURE="${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures/maichat-friend-qr.png")

if(WIN32)
  # This synthetic test includes the implementation for COM injection.
  add_executable(desktop_microphone_win_test tests/DesktopMicrophoneWinTest.cpp)
  target_include_directories(desktop_microphone_win_test PRIVATE src)
  target_link_libraries(desktop_microphone_win_test PRIVATE Qt6::Core ole32)
  add_test(NAME desktop_microphone_win_test COMMAND desktop_microphone_win_test)
endif()
add_executable(desktop_voice_input_test tests/DesktopVoiceInputTest.cpp)
target_link_libraries(desktop_voice_input_test PRIVATE remote_im_desktop_ui Qt6::Widgets Qt6::Test)
add_test(NAME desktop_voice_input_test COMMAND desktop_voice_input_test)

add_executable(main_window_layout_test tests/MainWindowLayoutTest.cpp)
target_include_directories(main_window_layout_test PRIVATE ../../MaiAgent/third_party/httplib)
# The isolated ACP fixture instantiates HTTP client templates in this large translation unit.
if(MSVC)
  target_compile_options(main_window_layout_test PRIVATE /bigobj)
endif()
target_link_libraries(main_window_layout_test PRIVATE remote_im_desktop_ui remote_im_desktop_app remote_im_core Qt6::Widgets Qt6::Test)

# Only the legacy regression fixture instantiates the old IM relay.
add_executable(desktop_session_im_bridge_test tests/DesktopSessionImBridgeTest.cpp
  src/agent/DesktopSessionImBridge.h src/agent/DesktopSessionImBridge.cpp)
target_compile_definitions(desktop_session_im_bridge_test PRIVATE
  MAICHAT_SESSION_IM_VIDEO_FIXTURE="${CMAKE_CURRENT_SOURCE_DIR}/../../MaiAgent/Graphics/tests/fixtures/tiny-red.mp4")
target_link_libraries(desktop_session_im_bridge_test PRIVATE
  remote_im_desktop_ui remote_im_desktop_app remote_im_core maichat_agent Qt6::Widgets Qt6::Test)
add_test(NAME desktop_session_im_bridge_test COMMAND desktop_session_im_bridge_test)

add_executable(desktop_session_im_binding_ui_test tests/DesktopSessionImBindingUiTest.cpp)
target_link_libraries(desktop_session_im_binding_ui_test PRIVATE
  remote_im_desktop_ui remote_im_desktop_app remote_im_core maichat_agent Qt6::Widgets Qt6::Test)
add_test(NAME desktop_session_im_binding_ui_test COMMAND desktop_session_im_binding_ui_test)

# Live QA probe uses a throwaway account and an isolated app identity. It is not part of ctest or normal builds.
if(APPLE)
  add_executable(desktop_group_live_probe EXCLUDE_FROM_ALL tests/DesktopGroupLiveProbe.cpp)
  target_link_libraries(desktop_group_live_probe PRIVATE
    remote_im_desktop_ui remote_im_desktop_app remote_im_core Qt6::Widgets)
endif()

add_executable(remote_desktop_signal_test tests/RemoteDesktopSignalTest.cpp)
target_link_libraries(remote_desktop_signal_test PRIVATE remote_im_core Qt6::Test)

add_executable(remote_input_protocol_test tests/RemoteInputProtocolTest.cpp)
target_link_libraries(remote_input_protocol_test PRIVATE remote_im_core Qt6::Test)

add_executable(remote_input_injector_test tests/RemoteInputInjectorTest.cpp)
target_link_libraries(remote_input_injector_test PRIVATE remote_im_core Qt6::Test)

add_executable(remote_input_sender_test tests/RemoteInputSenderTest.cpp)
target_link_libraries(remote_input_sender_test PRIVATE remote_im_core Qt6::Test)

add_executable(secure_desktop_monitor_test tests/SecureDesktopMonitorTest.cpp)
target_link_libraries(secure_desktop_monitor_test PRIVATE remote_im_core Qt6::Test)

add_executable(remote_desktop_auth_test tests/RemoteDesktopAuthTest.cpp)
target_link_libraries(remote_desktop_auth_test PRIVATE remote_im_core Qt6::Test)

add_executable(remote_desktop_session_test tests/RemoteDesktopSessionTest.cpp)
target_link_libraries(remote_desktop_session_test PRIVATE remote_im_core Qt6::Test)

add_executable(remote_desktop_settings_test tests/RemoteDesktopSettingsTest.cpp)
target_link_libraries(remote_desktop_settings_test PRIVATE remote_im_core Qt6::Test)

add_executable(remote_desktop_controller_test tests/RemoteDesktopControllerTest.cpp
  src/ui/RemoteDesktopDeviceDialog.cpp)
target_link_libraries(remote_desktop_controller_test PRIVATE remote_im_desktop_ui Qt6::Widgets Qt6::Test)


add_executable(video_file_metadata_test tests/VideoFileMetadataTest.cpp)
target_link_libraries(video_file_metadata_test PRIVATE remote_im_core Qt6::Test)

add_executable(video_cover_image_test tests/VideoCoverImageTest.cpp)
target_link_libraries(video_cover_image_test PRIVATE remote_im_desktop_app remote_im_core Qt6::Gui Qt6::Test)

add_executable(remote_input_capture_test tests/RemoteInputCaptureTest.cpp)
target_link_libraries(remote_input_capture_test PRIVATE remote_im_desktop_ui remote_im_core Qt6::Widgets Qt6::Test)

add_executable(remote_desktop_ui_test tests/RemoteDesktopUiTest.cpp)
target_link_libraries(remote_desktop_ui_test PRIVATE remote_im_desktop_ui remote_im_core Qt6::Widgets Qt6::Test)

add_executable(message_image_loader_test tests/MessageImageLoaderTest.cpp)
target_link_libraries(message_image_loader_test PRIVATE remote_im_desktop_ui remote_im_desktop_app remote_im_core Qt6::Widgets Qt6::Test)
add_executable(desktop_raster_document_test tests/DesktopRasterDocumentTest.cpp)
target_link_libraries(desktop_raster_document_test PRIVATE
  remote_im_desktop_ui maichat_agent maiagent Qt6::Widgets Qt6::Test)
# The fixture includes DesktopPdfRenderer.cpp once to exercise its private
# document policy; do not add another source copy to this target.
add_test(NAME desktop_raster_document_test COMMAND desktop_raster_document_test
  -o "${CMAKE_CURRENT_BINARY_DIR}/raster-document-qtest.txt,txt")
add_executable(desktop_raster_image_test tests/DesktopRasterImageTest.cpp)
target_link_libraries(desktop_raster_image_test PRIVATE remote_im_desktop_ui Qt6::Test)
add_test(NAME desktop_raster_image_test COMMAND desktop_raster_image_test
  -o "${CMAKE_CURRENT_BINARY_DIR}/raster-presentation-qtest.txt,txt")
add_executable(preview_raster_compatibility_test tests/PreviewRasterCompatibilityTest.cpp)
target_link_libraries(preview_raster_compatibility_test PRIVATE remote_im_desktop_ui Qt6::Test)
add_test(NAME preview_raster_compatibility_test COMMAND preview_raster_compatibility_test
  -o "${CMAKE_CURRENT_BINARY_DIR}/raster-preview-qtest.txt,txt")
if(APPLE AND TARGET maiagent_obs_metal)
  add_executable(mai_graphics_desktop_image_test tests/MaiGraphicsDesktopImageTest.cpp)
  target_link_libraries(mai_graphics_desktop_image_test PRIVATE remote_im_desktop_ui
    remote_im_desktop_app remote_im_core Qt6::Widgets)
endif()

add_executable(message_search_test tests/MessageSearchTest.cpp)
target_link_libraries(message_search_test PRIVATE remote_im_core Qt6::Widgets Qt6::Test)

add_executable(ui_zoom_test tests/UiZoomTest.cpp)
target_compile_definitions(ui_zoom_test PRIVATE MAICHAT_TEST_FONTS_DIR="${CMAKE_CURRENT_SOURCE_DIR}/../Presentation/fonts")
target_compile_definitions(ui_zoom_test PRIVATE MAICHAT_TEST_PRESENTATION_DIR="${CMAKE_CURRENT_SOURCE_DIR}/../Presentation")
target_link_libraries(ui_zoom_test PRIVATE remote_im_desktop_ui remote_im_desktop_app remote_im_core Qt6::Widgets Qt6::Test)

add_executable(performance_log_test tests/PerformanceLogTest.cpp)
target_link_libraries(performance_log_test PRIVATE remote_im_core Qt6::Test)
if(MAICHAT_ENABLE_PORTRAIT)
  add_executable(desktop_portrait_service_test tests/DesktopPortraitServiceTest.cpp)
  if(WIN32)
    # Windows 人像检测沿用产品的 Qt 模型资源；Mac Vision 不读取这两份模型，不能替代此入口验收。
    target_sources(desktop_portrait_service_test PRIVATE resources/resources.qrc)
  endif()
  target_include_directories(desktop_portrait_service_test PRIVATE ../MaiChatTools)
  target_link_libraries(desktop_portrait_service_test PRIVATE maichat_desktop_portrait)
endif()

include(cmake/MaiNativeComponents.cmake)

enable_testing()
if(MSVC AND CMAKE_GENERATOR MATCHES "Ninja")
  add_test(NAME msvc_include_dependencies_test
    COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/tests/MsvcIncludeDependenciesTest.py"
      --cmake "${CMAKE_COMMAND}" --ninja "${CMAKE_MAKE_PROGRAM}" --compiler "${CMAKE_CXX_COMPILER}")
endif()

add_executable(mobile_session_im_test
  ../MobileAgentAdapter/tests/MaiMobileSessionIMTests.cpp
  ../MobileAgentAdapter/MaiMobileSessionIM.cpp)
target_include_directories(mobile_session_im_test PRIVATE
  ../MobileAgentAdapter ../../MaiAgent/include ../../MaiAgent/third_party/nlohmann
  ../../MaiAgent/third_party/sqlite)
target_link_libraries(mobile_session_im_test PRIVATE maiagent mai_session_im mai_im_history mai_sqlite)
add_test(NAME mobile_session_im_test COMMAND mobile_session_im_test)
add_executable(MaiSessionIMRouterTests ../SessionIM/tests/MaiSessionIMRouterTest.cpp)
target_link_libraries(MaiSessionIMRouterTests PRIVATE mai_session_im)
add_test(NAME MaiSessionIMRouterTests COMMAND MaiSessionIMRouterTests)
add_executable(MaiIMHistoryFormatTest ../History/tests/MaiIMHistoryFormatTest.cpp)
target_include_directories(MaiIMHistoryFormatTest PRIVATE ../../MaiAgent/third_party/nlohmann)
target_link_libraries(MaiIMHistoryFormatTest PRIVATE mai_im_history)
add_test(NAME MaiIMHistoryFormatTest COMMAND MaiIMHistoryFormatTest)
add_executable(MaiIMHistorySnapshotTest ../History/tests/MaiIMHistorySnapshotTest.cpp)
target_include_directories(MaiIMHistorySnapshotTest PRIVATE ../../MaiAgent/third_party/sqlite)
target_link_libraries(MaiIMHistorySnapshotTest PRIVATE mai_im_history mai_sqlite)
add_test(NAME MaiIMHistorySnapshotTest COMMAND MaiIMHistorySnapshotTest)
add_executable(MaiContextImportTests ../../MaiAgent/tests/MaiContextImportTests.cpp)
target_include_directories(MaiContextImportTests PRIVATE
  ../../MaiAgent/include ../../MaiAgent/third_party/sqlite)
target_link_libraries(MaiContextImportTests PRIVATE maiagent)
add_test(NAME MaiContextImportTests COMMAND MaiContextImportTests)
add_executable(MaiContextImportPurgeTests ../../MaiAgent/tests/MaiContextImportPurgeTests.cpp)
target_include_directories(MaiContextImportPurgeTests PRIVATE ../../MaiAgent/third_party/sqlite)
target_link_libraries(MaiContextImportPurgeTests PRIVATE maiagent)
add_test(NAME MaiContextImportPurgeTests COMMAND MaiContextImportPurgeTests)
# 共享存储/启动边界的既有回归只链接正式 Core，复用同一缓存，不另建产品后端。
add_library(mai_context_regression_support STATIC ../../MaiAgent/tests/support/MaiFakeModelClient.cpp)
target_include_directories(mai_context_regression_support PUBLIC ../../MaiAgent/tests/support)
target_link_libraries(mai_context_regression_support PUBLIC maiagent)
foreach(context_regression MaiCoreTests MaiRuntimeTests MaiOpenAiSolTests MaiGlm54Tests MaiStoreTests MaiInputQueueTests MaiToolOutputStoreTests
        MaiContextCompactorTests MaiSpecialistNotificationTests MaiSubAgentTests MaiTurnRunnerTests
        MaiContextBuilderImageTests MaiToolLoopTests MaiToolOutputReadTests
        MaiJournalStoreTests MaiJournalRuntimeTests MaiRolloutRuntimeFactsTests MaiModelContextUsageTests
        MaiModelToolCatalogTests MaiToolDiscoveryRuntimeTests MaiToolHelpTests
        MaiUnifiedExecToolTests MaiShellToolTests MaiShellPtyTests MaiExecSessionTests
        MaiRequestBodyRecoveryTests MaiResponsesProtocolTests
        MaiCustomPatchWireTests MaiToolTests MaiPermissionTests MaiEditToolTests MaiApplyPatchToolTests
        MaiFileSearchTests MaiTextFileReaderTests MaiFilePathTests
        MaiSessionMigrationTests MaiSqliteProjectionMutationTests MaiSkillTests MaiSkillRuntimeTests
        MaiSkillInstallerTests MaiSkillDirectoryPublishTests
        MaiCommandScriptTests MaiFileCommandTests MaiInProcessShellToolTests
        MaiRolloutLogTests MaiRolloutPathTests MaiRolloutProjectionTests MaiSessionRecordCodecTests
        MaiCodexStoreSchemaTests MaiLegacySessionReaderTests MaiAppendFileTests)
  add_executable(${context_regression} ../../MaiAgent/tests/${context_regression}.cpp)
  target_include_directories(${context_regression} PRIVATE ../../MaiAgent/third_party/sqlite
    ../../MaiAgent/third_party/nlohmann ../../MaiAgent/third_party/httplib)
  target_link_libraries(${context_regression} PRIVATE maiagent mai_context_regression_support mai_sqlite)
  if(WIN32)
    target_compile_definitions(${context_regression} PRIVATE WIN32_LEAN_AND_MEAN NOMINMAX _CRT_SECURE_NO_WARNINGS)
    target_link_libraries(${context_regression} PRIVATE ws2_32 crypt32)
  endif()
  add_test(NAME ${context_regression} COMMAND ${context_regression})
endforeach()

# Core 存储变更沿既有控制台真实 stdin/stdout 验证，仍复用正式库和当前缓存。
target_include_directories(MaiLegacySessionReaderTests PRIVATE
  ${OPENSSL_INCLUDE_DIR} ../../MaiAgent/third_party/openssl/include)
target_include_directories(MaiModelToolCatalogTests PRIVATE
  ${OPENSSL_INCLUDE_DIR} ../../MaiAgent/third_party/openssl/include)
if(NOT TARGET MaiModelClientTests)
  add_executable(MaiModelClientTests ../../MaiAgent/tests/MaiModelClientTests.cpp)
  target_include_directories(MaiModelClientTests PRIVATE
    ../../MaiAgent/third_party/nlohmann ../../MaiAgent/third_party/httplib)
  target_link_libraries(MaiModelClientTests PRIVATE maiagent)
  # The desktop declares this target when Core's broad test graph is disabled.
  # Keep its owned TLS fixtures enabled with the same pinned OpenSSL as curl;
  # otherwise handshake recovery regressions would not execute in this lane.
  if(TARGET mai_openssl_windows_ssl)
    set(maichat_model_test_ssl mai_openssl_windows_ssl mai_openssl_windows)
  elseif(TARGET mai_openssl_ssl)
    set(maichat_model_test_ssl mai_openssl_ssl mai_openssl_crypto)
  endif()
  if(maichat_model_test_ssl)
    target_compile_definitions(MaiModelClientTests PRIVATE CPPHTTPLIB_OPENSSL_SUPPORT
      MAI_MODEL_CLIENT_TLS_TESTS MAI_AGENT_SOURCE_DIR="${CMAKE_CURRENT_SOURCE_DIR}/../../MaiAgent")
    target_include_directories(MaiModelClientTests PRIVATE
      ${OPENSSL_INCLUDE_DIR} ../../MaiAgent/third_party/openssl/include)
    target_link_libraries(MaiModelClientTests PRIVATE ${maichat_model_test_ssl})
    add_test(NAME MaiModelClientTlsRetryTests COMMAND MaiModelClientTests --tls-retry)
    add_test(NAME MaiModelClientTlsRetryClassificationTests
      COMMAND MaiModelClientTests --tls-retry-classification)
  endif()
  if(WIN32)
    target_compile_definitions(MaiModelClientTests PRIVATE WIN32_LEAN_AND_MEAN NOMINMAX _CRT_SECURE_NO_WARNINGS)
    target_link_libraries(MaiModelClientTests PRIVATE ws2_32 crypt32)
  endif()
  # Keep the normal desktop wrapper's Core protocol gate executable through CTest.
  add_test(NAME MaiModelClientTests COMMAND MaiModelClientTests)
endif()

# Runtime validation of the pinned source SDK, with no native capture or provider calls.
qt6_add_executable(qt_source_runtime_test tests/QtSourceRuntimeTest.cpp)
target_link_libraries(qt_source_runtime_test PRIVATE Qt6::Widgets Qt6::Svg Qt6::Test)
add_test(NAME qt_source_runtime COMMAND qt_source_runtime_test -o "${CMAKE_CURRENT_BINARY_DIR}/qt_source_runtime.txt,txt")
set_tests_properties(qt_source_runtime PROPERTIES TIMEOUT 30)

if(MAICHAT_ENABLE_PORTRAIT)
  add_test(NAME desktop_portrait_service_test COMMAND desktop_portrait_service_test
    "${CMAKE_CURRENT_SOURCE_DIR}/../.." "${MAICHAT_PORTRAIT_ORT_RUNTIME}"
    "${CMAKE_CURRENT_BINARY_DIR}/portrait-service-test-results")
endif()
add_test(NAME markdown_document_test COMMAND markdown_document_test)
add_test(NAME markdown_layout_test COMMAND markdown_layout_test)
add_test(NAME markdown_view_test COMMAND markdown_view_test)
add_test(NAME markdown_label_test COMMAND markdown_label_test)
add_test(NAME agent_controller_test COMMAND agent_controller_test -o "${CMAKE_CURRENT_BINARY_DIR}/agent_controller_test.txt,txt")
add_test(NAME agent_panel_session_test COMMAND agent_panel_session_test -o "${CMAKE_CURRENT_BINARY_DIR}/agent_panel_session_test.txt,txt")

# The real Core recovery loop is observed through the desktop GUI bridge.
add_executable(creator_retry_progress_test tests/CreatorRetryProgressTest.cpp)
set_target_properties(creator_retry_progress_test PROPERTIES AUTOMOC ON)
target_include_directories(creator_retry_progress_test PRIVATE src)
target_link_libraries(creator_retry_progress_test PRIVATE
  remote_im_desktop_ui remote_im_desktop_app remote_im_core maichat_agent
  maichat_markdown Qt6::Widgets Qt6::Test)
add_test(NAME creator_retry_progress_test COMMAND creator_retry_progress_test
  -o "${CMAKE_CURRENT_BINARY_DIR}/creator_retry_progress_test.txt,txt")
add_test(NAME desktop_music_player_dialog_test COMMAND desktop_music_player_dialog_test)
if(TARGET maichat_ffplay_hosted)
  target_compile_definitions(desktop_music_player_dialog_test PRIVATE MAICHAT_HAS_FFPLAY=1)
  add_executable(MaiFfplayAudioSessionTest tests/MaiFfplayAudioSessionTest.cpp)
  target_include_directories(MaiFfplayAudioSessionTest PRIVATE ../Media/FfplayCompat)
  target_link_libraries(MaiFfplayAudioSessionTest PRIVATE maichat_ffplay_hosted Qt6::Test)
  add_test(NAME MaiFfplayAudioSessionTest COMMAND MaiFfplayAudioSessionTest)
endif()
add_test(NAME desktop_pdf_renderer_test COMMAND desktop_pdf_renderer_test)
add_test(NAME pdf_preview_dialog_test COMMAND pdf_preview_dialog_test)
if(WIN32 AND MAICHAT_ENABLE_FFMPEG)
  add_test(NAME desktop_ffmpeg_filter_test COMMAND desktop_ffmpeg_filter_test)
endif()
if(WIN32 AND MAICHAT_ENABLE_OPENCV)
  add_test(NAME desktop_opencv_model_test COMMAND desktop_opencv_model_test
    "${MAICHAT_FACE_MODEL}" "${MAICHAT_PERSON_MODEL}"
    "${MAICHAT_OPENCV_SOURCE}/samples/data/lena.jpg")
  add_test(NAME desktop_vision_tools_test COMMAND desktop_vision_tools_test)
  add_test(NAME desktop_ocr_tools_test COMMAND desktop_ocr_tools_test)
endif()
add_test(NAME performance_log_test COMMAND performance_log_test)
add_test(NAME remote_diagnostics_controller_test COMMAND remote_diagnostics_controller_test)
add_test(NAME attachment_download_evidence_test COMMAND attachment_download_evidence_test -o "${CMAKE_CURRENT_BINARY_DIR}/attachment_download_evidence_test.txt,txt")
add_test(NAME remote_diagnostics_ui_test COMMAND remote_diagnostics_ui_test)
add_test(NAME remote_diagnostics_evidence_test COMMAND remote_diagnostics_evidence_test)
add_test(NAME remote_diagnostics_protocol_test COMMAND remote_diagnostics_protocol_test)
add_test(NAME message_notification_test COMMAND message_notification_test)
add_test(NAME message_quote_test COMMAND message_quote_test)
add_test(NAME broadcast_dialog_test COMMAND broadcast_dialog_test)
add_test(NAME chat_state_test COMMAND chat_state_test)
add_test(NAME fake_remote_im_client_test COMMAND fake_remote_im_client_test)
add_test(NAME tencent_user_sig_generator_test COMMAND tencent_user_sig_generator_test)
add_test(NAME tim_sdk_remote_im_client_test COMMAND tim_sdk_remote_im_client_test)
add_test(NAME markdown_renderer_test COMMAND markdown_renderer_test)
add_test(NAME local_message_database_test COMMAND local_message_database_test -o "${CMAKE_CURRENT_BINARY_DIR}/local_message_database_test.txt,txt")
add_test(NAME remote_im_application_test COMMAND remote_im_application_test)
add_test(NAME maichat_host_tools_test COMMAND maichat_host_tools_test)
add_test(NAME login_dialog_test COMMAND login_dialog_test -o "${CMAKE_CURRENT_BINARY_DIR}/login_dialog_test.txt,txt")
add_test(NAME secure_refresh_token_store_test COMMAND secure_refresh_token_store_test)
add_test(NAME app_message_dialog_test COMMAND app_message_dialog_test)
add_test(NAME app_text_input_dialog_test COMMAND app_text_input_dialog_test)
add_test(NAME file_preview_dialog_test COMMAND file_preview_dialog_test)
add_test(NAME add_contact_dialog_test COMMAND add_contact_dialog_test)
add_test(NAME main_window_layout_test COMMAND main_window_layout_test -o "${CMAKE_CURRENT_BINARY_DIR}/main_window_layout_test.txt,txt")
add_test(NAME remote_desktop_signal_test COMMAND remote_desktop_signal_test)
add_test(NAME remote_input_protocol_test COMMAND remote_input_protocol_test)
add_test(NAME remote_input_injector_test COMMAND remote_input_injector_test)
add_test(NAME remote_input_sender_test COMMAND remote_input_sender_test)
add_test(NAME secure_desktop_monitor_test COMMAND secure_desktop_monitor_test)
add_test(NAME remote_desktop_auth_test COMMAND remote_desktop_auth_test)
add_test(NAME remote_desktop_session_test COMMAND remote_desktop_session_test)
add_test(NAME remote_desktop_settings_test COMMAND remote_desktop_settings_test)
add_test(NAME remote_desktop_controller_test COMMAND remote_desktop_controller_test)
add_test(NAME video_file_metadata_test COMMAND video_file_metadata_test)
add_test(NAME video_cover_image_test COMMAND video_cover_image_test)
add_test(NAME remote_input_capture_test COMMAND remote_input_capture_test)
add_test(NAME remote_desktop_ui_test COMMAND remote_desktop_ui_test)
add_test(NAME message_image_loader_test COMMAND message_image_loader_test)
add_test(NAME message_search_test COMMAND message_search_test)
add_test(NAME ui_zoom_test COMMAND ui_zoom_test -o "${CMAKE_CURRENT_BINARY_DIR}/ui_zoom_test.txt,txt")

add_executable(desktop_password_change_test tests/DesktopPasswordChangeRequestsTest.cpp)
if(APPLE)
  target_sources(desktop_password_change_test PRIVATE tests/DesktopPasswordChangeTestMac.mm)
  target_link_libraries(desktop_password_change_test PRIVATE "-framework AppKit")
endif()
target_link_libraries(desktop_password_change_test PRIVATE
  remote_im_desktop_ui remote_im_desktop_app remote_im_core Qt6::Widgets Qt6::Test)
add_test(NAME desktop_password_change_test COMMAND desktop_password_change_test)

add_executable(desktop_pdf_password_prompt_test tests/DesktopPdfPasswordPromptTest.cpp)
if(APPLE)
  target_sources(desktop_pdf_password_prompt_test PRIVATE tests/DesktopPasswordChangeTestMac.mm)
  target_link_libraries(desktop_pdf_password_prompt_test PRIVATE "-framework AppKit")
endif()
target_link_libraries(desktop_pdf_password_prompt_test PRIVATE
  remote_im_desktop_ui remote_im_desktop_app remote_im_core Qt6::Widgets Qt6::Test)
add_test(NAME desktop_pdf_password_prompt_test COMMAND desktop_pdf_password_prompt_test)

# Import the compiler-probed prefix after dependency projects have loaded their
# compiler metadata, so Ninja tracks headers in every locale.
if(MSVC)
  include("${MAICHAT_QT_PREFIX}/../msvc-showincludes.cmake")
endif()

# 视频时间轴的普通 QWidget 路径；不需要启动解码器或访问用户素材。
add_executable(maichat_video_seek_slider_test tests/MaiVideoSeekSliderTest.cpp
  src/ui/MaiVideoSeekSlider.cpp)
target_include_directories(maichat_video_seek_slider_test PRIVATE src)
target_link_libraries(maichat_video_seek_slider_test PRIVATE Qt6::Widgets Qt6::Test)
add_test(NAME maichat_video_seek_slider_test COMMAND maichat_video_seek_slider_test)

add_test(NAME qt_build_space_preflight_test
  COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/tests/QtBuildSpacePreflightTest.py")

if(APPLE AND MAICHAT_LOCAL_PREVIEW)
  set_target_properties(maichat PROPERTIES
    MACOSX_BUNDLE_GUI_IDENTIFIER "com.kongshang.maichat.preview"
    MACOSX_BUNDLE_BUNDLE_NAME "麦作 本地测试版"
    MACOSX_BUNDLE_INFO_STRING "麦作 本地测试版 ${PROJECT_VERSION}")
endif()

# A real output stamp makes a changed selection dirty in the same Ninja build.
# An order-only target plus a source-tree BYPRODUCT is insufficient when MSVC's
# dependency database reports that header with a different relative spelling.
set(_maichat_presentation_stamp "${CMAKE_CURRENT_BINARY_DIR}/presentation-tokens.stamp")
add_custom_command(OUTPUT "${_maichat_presentation_stamp}"
  COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/../scripts/generate-typography.py" --platform desktop
  COMMAND "${CMAKE_COMMAND}" -E touch "${_maichat_presentation_stamp}"
  BYPRODUCTS "${CMAKE_CURRENT_SOURCE_DIR}/src/markdown/TypographyTokens.h"
  DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/../Presentation/typography.json"
          "${CMAKE_CURRENT_SOURCE_DIR}/../Presentation/appearance.json"
          "${CMAKE_CURRENT_SOURCE_DIR}/../scripts/generate-typography.py"
  VERBATIM)
add_custom_target(maichat_presentation_tokens DEPENDS "${_maichat_presentation_stamp}")

# The generated header is included by UI, Markdown and their ordinary tests.
get_property(_maichat_presentation_consumers DIRECTORY PROPERTY BUILDSYSTEM_TARGETS)
foreach(_consumer IN LISTS _maichat_presentation_consumers)
  if(NOT _consumer STREQUAL "maichat_presentation_tokens")
    add_dependencies(${_consumer} maichat_presentation_tokens)
    get_target_property(_style_sources ${_consumer} SOURCES)
    foreach(_source IN LISTS _style_sources)
      # Keep headless business sources outside this presentation dependency.
      # Tests can include generated constants through ordinary widget headers.
      if(_source STREQUAL "src/main.cpp" OR _source MATCHES "^(src/(ui|agent|markdown)/|tests/).+\\.(cpp|mm)$")
        set_property(SOURCE "${_source}" APPEND PROPERTY OBJECT_DEPENDS "${_maichat_presentation_stamp}")
      endif()
    endforeach()
  endif()
endforeach()

# Validate the completed graph after all product and standalone test targets exist.
include(cmake/VerifyConversationPresentation.cmake)

# 文件作用：把 Android JNI 桥接、图形与媒体代码构建成 App 使用的原生库。
# 编译选项来自 Gradle/NDK；clangd 数据库由真实原生构建生成。
cmake_minimum_required(VERSION 3.22)
project(MaiChatAndroidAgent LANGUAGES C CXX)
set(CMAKE_CXX_STANDARD 17)
set(CMAKE_POSITION_INDEPENDENT_CODE ON)
add_subdirectory(../../../../../../MobileAgentAdapter mobile)
add_library(maichat_agent SHARED MaiAgentJni.cpp MaiChatAuthJni.cpp MaiAccountToolJni.cpp
  MaiMarkdownJni.cpp ../../../../../../Presentation/Markdown/MaiMarkdown.c
  MaiAndroidNetworkRouteJni.cpp
  MaiAppStorageJni.cpp
  MaiRemoteToolEventsJni.cpp
  MaiPdfSecurityJni.cpp
  MaiChatAttachmentDownloadJni.cpp MaiCloudDriveJni.cpp MaiCloudVodJni.cpp MaiGraphicsViewJni.cpp
  MaiSessionSyncJni.cpp MaiVideoCircleJni.cpp
  media/MaiImageDecodeJni.cpp media/MaiFfplayJni.cpp
  media/TencentRealtimeSpeechWebSocketJni.cpp)
target_include_directories(maichat_agent PRIVATE
  ../../../../../../Presentation/Markdown
  ../../../../../../Network
  ../../../../../../Media
  ../../../../../../Portrait
  ../../../../../../Media/FfplayCompat
  ../../../../../../../MaiAgent/third_party/nlohmann
  ../../../../../../../MaiAgent/include)
target_link_libraries(maichat_agent PRIVATE maichat_mobile mai_session_im mai_curl_download mai_md4c
  mai_video_circle_client mai_cloud_drive_client mai_cloud_vod mai_avatar_client CURL::libcurl maichat_ffplay_hosted
  jnigraphics android log)
if(TARGET maiagent_obs_gles)
  add_dependencies(maichat_agent maiagent_obs_gles)
  target_link_libraries(maichat_agent PRIVATE maiagent_graphics)
endif()

# The SDK follows the host release, even for a separately supplied SDK tree.
# Android versionName/versionCode and the native ABI have independent lifetimes.
set(MAIIM_SDK_DIR "${CMAKE_CURRENT_SOURCE_DIR}/../../../../../../MaiIM" CACHE PATH "MaiIM SDK source")
if(DEFINED ENV{MAIIM_SDK_DIR})
  file(TO_CMAKE_PATH "$ENV{MAIIM_SDK_DIR}" MAIIM_SDK_DIR)
endif()
# A missing policy library would also disable ordinary sends in a packaged app.
if(NOT EXISTS "${MAIIM_SDK_DIR}/MaiIM.h" OR NOT EXISTS "${MAIIM_SDK_DIR}/SessionClient.h")
  message(FATAL_ERROR "Use the shared MaiChat/MaiIM source or set MAIIM_SDK_DIR to its SDK directory")
endif()
include("${CMAKE_CURRENT_SOURCE_DIR}/../../../../../../MaiChatVersion.cmake")
add_subdirectory("${MAIIM_SDK_DIR}" maiim)
# MobileAgentAdapter compiles MaiIM::Sessions once into maichat_mobile.
# JNI only needs the public C header, not another copy of the transport.
target_include_directories(maichat_agent PRIVATE "${MAIIM_SDK_DIR}")
get_directory_property(MAIIM_VERSION DIRECTORY "${MAIIM_SDK_DIR}" DEFINITION PROJECT_VERSION)
if(NOT "${MAIIM_VERSION}" STREQUAL "${MAICHAT_RELEASE_VERSION}")
  message(FATAL_ERROR "MaiIM SDK version '${MAIIM_VERSION}' must match MaiChat/VERSION '${MAICHAT_RELEASE_VERSION}'")
endif()
add_library(maichat_maiim SHARED MaiIMJni.cpp)
target_link_libraries(maichat_maiim PRIVATE MaiIM::MaiIM)

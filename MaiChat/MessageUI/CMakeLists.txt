cmake_minimum_required(VERSION 3.20)
if(CMAKE_SOURCE_DIR STREQUAL CMAKE_CURRENT_SOURCE_DIR)
  project(MaiMessageUI LANGUAGES C CXX)
endif()

# Skia 的构建输出目录（见 third_party/skia/UPSTREAM.md 的 gn/ninja 参数）。
set(MAICHAT_SKIA_OUT "" CACHE PATH "Skia ninja output directory")
if(NOT MAICHAT_SKIA_OUT)
  message(FATAL_ERROR "Set MAICHAT_SKIA_OUT to the Skia ninja output directory")
endif()
set(MAICHAT_SKIA_ROOT ${CMAKE_CURRENT_SOURCE_DIR}/../third_party/skia)

set(MAICHAT_MARKDOWN_DIR ${CMAKE_CURRENT_SOURCE_DIR}/../Presentation/Markdown)
set(MAICHAT_MD4C_DIR ${CMAKE_CURRENT_SOURCE_DIR}/../../MaiAgent/third_party/md4c)
add_library(maichat_message_ui STATIC
  MaiMessageUISkiaRenderer.cpp
  MaiMessageUIMarkdown.cpp
  ${MAICHAT_MARKDOWN_DIR}/MaiMarkdown.c
  ${MAICHAT_MD4C_DIR}/md4c.c
  ${MAICHAT_MD4C_DIR}/md4c-html.c
  ${MAICHAT_MD4C_DIR}/entity.c)
target_compile_features(maichat_message_ui PUBLIC cxx_std_20)
target_include_directories(maichat_message_ui PUBLIC ${CMAKE_CURRENT_SOURCE_DIR} ${MAICHAT_SKIA_ROOT} PRIVATE ${MAICHAT_MARKDOWN_DIR} ${MAICHAT_MD4C_DIR})
target_link_directories(maichat_message_ui PUBLIC ${MAICHAT_SKIA_OUT})
target_link_libraries(maichat_message_ui PUBLIC
  skparagraph skshaper skunicode_apple skunicode_core icu_bidi harfbuzz skia skcms)
if(APPLE)
  target_link_libraries(maichat_message_ui PUBLIC
    "-framework CoreText" "-framework CoreGraphics" "-framework CoreFoundation"
    "-framework ApplicationServices" "-framework Metal" "-framework QuartzCore"
    "-framework Foundation" "-framework ImageIO")
endif()

if(BUILD_TESTING)
  add_executable(mai_message_ui_skia_sample tests/MaiMessageUISkiaSample.cpp)
  target_link_libraries(mai_message_ui_skia_sample PRIVATE maichat_message_ui)
endif()

# Shared numeric diagnostics stay below both Core and widget consumers. Keep one
# PerformanceLog singleton without making image preparation depend on IM/SDK.
add_library(maichat_performance_metrics STATIC
  src/diagnostics/PerformanceLog.h
  src/diagnostics/PerformanceLog.cpp)
target_include_directories(maichat_performance_metrics PUBLIC src)
target_link_libraries(maichat_performance_metrics PUBLIC Qt6::Core)

# Zoom, typography refresh and ordinary dialog chrome have no App/controller
# ownership. Markdown is their only project dependency; it never depends back.
add_library(maichat_ui_foundation STATIC
  src/ui/UiZoom.h
  src/ui/UiZoom.cpp
  src/ui/AppTextInputDialog.h
  src/ui/AppTextInputDialog.cpp
  src/ui/AppMessageDialog.h
  src/ui/AppMessageDialog.cpp)
target_include_directories(maichat_ui_foundation PUBLIC src)
target_link_libraries(maichat_ui_foundation PUBLIC Qt6::Widgets maichat_markdown)

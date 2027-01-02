# A real presentation archive shared downward by ordinary IM and Creator.
# Source DTO headers are data only; no App, SDK, controller or Agent runtime is
# linked here. These implementations must not also be compiled into consumers.
add_library(maichat_conversation_presentation STATIC
  src/ui/ConnectorCommandButton.cpp
  src/ui/ConnectorCommandButton.h
  src/ui/SlashCommandDefinitions.h
  src/ui/WorkModePicker.h
  src/ui/CreatorSurface.h
  src/ui/CreatorSurface.cpp
  src/ui/ComposerResizeSplitter.h
  src/ui/ComposerResizeSplitter.cpp
  src/ui/ComposerDictation.h
  src/ui/ComposerTextEdit.h
  src/ui/ComposerTextEdit.cpp
  src/ui/ConversationToolPresentation.h
  src/ui/ConversationToolPresentation.cpp
  src/ui/ConversationMessageView.h
  src/ui/ConversationMessageView.cpp
  src/ui/VoiceMessageButton.h
  src/ui/VoiceMessageButton.cpp
  src/ui/ConversationProtocolPresentation.h
  src/ui/ConversationProtocolPresentation.cpp
  src/ui/ConversationSourceView.h
  src/ui/ConversationSourceView.cpp
  src/ui/ConversationTaskSource.h
  # The task list is a Qt presentation driven by a bound request callback.
  # Both local and remote headers use it without linking an Agent controller.
  src/agent/AgentTaskButton.h
  src/agent/AgentSessionTaskDialog.h
  src/agent/AgentSessionTaskDialog.cpp
  src/ui/DraftAttachmentStrip.h
  src/ui/ConversationMessageActions.h
  src/ui/ConversationMessageActions.cpp
  src/ui/MessageImageLoader.h
  src/ui/MessageImageLoader.cpp
  src/agent/AgentToolGroupWidget.h
  src/agent/AgentToolGroupWidget.cpp
  src/agent/EditedFilesView.h
  src/agent/EditedFilesView.cpp
  src/agent/AgentToolDetailRow.h
  src/agent/AgentToolDetailRow.cpp
  src/agent/RemoteIMToolCardWidget.h
  src/agent/RemoteIMToolCardWidget.cpp)
target_include_directories(maichat_conversation_presentation PUBLIC src)
target_link_libraries(maichat_conversation_presentation
  PUBLIC maichat_conversation_protocol maichat_ui_foundation maichat_markdown Qt6::Widgets Qt6::Concurrent
  PRIVATE maichat_image_presentation maichat_performance_metrics)

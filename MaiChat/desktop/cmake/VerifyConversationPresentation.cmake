# Inspect actual configured targets, including generator-expression link edges.
# Standalone row linkage must remain independent of every App/Agent/SDK host;
# a successful full-App link alone cannot prove this layering contract.
function(maichat_verify_conversation_presentation)
  set(_roots maichat_conversation_presentation maichat_ui_foundation maichat_performance_metrics)
  set(_forbidden maichat remote_im_core remote_im_desktop_app remote_im_desktop_ui maichat_agent maiagent)
  set(_queue ${_roots})
  set(_visited)
  while(_queue)
    list(POP_FRONT _queue _target)
    if(_target IN_LIST _visited)
      continue()
    endif()
    if(_target IN_LIST _forbidden)
      message(FATAL_ERROR "Conversation presentation links upward to forbidden host: ${_target}")
    endif()
    list(APPEND _visited "${_target}")
    foreach(_property LINK_LIBRARIES INTERFACE_LINK_LIBRARIES)
      get_target_property(_links "${_target}" "${_property}")
      if(NOT _links)
        continue()
      endif()
      foreach(_link IN LISTS _links)
        string(TOLOWER "${_link}" _lower)
        if(_lower MATCHES "txliteav|imsdk|tencent|trtc")
          message(FATAL_ERROR "Conversation presentation links an SDK via ${_target}: ${_link}")
        endif()
        # A library file path may contain a directory named "maiagent"; it is
        # not a target edge. Unwrap ordinary target expressions first, and only
        # inspect expression tokens when the value contains no filesystem path.
        set(_candidate "${_link}")
        foreach(_wrapper LINK_ONLY BUILD_INTERFACE INSTALL_INTERFACE TARGET_NAME_IF_EXISTS)
          string(REGEX REPLACE "^\\$<${_wrapper}:(.*)>$" "\\1" _candidate "${_candidate}")
        endforeach()
        if(TARGET "${_candidate}")
          list(APPEND _queue "${_candidate}")
          continue()
        endif()
        if(NOT _candidate MATCHES "^\\$<" OR _candidate MATCHES "[/\\\\]")
          continue()
        endif()
        string(REGEX MATCHALL "[A-Za-z_][A-Za-z0-9_]*(::[A-Za-z_][A-Za-z0-9_]*)?" _tokens "${_candidate}")
        foreach(_dependency IN LISTS _tokens)
          if(TARGET "${_dependency}")
            list(APPEND _queue "${_dependency}")
          endif()
        endforeach()
      endforeach()
    endforeach()
  endwhile()

  # Each implementation has exactly one library owner, even in standalone tests.
  # Otherwise UiZoom preferences/PerformanceLog singleton state can split and
  # archive extraction order can mask duplicate widgets and callbacks.
  set(_owned
    "maichat_performance_metrics|src/diagnostics/PerformanceLog.cpp"
    "maichat_audio_playback|src/ui/DesktopAudioPlayback.cpp"
    "maichat_ui_foundation|src/ui/UiZoom.cpp"
    "maichat_ui_foundation|src/ui/AppMessageDialog.cpp"
    "maichat_conversation_presentation|src/ui/ConversationMessageView.cpp"
    "maichat_conversation_presentation|src/ui/ConversationProtocolPresentation.cpp"
    "maichat_conversation_presentation|src/ui/ConversationSourceView.cpp"
    "maichat_conversation_presentation|src/agent/AgentSessionTaskDialog.cpp"
    "maichat_conversation_presentation|src/ui/ComposerTextEdit.cpp"
    "maichat_conversation_presentation|src/ui/ConversationMessageActions.cpp"
    "maichat_conversation_presentation|src/ui/ConversationToolPresentation.cpp"
    "maichat_conversation_presentation|src/ui/MessageImageLoader.cpp"
    "maichat_conversation_presentation|src/agent/AgentToolGroupWidget.cpp"
    "maichat_conversation_presentation|src/agent/AgentToolDetailRow.cpp"
    "maichat_conversation_presentation|src/agent/RemoteIMToolCardWidget.cpp")
  get_property(_targets DIRECTORY PROPERTY BUILDSYSTEM_TARGETS)
  set(_ownership)
  foreach(_entry IN LISTS _owned)
    string(REPLACE "|" ";" _parts "${_entry}")
    list(GET _parts 0 _expected)
    list(GET _parts 1 _file)
    get_filename_component(_absolute "${_file}" ABSOLUTE)
    set(_owners)
    foreach(_target IN LISTS _targets)
      get_target_property(_sources "${_target}" SOURCES)
      foreach(_source IN LISTS _sources)
        get_filename_component(_candidate "${_source}" ABSOLUTE)
        if(_candidate STREQUAL _absolute)
          list(APPEND _owners "${_target}")
        endif()
      endforeach()
    endforeach()
    if(NOT "${_owners}" STREQUAL "${_expected}")
      message(FATAL_ERROR "Presentation source ${_file} must have one owner ${_expected}; actual: ${_owners}")
    endif()
    string(APPEND _ownership "${_file}: ${_owners}\n")
  endforeach()
  foreach(_host remote_im_desktop_ui maichat_agent)
    get_target_property(_links "${_host}" LINK_LIBRARIES)
    if(NOT maichat_conversation_presentation IN_LIST _links)
      message(FATAL_ERROR "${_host} must depend downward on the shared conversation presentation")
    endif()
  endforeach()
  list(SORT _visited)
  string(REPLACE ";" "\n" _closure "${_visited}")
  file(WRITE "${CMAKE_CURRENT_BINARY_DIR}/conversation-presentation-contract.txt"
    "Forbidden host/SDK closure: none\n\nTransitive target closure:\n${_closure}\n\nSingle source owners:\n${_ownership}")
  list(LENGTH _owned _source_count)
  message(STATUS "Conversation presentation has no App/Agent/SDK dependency and ${_source_count} unique source owners")
endfunction()

maichat_verify_conversation_presentation()

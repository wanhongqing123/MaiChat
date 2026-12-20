#pragma once

#include <string_view>

// IM function declarations shared by the desktop and mobile host adapters.
// Registration stays in platform order. Only the callback and its platform
// resources differ. Account profile and drive tools already share their own
// implementations in MaiAccountTools and MaiCloudDriveTools.
namespace MaiImTools {
struct Definition {
    const char* name;
    const char* description;
    const char* inputSchema;
    bool requiresApproval;
};

inline constexpr Definition listContacts{
    "maichat_list_contacts",
    "List MaiChat contacts. Use query to filter by user ID or display name.",
    R"({"type":"object","properties":{"query":{"type":"string"},"limit":{"type":"integer","minimum":1,"maximum":200})"
    R"(}})",
    false};

inline constexpr Definition listConversations{
    "maichat_list_conversations",
    "List direct MaiChat contact conversations ordered by latest message and unread count. "
    "Group conversations are excluded.",
    R"({"type":"object","properties":{"limit":{"type":"integer","minimum":1,"maximum":200}}})",
    false};

inline constexpr Definition getUnreadSummary{
    "maichat_get_unread_summary",
    "Summarize unread MaiChat messages by contact.",
    R"({"type":"object","properties":{}})",
    false};

inline constexpr Definition getMessages{
    "maichat_get_messages",
    "Read locally persisted direct messages in one MaiChat conversation, newest time and ID first, "
    "including records outside the UI page. Inclusive time bounds; use next_cursor with unchanged filters. "
    "Each page reflects the current local store; local coverage does not establish complete cloud history.",
    R"({"type":"object","properties":{"peer_id":{"type":"string"},"limit":{"type":"integer","minimum":1,)"
    R"("maximum":200},"kind":{"type":"string","enum":["text","image","video","voice","file"]},)"
    R"("direction":{"type":"string","enum":["incoming","outgoing"]},)"
    R"("since_ms":{"oneOf":[{"type":"integer","minimum":0},{"type":"string"}]},)"
    R"("until_ms":{"oneOf":[{"type":"integer","minimum":0},{"type":"string"}]},)"
    R"("cursor":{"type":"string"}},"required":["peer_id"],"additionalProperties":false})",
    false};

inline constexpr Definition searchMessages{
    "maichat_search_messages",
    "Search locally persisted direct-message text across all peers or one peer, including history outside the UI page. "
    "Use inclusive time bounds. Results are newest first. A database error does not mean no matches. "
    "Use next_cursor with unchanged filters to continue; each page reflects the current local store. "
    "Local coverage does not establish complete cloud history.",
    R"({"type":"object","properties":{"query":{"type":"string"},"peer_id":{"type":"string"},)"
    R"("kind":{"type":"string","enum":["text","image","video","voice","file"]},)"
    R"("direction":{"type":"string","enum":["incoming","outgoing"]},)"
    R"("since_ms":{"oneOf":[{"type":"integer","minimum":0},{"type":"string"}]},)"
    R"("until_ms":{"oneOf":[{"type":"integer","minimum":0},{"type":"string"}]},)"
    R"("cursor":{"type":"string"},"limit":{"type":"integer","minimum":1,"maximum":200}},)"
    R"("required":["query"],"additionalProperties":false})",
    false};

inline constexpr Definition sendText{
    "maichat_send_text",
    "Queue a text message to a MaiChat contact. Each send requires explicit user approval.",
    R"({"type":"object","properties":{"peer_id":{"type":"string"},"text":{"type":"string"}},"required":["peer_id",)"
    R"("text"]})",
    true};

inline constexpr Definition sendMedia{
    "maichat_send_media",
    "Send an accessible workspace image or video as a persistent MaiChat message "
    "bubble, or audio/generic files as file cards. Use type=file for PDF, documents, "
    "archives and other ordinary files. Optional caption is kept with the attachment. "
    "Each send requires explicit user approval for the recipient, attachment and caption.",
    R"({"type":"object","properties":{"peer_id":{"type":"string"},"file_path":{"type":"string"},)"
    R"("type":{"type":"string","enum":["image","video","audio","file"]},"caption":{"type":"string"}},)"
    R"("required":["peer_id","file_path","type"],"additionalProperties":false})",
    true};

inline constexpr Definition replyMessage{
    "maichat_reply_message",
    "Queue a quoted text reply to a MaiChat message. Each reply requires explicit user approval.",
    R"({"type":"object","properties":{"peer_id":{"type":"string"},"message_id":{"type":"string"},)"
    R"("text":{"type":"string"}},"required":["peer_id","message_id","text"]})",
    true};

// Match registered tools only. A model cannot turn off the send gate with
// an argument or a change of session policy. Manual UI sends do not use it.
inline constexpr bool isMessageSend(std::string_view name) {
    return name == sendText.name || name == sendMedia.name || name == replyMessage.name ||
           name == "maichat_send_group_text" || name == "maichat_broadcast_text";
}

inline constexpr Definition setNickname{
    "maichat_set_nickname",
    "Set the current MaiChat account nickname to the value requested by the user. "
    "Only use an empty string when the user asks to clear the nickname.",
    R"({"type":"object","properties":{"nickname":{"type":"string","maxLength":32}},"required":["nickname"]})",
    false};

}  // namespace MaiImTools

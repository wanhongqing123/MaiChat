#ifndef MAICHAT_CONVERSATION_MESSAGE_H
#define MAICHAT_CONVERSATION_MESSAGE_H

#include <cstdint>
#include <optional>
#include <string>
#include <vector>

// One value type for the in-process protocol and remote display snapshots.
// Neither a message nor a part is an authorization or an executable request.
enum class MaiConversationRole { User, Assistant, System };
enum class MaiConversationDirection { Incoming, Outgoing };
enum class MaiConversationDelivery { Sending, Sent, Received, Failed };
enum class MaiConversationPartKind { Text, Reasoning, Tool, Image, Audio, Video, File };
enum class MaiConversationToolState { Pending, Running, Completed, Failed, Canceled, Unknown, Declined };

// FC1 public metadata only. These are display paths, never file handles.
struct MaiConversationFileChange {
    std::string path;
    std::string action;
    std::uint64_t additions = 0;
    std::uint64_t deletions = 0;
    std::optional<std::string> oldPath;
};

struct MaiConversationPart {
    std::string id;
    MaiConversationPartKind kind = MaiConversationPartKind::Text;
    std::string text;
    std::string toolName;
    MaiConversationToolState toolState = MaiConversationToolState::Unknown;
    // 媒体引用由来源适配器按当前权限解析；统一协议不向 UI 下发可直接访问的私有路径。
    std::string attachmentId;
    // Original execution facts only. Missing values must never imply success.
    std::optional<double> durationMillis;
    std::optional<int> exitCode;
    // Identifies a read-only snapshot without embedding its output.
    std::string detailRevision;
    std::int64_t createdMillis = 0;
    // A local sampling draft may be painted locally, never replicated.
    bool modelDraft = false;
    std::optional<MaiConversationFileChange> file;
};

struct MaiConversationQuote {
    std::string messageId;
    std::string preview;
    std::string senderId;
};

struct MaiConversationMessage {
    std::string id;
    std::string turnId;
    MaiConversationRole role = MaiConversationRole::Assistant;
    MaiConversationDirection direction = MaiConversationDirection::Incoming;
    MaiConversationDelivery delivery = MaiConversationDelivery::Received;
    std::string senderId;
    std::string recipientId;
    std::int64_t createdMillis = 0;
    std::int64_t completedMillis = 0;
    std::vector<MaiConversationPart> parts;
    std::optional<MaiConversationQuote> quote;
    bool imported = false;
};

#endif

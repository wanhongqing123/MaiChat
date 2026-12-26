#pragma once

#include <cstdint>
#include <functional>
#include <string>

namespace MaiIM {

// A draft can be created before a conversation is selected. Binary custom
// data is length-delimited. No provider identifier or Session address here.
enum class MessageKind { Text, Custom, Image, File };
struct MessageDraft {
    MessageKind kind = MessageKind::Text;
    std::string clientID;
    std::string text;
    std::string data;
    std::string path;
    std::string fileName;
    // Optional application metadata for a single attachment, never a second send.
    std::string cloudCustomData;
    bool captionAbove = false;
};

enum class SendError { InvalidArgument, Unsupported, Unavailable, Rejected, OutcomeUnknown };

struct SendReceipt {
    std::string messageID;
    std::int64_t timestampMillis = 0;
};

// Success means accepted by the provider. A transport ACK, a read receipt
// and a reply from an executing Session are separate events.
struct SendCallback {
    std::function<void(const SendReceipt&)> OnSuccess;
    std::function<void(SendError, const std::string&)> OnError;
};

struct OutgoingMessage {
    MessageDraft message;
    std::string receiver;
    std::string groupID;
};
}

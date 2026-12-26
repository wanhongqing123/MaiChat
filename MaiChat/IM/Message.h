#ifndef MAICHAT_IM_MESSAGE_H
#define MAICHAT_IM_MESSAGE_H

#include <cstdint>
#include <functional>
#include <string>
#include <optional>

namespace IM {

// A draft can be created before a conversation is selected. Binary custom
// data is length-delimited. No provider identifier or Session address here.
enum class MessageKind { Text, Custom, Image, File, Sound, Video };
struct Quote {
    std::string messageID, senderID, digest, kind;
};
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
    std::optional<Quote> quote;
    std::uint32_t duration = 0;
    std::string videoType, snapshotPath, snapshotType;
    std::uint64_t snapshotBytes = 0;
    int snapshotWidth = 0, snapshotHeight = 0;
    // Supplied by the file owner off the UI thread. Local paths never go on the wire.
    std::uint64_t sizeBytes = 0;
    std::string sha256;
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
    std::function<void(std::uint32_t)> OnProgress = {};
};

struct OutgoingMessage {
    MessageDraft message;
    std::string receiver;
    std::string groupID;
};
}

#endif

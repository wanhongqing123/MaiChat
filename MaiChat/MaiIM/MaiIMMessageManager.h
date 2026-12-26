#pragma once

#include "MaiIMMessage.h"
#include <atomic>
#include <memory>
#include <utility>

namespace MaiIM {

// The host binds one authorized adapter before dispatch. There is deliberately
// no fallback callback: even a timeout can mean the peer accepted the message.
class MessageManager final {
public:
    using Transport = std::function<void(const OutgoingMessage&, SendCallback)>;
    explicit MessageManager(Transport transport) : transport_(std::move(transport)) {}

    static MessageDraft CreateTextMessage(std::string text) {
        MessageDraft draft;
        draft.text = std::move(text);
        return draft;
    }
    static MessageDraft CreateCustomMessage(std::string data) {
        MessageDraft draft;
        draft.kind = MessageKind::Custom;
        draft.data = std::move(data);
        return draft;
    }
    static MessageDraft CreateImageMessage(std::string path) {
        MessageDraft draft;
        draft.kind = MessageKind::Image;
        draft.path = std::move(path);
        return draft;
    }
    static MessageDraft CreateFileMessage(std::string path, std::string fileName) {
        MessageDraft draft;
        draft.kind = MessageKind::File;
        draft.path = std::move(path);
        draft.fileName = std::move(fileName);
        return draft;
    }

    // As in V2TIM, set exactly one of receiver and groupID. Adapters must
    // copy any request data needed after they return. Callback copies share
    // a terminal guard even across synchronous errors and late completions.
    void SendMessage(MessageDraft message, std::string receiver, std::string groupID,
                     SendCallback callback) const {
        if (receiver.empty() == groupID.empty() || !valid(message)) {
            if (callback.OnError) callback.OnError(SendError::InvalidArgument, "invalid_message");
            return;
        }
        if (!transport_) {
            if (callback.OnError) callback.OnError(SendError::Unsupported, "unsupported");
            return;
        }
        auto finished = std::make_shared<std::atomic<bool>>(false);
        SendCallback once{
            [finished, success = std::move(callback.OnSuccess)](const SendReceipt& receipt) {
                if (!finished->exchange(true) && success) success(receipt);
            },
            [finished, error = std::move(callback.OnError)](SendError code, const std::string& detail) {
                if (!finished->exchange(true) && error) error(code, detail);
            }};
        transport_({std::move(message), std::move(receiver), std::move(groupID)}, std::move(once));
    }
private:
    static bool valid(const MessageDraft& m) {
        switch (m.kind) {
        case MessageKind::Text:
            return !m.text.empty() && m.data.empty() && m.path.empty() && m.fileName.empty() && m.cloudCustomData.empty();
        case MessageKind::Custom:
            return !m.data.empty() && m.text.empty() && m.path.empty() && m.fileName.empty() && m.cloudCustomData.empty();
        case MessageKind::Image:
            return !m.path.empty() && m.fileName.empty() && m.data.empty();
        case MessageKind::File:
            return !m.path.empty() && !m.fileName.empty() && m.data.empty();
        }
        return false;
    }
    Transport transport_;
};
}

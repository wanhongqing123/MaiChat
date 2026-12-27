#ifndef MAICHAT_IM_IMESSAGEMANAGER_H
#define MAICHAT_IM_IMESSAGEMANAGER_H

#include "Conversation.h"
#include <memory>
#include <mutex>
#include <random>

namespace IM {
// Feature code can create content independently of the login and recipient.
// Provider-specific wire encoding, account state and I/O stay below this API.
class IMessageManager {
public:
    virtual ~IMessageManager() = default;
    virtual void RevokeMessage(const std::string& id,ValueCallback<bool> cb) const { unsupported(cb); }
    virtual std::string SendMessage(MessageDraft draft, std::string receiver, std::string groupID,
                                    SendCallback callback) const = 0;
    virtual bool SupportsReadReceiptsFor(const std::string&) const { return false; }
    virtual void GetHistoryMessageList(const HistoryOption&, ValueCallback<Page<ReceivedMessage>> cb) const {
        unsupported(cb);
    }
    virtual void FindMessages(const std::vector<std::string>&,
                              ValueCallback<std::vector<ReceivedMessage>> cb) const { unsupported(cb); }
    virtual void SendMessageReadReceipts(const std::string&, const std::string&, const std::string&,
                                         ValueCallback<bool> cb) const { unsupported(cb); }
    virtual void GetMessageReadReceipts(const std::vector<std::string>&,
                                        ValueCallback<std::vector<MessageReadReceipt>> cb) const { unsupported(cb); }
    virtual void GetGroupMessageReaders(const std::string&, ValueCallback<GroupMessageReaders> cb) const {
        unsupported(cb);
    }
    // Reuse the operation ID across retries to preserve newer messages.
    virtual void ClearHistory(const std::string&, const std::string&, const std::string&,
                              ValueCallback<bool> cb) const { unsupported(cb); }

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

    static MessageDraft CreateSoundMessage(std::string path, std::uint32_t duration) {
        auto draft = CreateImageMessage(std::move(path));
        draft.kind = MessageKind::Sound;
        draft.duration = duration;
        return draft;
    }
    static MessageDraft CreateVideoMessage(std::string path, std::string type, std::uint32_t duration,
                                           std::string snapshotPath) {
        auto draft = CreateSoundMessage(std::move(path), duration);
        draft.kind = MessageKind::Video;
        draft.videoType = std::move(type);
        draft.snapshotPath = std::move(snapshotPath);
        return draft;
    }
    static MessageDraft CreateQuoteMessage(MessageDraft message, Quote quote) {
        message.quote = std::move(quote);
        return message;
    }

};

// Reusable implementation for providers that take one asynchronous send
// operation. No HTTP details, SDK handles or provider selection in this class.
class MessageManager : public IMessageManager {
public:
    using Transport = std::function<void(const OutgoingMessage&, SendCallback)>;
    explicit MessageManager(Transport transport) : transport_(std::move(transport)) {}
    // Set exactly one of receiver and groupID. Adapters must
    // copy any request data needed after they return. Callback copies share
    // a terminal guard even across synchronous errors and late completions.
    std::string SendMessage(MessageDraft message, std::string receiver, std::string groupID,
                     SendCallback callback) const override {
        if (receiver.empty() == groupID.empty() || !valid(message)) {
            if (callback.OnError) callback.OnError(SendError::InvalidArgument, "invalid_message");
            return {};
        }
        if (!transport_) {
            if (callback.OnError) callback.OnError(SendError::Unsupported, "unsupported");
            return {};
        }
        // Caller-supplied IDs preserve a persisted outbox operation across retries.
        if (message.clientID.empty()) message.clientID = NewMessageID();
        const auto id = message.clientID;
        struct State {
            std::recursive_mutex lock;
            bool finished = false;
            int progress = -1;
        };
        auto state = std::make_shared<State>();
        SendCallback once{
            [state, success = std::move(callback.OnSuccess)](const SendReceipt& receipt) {
                std::lock_guard<std::recursive_mutex> guard(state->lock);
                if (!std::exchange(state->finished, true) && success) success(receipt);
            },
            [state, error = std::move(callback.OnError)](SendError code, const std::string& detail) {
                std::lock_guard<std::recursive_mutex> guard(state->lock);
                if (!std::exchange(state->finished, true) && error) error(code, detail);
            },
            [state, progress = std::move(callback.OnProgress)](std::uint32_t percent) {
                std::lock_guard<std::recursive_mutex> guard(state->lock);
                if (!progress || state->finished || percent > 100 || int(percent) <= state->progress) return;
                state->progress = int(percent);
                progress(percent);
            }};
        transport_({std::move(message), std::move(receiver), std::move(groupID)}, std::move(once));
        return id;
    }
private:
    static std::string NewMessageID() {
        // A transport correlation ID is not an account credential.
        static thread_local std::mt19937_64 generator{std::random_device{}()};
        return std::to_string(generator()) + "-" + std::to_string(generator());
    }
    static bool valid(const MessageDraft& m) {
        if (m.quote && (m.kind != MessageKind::Text || m.quote->senderID.empty() || m.quote->digest.empty()))
            return false;
        switch (m.kind) {
        case MessageKind::Text:
            return !m.text.empty() && m.data.empty() && m.path.empty() && m.fileName.empty() && m.cloudCustomData.empty();
        case MessageKind::Custom:
            return !m.data.empty() && m.text.empty() && m.path.empty() && m.fileName.empty() && m.cloudCustomData.empty();
        case MessageKind::Video:
        case MessageKind::Sound:
            return !m.path.empty() && m.data.empty() && m.duration <= 86400;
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

#endif

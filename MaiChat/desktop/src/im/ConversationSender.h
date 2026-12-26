#pragma once

#include "im/RemoteMessageTransport.h"

// A row has already been persisted by the UI. Build a destination-free
// draft, then dispatch it once to the provider bound to the conversation.
class ConversationSender final {
public:
    explicit ConversationSender(RemoteIMClient& client, MaiIM::MessageManager::Transport transport)
        : client_(client), transport_(std::move(transport)) {}

    void sendMessage(const RemoteIMMessage& row, RemoteIMSendCompletion done,
                     const QString& captionText = {}, const RemoteIMVideoPayload* video = nullptr) const {
        if (row.hasImage + row.hasVideo + row.hasFile > 1 || row.hasVoice ||
            (row.hasVideo && !video) || (row.hasQuote && (row.hasImage || row.hasFile || row.hasVideo)))
            return unsupported(done);


        // Video has a platform-specific cover and metadata. Keep its existing
        // path until both providers can preserve the complete descriptor.
        const bool caption = !captionText.trimmed().isEmpty();
        if (row.hasVideo && !transport_) {
            if (!caption) return client_.sendVideo(row.toUserId, *video, std::move(done));
            return client_.sendVideoWithText(row.toUserId, *video, captionText, row.captionAbove, std::move(done));
        }
        auto draft = row.hasVideo ? Manager::CreateVideoMessage(video->videoPath.toStdString(),
                video->videoType.toStdString(), video->durationSeconds, video->coverPath.toStdString())
            : row.hasImage ? Manager::CreateImageMessage(row.image.localPath.toStdString())
            : row.hasFile ? Manager::CreateFileMessage(row.file.localPath.toStdString(), row.file.fileName.toStdString())
            : Manager::CreateTextMessage(row.text.toStdString());
        // Preview labels are not captions. Only an explicitly supplied
        // caption can be included in the same image/file message.
        if ((row.hasImage || row.hasFile || row.hasVideo) && caption) {
            draft.text = captionText.toStdString();
            draft.captionAbove = row.captionAbove;
        }
        if (row.hasQuote && !row.quote.digest.isEmpty())
            draft = Manager::CreateQuoteMessage(std::move(draft), {row.quote.msgId.toStdString(),
                row.quote.senderId.toStdString(), row.quote.digest.toStdString(), row.quote.kind.toStdString()});
        draft.clientID = row.id.toStdString();
        Manager(transport_ ? transport_ : RemoteMessageTransport::chat(client_)).SendMessage(
            std::move(draft), row.toUserId.toStdString(), {}, RemoteMessageTransport::callbacks(std::move(done)));
    }

    void sendMessage(const RemoteIMGroupMessage& row, RemoteIMSendCompletion done) const {
        auto draft = Manager::CreateTextMessage(row.text.toStdString());
        draft.clientID = row.id.toStdString();
        Manager(transport_ ? transport_ : RemoteMessageTransport::chat(client_)).SendMessage(
            std::move(draft), {}, row.groupId.toStdString(),
            RemoteMessageTransport::callbacks(std::move(done)));
    }

private:
    using Manager = MaiIM::MessageManager;
    static void unsupported(const RemoteIMSendCompletion& done) {
        if (done) done(false, QStringLiteral("当前设备不支持此消息"), {});
    }
    RemoteIMClient& client_;
    Manager::Transport transport_;
};

#pragma once

#include "im/RemoteIMClient.h"
#include "../../../IM/IIMClient.h"

// A row has already been persisted by the UI. Build a destination-free
// draft, then dispatch it once to the provider bound to the conversation.
class ConversationSender final {
public:
    explicit ConversationSender(IM::IIMClient& client) : messages_(client.Messages()) {}

    void sendMessage(const RemoteIMMessage& row, RemoteIMSendCompletion done,
                     const QString& captionText = {}, const RemoteIMVideoPayload* video = nullptr) const {
        const int attachments = row.hasImage + row.hasVideo + row.hasFile + row.hasVoice;
        if (attachments > 1 || (row.hasVoice && (!captionText.isEmpty() || row.voice.durationSeconds <= 0)) ||
            (row.hasVideo && !video) || (row.hasQuote && attachments > 0))
            return unsupported(done);
        const bool caption = !captionText.trimmed().isEmpty();
        auto draft = row.hasVoice ? Manager::CreateSoundMessage(row.voice.localPath.toStdString(), row.voice.durationSeconds)
            : row.hasVideo ? Manager::CreateVideoMessage(video->videoPath.toStdString(),
                video->videoType.toStdString(), video->durationSeconds, video->coverPath.toStdString())
            : row.hasImage ? Manager::CreateImageMessage(row.image.localPath.toStdString())
            : row.hasFile ? Manager::CreateFileMessage(row.file.localPath.toStdString(), row.file.fileName.toStdString())
            : Manager::CreateTextMessage(row.text.toStdString());
        if (row.hasVideo) {
            draft.sizeBytes = video->videoSizeBytes;
            draft.snapshotBytes = video->coverSizeBytes;
            draft.snapshotType = video->coverType.toStdString();
            draft.snapshotWidth = video->coverWidth;
            draft.snapshotHeight = video->coverHeight;
        }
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
        messages_.SendMessage(
            std::move(draft), row.toUserId.toStdString(), {}, callbacks(std::move(done)));
    }

    void sendMessage(const RemoteIMGroupMessage& row, RemoteIMSendCompletion done) const {
        auto draft = Manager::CreateTextMessage(row.text.toStdString());
        draft.clientID = row.id.toStdString();
        messages_.SendMessage(
            std::move(draft), {}, row.groupId.toStdString(),
            callbacks(std::move(done)));
    }

    void sendCustomMessage(const QString& peer, const QString& operation, const QByteArray& bytes,
                           RemoteIMSendCompletion done) const {
        auto draft = Manager::CreateCustomMessage(bytes.toStdString());
        draft.clientID = operation.toStdString();
        messages_.SendMessage(std::move(draft), peer.toStdString(), {}, callbacks(std::move(done)));
    }
private:
    using Manager = IM::IMessageManager;
    static IM::SendCallback callbacks(RemoteIMSendCompletion done) {
        return {
            [done](const IM::SendReceipt& receipt) {
                if (done) done(true, {}, {QString::fromStdString(receipt.messageID), receipt.timestampMillis});
            },
            [done](IM::SendError code, const std::string& detail) {
                if (!done) return;
                const auto error = code == IM::SendError::InvalidArgument ? QStringLiteral("消息或收件人无效")
                    : code == IM::SendError::Unsupported ? QStringLiteral("当前设备不支持此消息")
                    : detail == "outcome_unknown" ? QStringLiteral("发送结果未知")
                    : detail == "message_rejected" ? QStringLiteral("消息未被接受")
                    : QString::fromStdString(detail);
                done(false, error, {});
            }
        };
    }
    static void unsupported(const RemoteIMSendCompletion& done) {
        if (done) done(false, QStringLiteral("当前设备不支持此消息"), {});
    }
    IM::IMessageManager& messages_;
};

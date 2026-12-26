#pragma once

// One dispatch per already queued row. The UI owns its optimistic message,
// while the adapter translates to the installed provider exactly once.
#include "im/RemoteIMClient.h"
#include "../../../MaiIM/MaiIM.h"

class ConversationSender final {
public:
    explicit ConversationSender(RemoteIMClient& client) : client_(client) {}

    void sendMessage(const RemoteIMMessage& row, RemoteIMSendCompletion done,
                     const QString& captionText = {}, const RemoteIMVideoPayload* video = nullptr) const {
        const auto kind = row.hasImage ? "image" : row.hasFile ? "file" : row.hasVideo ? "video" : "text";
        if (maiim_resolve_route("direct", "tencent", kind, 0) != MaiIMTencent ||
            row.hasImage + row.hasVideo + row.hasFile > 1 || row.hasVoice ||
            (row.hasVideo && !video) || (row.hasQuote && (row.hasImage || row.hasFile || row.hasVideo)))
            return unsupported(done);
        const auto& to = row.toUserId;
        // ChatState may put a filename or [image] label in row.text for
        // previews. Only a caller-supplied caption belongs on the wire.
        const bool caption = !captionText.trimmed().isEmpty();
        if (row.hasImage) {
            if (!caption) return client_.sendImage(to, row.image.localPath, std::move(done));
            return client_.sendImageWithText(to, row.image.localPath, captionText, row.captionAbove, std::move(done));
        }
        if (row.hasFile) {
            if (!caption) return client_.sendFile(to, row.file.localPath, row.file.fileName, std::move(done));
            return client_.sendFileWithText(to, row.file.localPath, row.file.fileName, captionText,
                                            row.captionAbove, std::move(done));
        }
        if (row.hasVideo) {
            if (!caption) return client_.sendVideo(to, *video, std::move(done));
            return client_.sendVideoWithText(to, *video, captionText, row.captionAbove, std::move(done));
        }
        client_.sendTextWithQuote(to, row.text, row.quote, row.hasQuote, std::move(done));
    }

    void sendMessage(const RemoteIMGroupMessage& row, RemoteIMSendCompletion done) const {
        if (maiim_resolve_route("group", "tencent", "text", 0) != MaiIMTencent) return unsupported(done);
        client_.sendGroupText(row.groupId, row.text, std::move(done));
    }

    // The authenticated roster supplies the channel. No error callback is
    // allowed to dispatch the same packet again on a different channel.
    template<class NativeSend>
    void sendStudio(MaiIMRoute route, const QString& peer, const QByteArray& frame, const QString& path,
                    const QString& name, RemoteIMCompletion done, NativeSend native) const {
        if (route == MaiIMNative) return native(std::move(done));
        if (route == MaiIMTencent) return client_.sendStudio(peer, frame, path, name, std::move(done));
        if (done) done(false, QStringLiteral("当前设备不支持此消息"));
    }

private:
    static void unsupported(const RemoteIMSendCompletion& done) {
        if (done) done(false, QStringLiteral("当前设备不支持此消息"), {});
    }
    RemoteIMClient& client_;
};

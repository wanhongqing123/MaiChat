#pragma once

#include "im/RemoteIMClient.h"
#include "../../../MaiIM/MaiIMMessageManager.h"

// Translate only at the Qt boundary. The provider retains its own login,
// incoming message processing, attachment uploader and server receipt IDs.
namespace RemoteMessageTransport {
using Manager = MaiIM::MessageManager;
using Kind = MaiIM::MessageKind;

inline MaiIM::SendCallback callbacks(RemoteIMSendCompletion done) {
    return {
        [done](const MaiIM::SendReceipt& receipt) {
            if (done) done(true, {}, {QString::fromStdString(receipt.messageID), receipt.timestampMillis});
        },
        [done](MaiIM::SendError code, const std::string& detail) {
            if (!done) return;
            const auto error = code == MaiIM::SendError::InvalidArgument ? QStringLiteral("消息或收件人无效")
                : code == MaiIM::SendError::Unsupported ? QStringLiteral("当前设备不支持此消息")
                : detail == "outcome_unknown" ? QStringLiteral("发送结果未知")
                : detail == "message_rejected" ? QStringLiteral("消息未被接受")
                : QString::fromStdString(detail);
            done(false, error, {});
        }
    };
}

// The ordinary adapter never accepts a workspace envelope as a chat row.
inline Manager::Transport chat(RemoteIMClient& client) {
    return [&client](const MaiIM::OutgoingMessage& request,
                                                     MaiIM::SendCallback cb) {
        const auto& draft = request.message;
        const bool quoted = draft.quote.has_value();
        RemoteIMQuote quote;
        if (quoted) quote = {QString::fromStdString(draft.quote->messageID), QString::fromStdString(draft.quote->senderID),
                             QString::fromStdString(draft.quote->digest), QString::fromStdString(draft.quote->kind)};
        const bool group = !request.groupID.empty();
        if ((group && (draft.kind != Kind::Text || quoted)) ||
            !draft.cloudCustomData.empty() || (quoted && draft.kind != Kind::Text))
            return cb.OnError(MaiIM::SendError::Unsupported, {});
        auto done = [cb](bool ok, const QString& error, const RemoteIMSendReceipt& receipt) {
            if (ok) cb.OnSuccess({receipt.remoteMessageId.toStdString(), receipt.createdAtMillis});
            else cb.OnError(MaiIM::SendError::OutcomeUnknown, error.toStdString());
        };
        const auto text = QString::fromStdString(draft.text);
        if (group) return client.sendGroupText(QString::fromStdString(request.groupID), text, done);
        const auto to = QString::fromStdString(request.receiver);
        if (draft.kind == Kind::Custom)
            return client.sendCustomMessage(to, QByteArray::fromStdString(draft.data), done);
        if (draft.kind == Kind::Text) return client.sendTextWithQuote(to, text, quote, quoted, done);
        const auto path = QString::fromStdString(draft.path);
        if (draft.kind == Kind::Image) {
            if (text.isEmpty()) return client.sendImage(to, path, done);
            return client.sendImageWithText(to, path, text, draft.captionAbove, done);
        }
        if (draft.kind != Kind::File) return cb.OnError(MaiIM::SendError::Unsupported, {});
        const auto name = QString::fromStdString(draft.fileName);
        if (text.isEmpty()) return client.sendFile(to, path, name, done);
        return client.sendFileWithText(to, path, name, text, draft.captionAbove, done);
    };
}

// Legacy workstations use a custom C2C element or a single file with cloud
// metadata. They must never consume normal friend or group drafts.
inline Manager::Transport legacyStudio(RemoteIMClient& client) {
    return [&client](const MaiIM::OutgoingMessage& request, MaiIM::SendCallback cb) {
        const auto& m = request.message;
        if (request.receiver.empty() || (m.kind != Kind::Custom &&
            (m.kind != Kind::File || m.cloudCustomData.empty())))
            return cb.OnError(MaiIM::SendError::Unsupported, {});
        const auto& data = m.kind == Kind::File ? m.cloudCustomData : m.data;
        client.sendStudio(QString::fromStdString(request.receiver), QByteArray::fromStdString(data),
                          QString::fromStdString(m.path), QString::fromStdString(m.fileName),
                          [cb](bool ok, const QString& error) {
            if (ok) cb.OnSuccess({});
            else cb.OnError(MaiIM::SendError::OutcomeUnknown, error.toStdString());
        });
    };
}
}

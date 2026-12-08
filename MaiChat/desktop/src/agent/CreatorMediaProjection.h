#pragma once

#include <QHash>
#include "MaiMessage.h"
#include "MaiSession.h"
#include "ui/ConversationMessageView.h"

// A bounded, borrowed history-read projection, never another source store.
// Preparation performs all path/receipt/file inspection on the source worker.
struct CreatorPreparedMedia {
    QString messageId;
    RemoteIMMessage message;
    QString partId;
    QStringList sourcePartIds;
    QString canonicalImageKey;
    QString publishCard;
    ConversationMessageView::AttachmentState state =
        ConversationMessageView::AttachmentState::Failed;
};

QHash<QString, CreatorPreparedMedia> prepareCreatorMessageMedia(const MaiMessage& message,
                                                                const MaiSession& session);
CreatorPreparedMedia prepareCreatorMediaPath(const QString& itemId, const QString& partId,
                                             const QString& path, const QString& type,
                                             const QString& caption = {});

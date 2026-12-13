#pragma once

#include "MaiConversationProtocol.h"
#include <QHash>
#include <QJsonObject>
#include <QMap>
#include <QPointer>
#include <QQueue>
#include <QSet>
#include <QTimer>

class DesktopCodexBackend;
class DesktopSessionSyncCoordinator;

// Authenticated desktop owner only. The existing channel owns identity and
// delivery. This adapter holds bounded in-flight projections, never a second
// conversation store or another Codex engine.
class DesktopCodexSyncHost final : public QObject {
public:
    DesktopCodexSyncHost(DesktopSessionSyncCoordinator& sync, DesktopCodexBackend& backend);
    ~DesktopCodexSyncHost() override;
    DesktopCodexBackend* backend() const;
    void publishPresence();
    void disconnected();
    void handle(const QJsonObject& envelope);

private:
    struct Room {
        QString turn;
        QHash<QString, MaiConversationApproval> approvals;
        QHash<QString, MaiConversationQuestion> questions;
        QMap<QString, QJsonObject> dirty;
        QHash<QString, MaiConversationMessage> streaming;
        QSet<QString> liveIds;
        bool opened = false;
    };
    struct Command {
        QJsonObject envelope;
        QJsonObject operation;
        QString room, key, login;
        QByteArray fingerprint;
        bool resuming = false;
    };
    struct Result {
        QByteArray fingerprint;
        QJsonObject value;
    };
    bool valid() const;
    void readNext();
    void flush();
    void finish(const QString& id, const QJsonObject& result);
    void observe(const QString& thread, const QString& kind, const QString& request,
                 const std::vector<MaiConversationEvent>& events);
    DesktopSessionSyncCoordinator& sync_;
    QPointer<DesktopCodexBackend> backend_;
    QHash<QString, Room> rooms_;
    QSet<QString> listed_, dirtyRooms_;
    QQueue<QPair<QString, QString>> history_;
    QString reading_, readingRoom_;
    QHash<QString, Command> pending_;
    QHash<QString, Result> results_;
    QQueue<QString> resultOrder_;
    QTimer flushTimer_, historyTimer_;
    bool publishing_ = false, refresh_ = false;
};

#pragma once
#include "MaiSessionIMRouter.h"
#include <QObject>
#include <QHash>
#include "MaiConversationProtocol.h"

#include <QPointer>
#include <functional>

class RemoteIMApplication;
class DesktopCodexBackend;
class DesktopSessionSyncCoordinator;

// One bridge per authenticated engine. Only explicitly bound, live friend
// traffic is routed. A restored transcript cannot create a binding.
class DesktopCodexImBridge final : public QObject {
public:
    DesktopCodexImBridge(RemoteIMApplication& app, DesktopCodexBackend& backend,
                         std::function<DesktopSessionSyncCoordinator*()> coordinator);
    bool bind(const QString& peer, const QString& thread, QString* error = nullptr);
    void unbind(const QString& peer);
    QString boundSession(const QString& peer) const;
    QHash<QString, QString> bindings() const;
    bool historyPending(const QString&) const {
        return false;
    }

private:
    using Router = MaiSessionIMRouter;
    struct Input {
        quint64 input;
        QString thread, peer, text;
    };
    struct Run {
        Router::Reservation lease;
        QString request, user, turn, assistant, output;
    };
    QPointer<RemoteIMApplication> app_;
    DesktopCodexBackend& backend_;
    Router router_;
    Router::AccountScope scope_;
    QHash<quint64, Input> ingress_;
    QHash<quint64, QString> texts_;
    QHash<QString, Run> active_;
    bool valid() const;
    bool eligible(const QString& peer) const;
    void reset();
    void pump(const QString& thread);
    void observe(const QString& thread, const QString& kind, const QString& request,
                 const std::vector<MaiConversationEvent>& events, const QString& detail);
    void finish(const QString& thread, bool success);
};

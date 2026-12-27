#pragma once

#include "../../../IM/IIMClient.h"
#include "im/RemoteIMClient.h"

// Supplied at process startup, never part of a composer or a history row.
using DesktopChatReply = std::function<void(int, std::string)>;
using DesktopChatPost = std::function<void(std::string, std::string, DesktopChatReply)>;
using DesktopSessionFactory = std::function<std::unique_ptr<IM::SessionTransport>(IM::SessionTransport::Handler)>;

struct DesktopIMBindings {
    DesktopChatPost post;
    DesktopSessionFactory sessions;
    // Login-scoped access to the existing account friendship API.
    std::function<void(std::string,std::string,std::string,DesktopChatReply)> account;
};

// Provider-neutral ingress boundary. The host owns the database transaction,
// contact rules and unread reducer. An ACK must follow that commit.
struct DesktopIMSink {
    using Commit = std::function<void(bool)>;
    std::function<quint64()> generation;
    std::function<bool()> ready;
    std::function<bool()> hasStore;
    std::function<QString()> owner;
    std::function<void(const QList<RemoteIMGroup>&)> directory;
    std::function<void(const QString&, int)> unread;
    std::function<void(const QString&,const QString&,Commit)> recall;
    std::function<void(const RemoteIMMessage&, Commit)> incoming;
    std::function<void(const RemoteIMGroupMessage&, Commit)> group;
    std::function<void(const QString&, const QByteArray&, Commit)> custom;
};

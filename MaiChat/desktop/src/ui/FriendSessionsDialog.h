#pragma once

#include <QString>
class RemoteIMApplication;
class DesktopSessionSyncCoordinator;
class QWidget;

// The caller supplies the IM identity from the selected direct conversation.
void showFriendSessions(QWidget* parent, RemoteIMApplication& app, DesktopSessionSyncCoordinator& sync,
                        const QString& peer, const QString& displayName);

#pragma once
#include "connector/ConnectorTools.h"
class HostCodexConnection;
class HostCodexSource;

// Only the Codex wire adapter knows thread RPCs and dynamicTools.
class HostCodexTools final : public ConnectorTools {
public:
    HostCodexTools(HostCodexConnection*, std::shared_ptr<MaiSharedToolService>, Current, QObject*);
    ~HostCodexTools() override;
private:
    QPointer<HostCodexConnection> host_;
    bool privateRoom(const QString&) const;
    void start(const QJsonObject&, HostCodexSource*);
    void history(QJsonObject args, std::function<void(QJsonObject,QString)> finish);
};

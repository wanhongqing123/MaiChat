#pragma once

#include <QJsonObject>
#include <QJsonArray>
#include <QObject>
#include <memory>
#include <functional>

// ACP transport only. All tools, policy and execution stay in ConnectorTools.
// Destroying a session revokes its in-memory route; nothing is persisted.
class ConnectorMcp final : public QObject {
public:
    using Reply = std::function<void(bool,QString)>;
    using Invoke = std::function<void(QJsonValue,QString,QJsonValue,Reply)>;
    explicit ConnectorMcp(QObject* parent);
    ~ConnectorMcp() override;
    QJsonObject attach(QObject* session, std::function<QJsonArray()> catalog, Invoke invoke,
                       std::function<void(QJsonValue)> cancel);
    void cancelPending(QObject* session);
    void detach(QObject* session);
private:
    struct State;
    std::unique_ptr<State> state_;
};

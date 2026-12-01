// 远端 IM 工具卡：复用现有折叠容器和详情行，只展示数据，不提供工具执行入口。
#pragma once

#include "agent/AgentToolGroupWidget.h"
#include <QHash>
#include <QJsonObject>
#include <functional>

class AgentToolDetailRow;

class RemoteIMToolCardWidget final : public AgentToolGroupWidget {
    Q_OBJECT
public:
    explicit RemoteIMToolCardWidget(const QString& id, QWidget* parent = nullptr);
    void setCard(const QJsonObject& card);
    const QJsonObject& card() const { return card_; }
    std::function<void(bool)> expansionChanged;

protected:
    void disclosureClicked() override;
    void resizeEvent(QResizeEvent* event) override;

private:
    void refreshDetails();
    void refreshSummary();
    QJsonObject card_;
    AgentToolDetailRow* detail_ = nullptr;
    QHash<QString, int> fieldLimits_;
    QString fullTitle_;
};

// 远端 IM 工具卡：复用现有折叠容器和详情行，只展示数据，不提供工具执行入口。
#pragma once

#include "agent/AgentToolGroupWidget.h"
#include <QHash>
#include <QJsonObject>
#include <functional>
#include "ui/ConversationToolPresentation.h"
#include "ui/ConversationMessageActions.h"

class AgentToolDetailRow;

class RemoteIMToolCardWidget final : public AgentToolGroupWidget {
    Q_OBJECT
public:
    explicit RemoteIMToolCardWidget(const QString& id, QWidget* parent = nullptr);
    void setCard(const QJsonObject& card);
    const QJsonObject& card() const { return card_; }
    // Source-neutral field snapshots use the same widgets as captured IM cards.
    // No SDK/thread/token format is required; paging stays with the host.
    void setPresentation(const ConversationToolPresentation& presentation);
    const ConversationToolPresentation& presentation() const {
        return presentation_;
    }
    void setInteractionGuard(std::function<bool()> current);
    void setMessageActions(const ConversationMessageActions::Callbacks& actions);
    std::function<void(const ConversationToolFieldRequest&)> fieldRequested;
    std::function<void(bool)> expansionChanged;

protected:
    void disclosureClicked() override;
    void resizeEvent(QResizeEvent* event) override;

private:
    void refreshDetails();
    void refreshSummary();
    void applyPresentation(const ConversationToolPresentation& presentation);
    QJsonObject card_;
    AgentToolDetailRow* detail_ = nullptr;
    QHash<QString, int> fieldLimits_;
    QString fullTitle_;
    ConversationToolPresentation presentation_;
    std::function<bool()> isCurrent_;
    bool captured_ = true;
};

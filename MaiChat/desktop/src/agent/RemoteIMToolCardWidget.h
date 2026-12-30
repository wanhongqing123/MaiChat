// 远端 IM 工具卡：复用现有折叠容器和详情行，只展示数据，不提供工具执行入口。
#pragma once

#include "agent/AgentToolGroupWidget.h"
#include <QHash>
#include <QVector>
#include <QJsonObject>
#include <functional>
#include "ui/ConversationToolPresentation.h"
#include "ui/ConversationMessageActions.h"
#include "model/RemoteIMToolCardPresentation.h"

class AgentToolDetailRow;

class RemoteIMToolCardWidget final : public AgentToolGroupWidget {
    Q_OBJECT
public:
    explicit RemoteIMToolCardWidget(const QString& id, QWidget* parent = nullptr);
    // Captured IM cards retain local field paging; decoding/formatting belongs
    // to the ordinary source preparation helper, never a QWidget fallback.
    void setPreparedCard(std::shared_ptr<const RemoteIMToolCardPresentation> prepared);
    const QJsonObject& card() const { return card_; }
    // Source-neutral field snapshots use the same widgets as captured IM cards.
    // No SDK/thread/token format is required; paging stays with the host.
    void setPresentation(const ConversationToolPresentation& presentation);
    // A source-projected contiguous run, with one real owner and unique part
    // IDs. Group fields stay lazy while collapsed; no requests occur here.
    bool setPresentations(const QVector<ConversationToolPresentation>& presentations);
    void setExpanded(bool expanded) override;
    const ConversationToolPresentation& presentation() const {
        return presentation_;
    }
    // Membership is available even when the group has never materialized
    // its child rows. Do not force an expansion just to inspect the run.
    bool containsTool(const QString& name) const;
    void setInteractionGuard(std::function<bool()> current);
    void setMessageActions(const ConversationMessageActions::Callbacks& actions);
    std::function<void(const ConversationToolFieldRequest&)> fieldRequested;
    std::function<void(bool)> expansionChanged;
    std::function<void(const QString&, bool)> memberExpansionChanged;

protected:
    void disclosureClicked() override;
    void resizeEvent(QResizeEvent* event) override;

private:
    void refreshDetails();
    void refreshFile();
    QWidget* fileBody_ = nullptr;
    void refreshSummary();
    void applyPresentation(const ConversationToolPresentation& presentation);
    void populateRunDetails(bool materialize = false);
    void configureDetail(AgentToolDetailRow* detail);
    void applyDetail(AgentToolDetailRow* detail, const ConversationToolPresentation& value);
    QJsonObject card_;
    std::shared_ptr<const RemoteIMToolCardPresentation> prepared_;
    AgentToolDetailRow* detail_ = nullptr;
    QHash<QString, int> fieldLimits_;
    QString fullTitle_;
    ConversationToolPresentation presentation_;
    QVector<ConversationToolPresentation> run_;
    QHash<QString, AgentToolDetailRow*> runDetails_;
    ConversationMessageActions::Callbacks messageActions_;
    std::function<bool()> isCurrent_;
    bool captured_ = true;
};

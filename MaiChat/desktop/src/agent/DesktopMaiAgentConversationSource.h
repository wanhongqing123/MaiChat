#pragma once

#include "MaiConversationProtocol.h"
#include "ui/ConversationImageInput.h"
#include "ui/ConversationTaskSource.h"
#include <QHash>
#include <QSet>
#include <QObject>
#include <QPointer>
#include <memory>

class AgentController;
class ConversationSourceView;

// A port on the existing in-process MaiAgent. The controller owns the only
// store, model and worker. The caller supplies an already bound local owner.
// No widget, IM transport or second conversation store lives in the source.
class DesktopMaiAgentConversationSource final : public QObject,
                                                public MaiConversationSource,
                                                public ConversationImageInput,
                                                public ConversationTaskSource {
public:
    DesktopMaiAgentConversationSource(AgentController& controller, std::string account, std::string session);
    ~DesktopMaiAgentConversationSource() override;
    MaiConversationCapabilities capabilities() const override;
    void open(const MaiConversationScope&, EventHandler) override;
    void dispatch(MaiConversationCommand command) override;
    void close() override;
    void dispatchImages(MaiConversationCommand command, QList<QImage> images) override;
    QString preparedImagePath(const std::string& id) const override;
    AgentSessionTaskDialog::Request bindSessionTasks(std::function<void()> changed) override;

private:
    struct Update;
    bool accepts(const MaiConversationScope& scope) const;
    void publish(MaiConversationEventBody body);
    void fail(const std::string& request, const char* code);
    void refresh(const QString& message, bool controls, const QString& finished = {});
    void readHistory(const std::string& request, const MaiConversationHistoryRead&);
    void readTool(const std::string& request, const MaiConversationToolRead&);
    void send(MaiConversationCommand command, QList<QImage> images);
    void showModel(const std::string& request);

    QPointer<AgentController> controller_;
    const std::string account_, session_;
    std::unique_ptr<QObject> observation_;
    MaiConversationScope scope_;
    EventHandler handler_;
    std::uint64_t sequence_ = 0;
    bool ready_ = false;
    std::string turn_;
    QHash<QString, QString> images_;
    QSet<QString> approvals_, questions_;
};

// The explicit local binding does not change the product's default engine.
void bindMaiAgentConversation(ConversationSourceView& view, AgentController& controller, const std::string& account,
                              const std::string& session);

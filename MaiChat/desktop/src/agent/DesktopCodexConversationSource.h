#pragma once
#include "MaiConversationProtocol.h"
#include "ui/ConversationImageInput.h"
#include "ui/ConversationTaskSource.h"
#include <QObject>
#include <QPointer>
#include <QHash>
#include "agent/DesktopCodexRuntime.h"
#include <QByteArray>
#include <QString>
#include <deque>

// Adapter only: authoritative execution/storage stays in the original Codex
// runtime. Private SDK JSON is projected on an existing I/O pool before GUI
// delivery; the presentation consumes only the common typed protocol.
// All methods and event handlers use the constructing host event-loop thread.
// The runtime must belong to that same thread; deleting it makes sends fail.
// open binds an already authenticated account and original native thread ID.
// Delivery overflow fails closed until the owner resynchronizes/reopens the source.
class DesktopCodexConversationSource final : public QObject, public MaiConversationSource,
                                             public ConversationImageInput, public ConversationTaskSource {
    Q_OBJECT
public:
    DesktopCodexConversationSource(DesktopCodexRuntime& runtime, std::string account, std::string nativeThread,
                                   QObject* parent = nullptr);
    ~DesktopCodexConversationSource() override;
    MaiConversationCapabilities capabilities() const override;
    void open(const MaiConversationScope&, EventHandler) override;
    void dispatch(MaiConversationCommand) override;
    void dispatchImages(MaiConversationCommand, QList<QImage>) override;
    QString preparedImagePath(const std::string& id) const override;
    void setImageWorkspace(std::function<QString()> provider) { workspace_ = std::move(provider); }
    void setTaskRequest(AgentSessionTaskDialog::Request request) { taskRequest_ = std::move(request); }
    AgentSessionTaskDialog::Request bindSessionTasks(std::function<void()> changed) override {
        if (!handler_) return {};
        tasksChanged_ = std::move(changed);
        return taskRequest_;
    }
    void notifyTasksChanged() { if (tasksChanged_) tasksChanged_(); }
    // Detaches observation only. Switching a view does not interrupt an Agent.
    void close() override;
    // Account-owned last measurement. A fresh native sample always takes precedence.
    void setLastUsage(const MaiConversationUsage& usage) { lastUsage_ = usage; }

private:
    QPointer<DesktopCodexRuntime> runtime_;
    std::function<QString()> workspace_;
    AgentSessionTaskDialog::Request taskRequest_;
    std::function<void()> tasksChanged_;
    std::string imageRequest_;
    QHash<QString, QString> preparedImages_;
    std::string account_, thread_;
    MaiConversationScope scope_;
    std::optional<MaiConversationUsage> lastUsage_;
    EventHandler handler_;
    std::deque<DesktopCodexFrame> pending_;
    std::size_t pendingBytes_ = 0;
    std::uint64_t activation_ = 0, sequence_ = 0;
    bool parsing_ = false;
    bool deliveryFailed_ = false;
    bool waitingSnapshot_ = false;
    bool historyReady_ = true;
    std::string snapshotRequest_;
    void enqueue(const DesktopCodexFrame&);
    void parseNext();
    void publish(MaiConversationEventBody);
    void requestLiveControls();
};

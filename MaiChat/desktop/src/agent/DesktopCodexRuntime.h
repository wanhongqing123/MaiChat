#pragma once

#include <QObject>
#include <QByteArray>
#include <QJsonObject>
#include <QString>
#include <QStringList>
#include <cstdint>
#include <memory>
#include <map>
#include <deque>
#include <string>

#include "MaiCodexCredentialBridge.h"
#include "MaiConversationProtocol.h"
#include <CodexAgent/Runtime.h>

// One immutable occurrence, shared by the local subscription, history
// archive and sync owner. Each observer retains its own delivery generation.
// Projection is lazy on the existing worker queues; there is no global cache.
class DesktopCodexFrame {
public:
    explicit DesktopCodexFrame(QByteArray bytes);
    qsizetype size() const;
    QJsonObject envelope() const;
    std::vector<MaiConversationEvent> project(const MaiConversationScope& scope) const;

private:
    struct Data;
    std::shared_ptr<Data> data_;
};

// Slice work into turns of the event loop. These are scheduling hints:
// all remaining events stay queued and one large event always makes progress.
template <class Frame>
inline std::vector<Frame> takeCodexBatch(std::deque<Frame>& pending, std::size_t& bytes) {
    std::vector<Frame> result;
    const auto before = bytes;
    while (!pending.empty() && result.size() < 64 && before - bytes < 256 * 1024) {
        bytes -= std::size_t(pending.front().size());
        result.emplace_back(std::move(pending.front()));
        pending.pop_front();
    }
    return result;
}

// Desktop module loading belongs on an existing I/O worker. The loaded module
// keeps the native code resident until all borrowed callback contexts retire.
class DesktopCodexModule {
public:
    using Api = codex_agent::NativeApi;
    static std::shared_ptr<DesktopCodexModule> load(const QString& path, QString* error);
    ~DesktopCodexModule();
    const Api& api() const;
    std::uint64_t capabilities() const;

private:
    DesktopCodexModule();
    struct Data;
    std::unique_ptr<Data> data_;
};

// Native Codex transport below the common conversation source adapter. Methods
// run on the host event-loop thread. Raw events are private backend input, not
// user-facing text or a second authoritative conversation store.
class DesktopCodexRuntime final : public QObject {
    Q_OBJECT
public:
    explicit DesktopCodexRuntime(std::shared_ptr<DesktopCodexModule> module, QObject* parent = nullptr);
    ~DesktopCodexRuntime() override;
    bool start(QJsonObject options, std::shared_ptr<MaiCodexCredentialBridge> credentials);
    using CredentialRoutes = codex_agent::Runtime::CredentialRoutes;
    bool startRouted(QJsonObject options, CredentialRoutes credentials);
    bool supportsModelConfiguration() const;
    // All plain inputs cross this boundary after the caller has checked
    // account, scope and any channel-specific binding or attachment grants.
    enum class Admission { Interactive, IdleOnly };
    bool sendInput(const QString& thread, const QString& request, const MaiConversationSend& input,
                   Admission admission = Admission::Interactive, const QString& expectedTurn = {},
                   const QStringList& resolvedImages = {});
    bool dispatch(const QJsonObject& command);
    int submit(const QJsonObject& command);
    bool supportsHostTools() const;
    bool supportsHistory() const;
    bool supportsQuestions() const;
    bool supportsLiveSnapshot() const;
    bool supportsApprovals() const;
    bool supportsSessionSync() const;
    bool supportsPermissionSettings() const;
    bool supportsToolFields() const;
    // Detach consumers/cancel host acquisition immediately, then poll native
    // shutdown without blocking UI. A view detach must not call this operation;
    // this belongs to the account/runtime owner, not transcript visibility.
    void close();
    static std::size_t pendingShutdownCount();
signals:
    void aboutToInterrupt(const QString& thread);
    void eventReady(const QByteArray& privateBackendEvent);
    void conversationFrame(const DesktopCodexFrame& frame);
    void errorCode(const QString& code);
    void closed();

private:
    struct State;
    std::shared_ptr<State> state_;
    bool closing_ = false;
    void retire(bool notify);
    void receive();
};

#pragma once

#include <QObject>
#include <QByteArray>
#include <QJsonObject>
#include <QString>
#include <cstdint>
#include <memory>
#include <map>
#include <string>

#include "MaiCodexCredentialBridge.h"

// Desktop module loading belongs on an existing I/O worker. The loaded module
// keeps the native code resident until all borrowed callback contexts retire.
class DesktopCodexModule {
public:
    using Event = void (*)(const std::uint8_t*, std::size_t, void*);
    using RoutedCredential = std::int32_t (*)(std::uint64_t, const std::uint8_t*, std::size_t, std::uint32_t,
                                              std::uint8_t*, std::size_t, std::size_t*, void*);
    struct Api {
        std::int32_t (*create)(const std::uint8_t*, std::size_t, Event, void*, MaiCodexCredentialBridge::Callback,
                               void*, std::uint64_t*) = nullptr;
        std::int32_t (*dispatch)(std::uint64_t, const std::uint8_t*, std::size_t) = nullptr;
        std::int32_t (*destroy)(std::uint64_t, std::uint32_t) = nullptr;
        std::int32_t (*createRouted)(const std::uint8_t*, std::size_t, Event, void*, RoutedCredential, void*,
                                     std::uint64_t*) = nullptr;
    };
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
    using CredentialRoutes = std::map<std::string, std::shared_ptr<MaiCodexCredentialBridge>>;
    bool startRouted(QJsonObject options, CredentialRoutes credentials);
    bool supportsModelConfiguration() const;
    bool dispatch(const QJsonObject& command);
    bool supportsHistory() const;
    bool supportsQuestions() const;
    bool supportsLiveSnapshot() const;
    bool supportsApprovals() const;
    bool supportsToolFields() const;
    // Detach consumers/cancel host acquisition immediately, then poll native
    // shutdown without blocking UI. A view detach must not call this operation;
    // this belongs to the account/runtime owner, not transcript visibility.
    void close();
    static std::size_t pendingShutdownCount();
signals:
    void eventReady(const QByteArray& privateBackendEvent);
    void errorCode(const QString& code);
    void closed();

private:
    struct State;
    std::shared_ptr<State> state_;
    bool closing_ = false;
    void retire(bool notify);
    void receive(QByteArray bytes);
    static void nativeEvent(const std::uint8_t*, std::size_t, void*) noexcept;
    static std::int32_t routedCredential(std::uint64_t, const std::uint8_t*, std::size_t, std::uint32_t, std::uint8_t*,
                                         std::size_t, std::size_t*, void*) noexcept;
};

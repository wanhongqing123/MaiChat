#include "agent/DesktopCodexConversationSource.h"
#include "agent/DesktopCodexRuntime.h"
#include "MaiCodexConversationProjection.h"

#include <QFutureWatcher>
#include <QJsonObject>
#include <QThread>
#include <QtConcurrent>
#include <type_traits>

namespace {
QString text(const std::string& value) {
    return QString::fromUtf8(value.data(), qsizetype(value.size()));
}
bool same(const MaiConversationScope& a, const MaiConversationScope& b) {
    return a.generation == b.generation && a.identity.backendId == b.identity.backendId &&
           a.identity.accountId == b.identity.accountId && a.identity.conversationId == b.identity.conversationId;
}
}  // namespace
DesktopCodexConversationSource::DesktopCodexConversationSource(DesktopCodexRuntime& runtime, std::string account,
                                                               std::string nativeThread, QObject* parent)
    : QObject(parent), runtime_(&runtime), account_(std::move(account)), thread_(std::move(nativeThread)) {
    connect(runtime_, &DesktopCodexRuntime::eventReady, this, [this](const QByteArray& value) { enqueue(value); });
    connect(runtime_, &DesktopCodexRuntime::errorCode, this, [this](const QString&) {
        ++activation_;
        deliveryFailed_ = true;
        pending_.clear();
        pendingBytes_ = 0;
        publish(MaiConversationFailure{{}, "source_resync_required", "Backend delivery unavailable"});
    });
}
DesktopCodexConversationSource::~DesktopCodexConversationSource() {
    close();
}
MaiConversationCapabilities DesktopCodexConversationSource::capabilities() const {
    MaiConversationCapabilities result;
    result.send = true;
    result.interrupt = true;
    result.history = runtime_ && runtime_->supportsHistory();
    // Approval/question/tool-detail bindings remain unavailable; never offer
    // controls that silently dispatch to an unrelated MaiAgent/IM source.
    return result;
}
void DesktopCodexConversationSource::open(const MaiConversationScope& scope, EventHandler handler) {
    Q_ASSERT(thread() == QThread::currentThread());
    close();
    if (!scope.generation || scope.identity.backendId != "codex" || scope.identity.accountId != account_ ||
        scope.identity.conversationId != thread_)
        return;
    scope_ = scope;
    handler_ = std::move(handler);
    sequence_ = 0;
    deliveryFailed_ = false;
    publish(capabilities());
}
void DesktopCodexConversationSource::close() {
    Q_ASSERT(thread() == QThread::currentThread());
    ++activation_;
    handler_ = {};
    pending_.clear();
    pendingBytes_ = 0;
}
void DesktopCodexConversationSource::publish(MaiConversationEventBody body) {
    if (handler_) {
        // Copy before invoking: the consumer may close or delete this source.
        auto handler = handler_;
        handler({scope_, ++sequence_, std::move(body)});
    }
}
void DesktopCodexConversationSource::dispatch(MaiConversationCommand command) {
    Q_ASSERT(thread() == QThread::currentThread());
    if (!handler_ || !same(command.scope, scope_) || command.requestId.empty()) return;
    if (deliveryFailed_) {
        publish(MaiConversationFailure{command.requestId, "source_resync_required", "Backend delivery unavailable"});
        return;
    }
    QJsonObject request{{"request_id", text(command.requestId)}, {"thread_id", text(thread_)}};
    bool supported = true;
    std::visit(
        [&](const auto& value) {
            using Body = std::decay_t<decltype(value)>;
            if constexpr (std::is_same_v<Body, MaiConversationSend>) {
                supported = value.attachmentIds.empty() && value.quotedMessageId.empty();
                request.insert("command", "send");
                request.insert("text", text(value.text));
            } else if constexpr (std::is_same_v<Body, MaiConversationInterrupt>) {
                // Current native interrupt is session-wide. A conditional turn stop
                // cannot safely be weakened to stop whichever turn is current.
                supported = value.turnId.empty();
                request.insert("command", "interrupt");
            } else if constexpr (std::is_same_v<Body, MaiConversationHistoryRead>) {
                supported = capabilities().history && value.limit >= 1 && value.limit <= 150;
                request.insert("command", "history");
                request.insert("cursor",
                               value.cursor.empty() ? QJsonValue(QJsonValue::Null) : QJsonValue(text(value.cursor)));
                request.insert("limit", int(value.limit));
            } else {
                supported = false;
            }
        },
        command.body);
    if (!supported) {
        publish(MaiConversationFailure{command.requestId, "not_supported", "Operation unavailable for this source"});
    } else if ((!runtime_ || !runtime_->dispatch(request))) {
        publish(MaiConversationFailure{command.requestId, "not_queued", "Backend request was not queued"});
    }
}
void DesktopCodexConversationSource::enqueue(const QByteArray& bytes) {
    if (!handler_ || deliveryFailed_) return;
    if (bytes.size() < 0 || pendingBytes_ + std::size_t(bytes.size()) > 8 * 1024 * 1024 || pending_.size() >= 128) {
        ++activation_;
        deliveryFailed_ = true;
        pending_.clear();
        pendingBytes_ = 0;
        publish(MaiConversationFailure{{}, "source_resync_required", "Source delivery budget exceeded"});
        return;
    }
    pendingBytes_ += std::size_t(bytes.size());
    pending_.push_back(bytes);
    parseNext();
}
void DesktopCodexConversationSource::parseNext() {
    if (parsing_ || pending_.empty() || !handler_) return;
    parsing_ = true;
    auto bytes = std::move(pending_.front());
    pending_.pop_front();
    pendingBytes_ -= std::size_t(bytes.size());
    const auto scope = scope_;
    const auto activation = activation_;
    auto* watcher = new QFutureWatcher<std::vector<MaiConversationEvent>>(this);
    connect(watcher, &QFutureWatcher<std::vector<MaiConversationEvent>>::finished, this,
            [this, watcher, scope, activation] {
                const auto events = watcher->result();
                watcher->deleteLater();
                parsing_ = false;
                if (activation == activation_ && same(scope, scope_) && handler_) {
                    QPointer<DesktopCodexConversationSource> guard(this);
                    for (const auto& event : events) {
                        if (const auto* failure = std::get_if<MaiConversationFailure>(&event.body);
                            failure && failure->code == "source_resync_required") {
                            ++activation_;
                            deliveryFailed_ = true;
                            pending_.clear();
                            pendingBytes_ = 0;
                        }
                        publish(event.body);
                        if (!guard) return;
                        if (activation != activation_ || !same(scope, scope_) || !handler_) break;
                    }
                }
                parseNext();
            });
    watcher->setFuture(QtConcurrent::run([bytes = std::move(bytes), scope] {
        return maiProjectCodexConversationEvent(scope, std::string_view(bytes.constData(), std::size_t(bytes.size())));
    }));
}

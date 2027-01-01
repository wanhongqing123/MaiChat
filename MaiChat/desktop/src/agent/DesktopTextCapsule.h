// A single ordered queue owns the independent text journal. Capture local
// provider events even while their views are detached; never inspect IM data.
#pragma once

#include "MaiConversationProtocol.h"
#include "../../../Conversation/MaiTextCapsule.h"
#include <QDateTime>
#include <QDir>
#include <QStandardPaths>
#include <QThreadPool>
#include <QPromise>
#include <QFuture>
#include <memory>
#include <optional>

namespace DesktopTextCapsule {
struct Row {
    bool user;
    QString text;
    qint64 created;
    std::string id;
};
using Scope = MaiConversationIdentity;

inline bool local(const Scope& s) {
    return (s.backendId == "codex" || s.backendId == "host-codex" || s.backendId == "host-antigravity") &&
           !s.accountId.empty() && !s.conversationId.empty();
}

inline QThreadPool* queue() {
    static QThreadPool pool;
    static const bool configured = [] { pool.setMaxThreadCount(1); return true; }();
    Q_UNUSED(configured);
    return &pool;
}

inline auto database() {
    const auto root = QStandardPaths::writableLocation(QStandardPaths::AppLocalDataLocation);
    const auto path = QDir(root).filePath("MaiChatTextCapsule.sqlite").toUtf8();
    return std::unique_ptr<sqlite3, decltype(&sqlite3_close)>(
        !root.isEmpty() && QDir().mkpath(root) ? maiCapsuleOpen(path.constData()) : nullptr, sqlite3_close);
}

inline void record(const Scope& scope, const MaiConversationEventBody& body) {
    if (!local(scope)) return;
    QList<Row> rows;
    const auto append = [&](const MaiConversationMessage& message) {
        if (message.id.empty() || message.role == MaiConversationRole::System ||
            message.delivery == MaiConversationDelivery::Failed) return;
        QStringList parts;
        for (const auto& part : message.parts) {
            if (part.kind != MaiConversationPartKind::Text || part.text.empty()) continue;
            parts.append(QString::fromStdString(part.text));
        }
        const auto content = parts.join('\n');
        if (!content.trimmed().isEmpty())
            rows.append({message.role == MaiConversationRole::User, content, message.createdMillis, message.id});
    };
    const auto* page = std::get_if<MaiConversationHistoryResult>(&body);
    if (page) {
        for (const auto& item : page->messages) append(item);
    } else if (const auto* snapshot = std::get_if<MaiConversationLiveSnapshot>(&body)) {
        for (const auto& item : snapshot->messages) append(item);
    } else if (const auto* item = std::get_if<MaiConversationMessage>(&body)) {
        append(*item);
    }
    if (rows.isEmpty()) return;
    queue()->start([scope, rows = std::move(rows), history = page != nullptr] {
        auto db = database();
        if (!db || sqlite3_exec(db.get(), "BEGIN IMMEDIATE", nullptr, nullptr, nullptr) != SQLITE_OK) {
            qWarning("Text capsule database unavailable");
            return;
        }
        for (const auto& row : rows) {
            const auto bytes = row.text.toUtf8();
            if (!maiCapsuleWrite(db.get(), scope.accountId.c_str(), scope.backendId.c_str(),
                    scope.conversationId.c_str(), row.id.c_str(), row.created > 0 ? row.created : QDateTime::currentMSecsSinceEpoch(),
                    row.user ? "user" : "assistant", bytes.constData(), int(bytes.size()), history)) {
                qWarning("Text capsule write failed");
                return; // closing rolls back the batch
            }
        }
        if (sqlite3_exec(db.get(), "COMMIT", nullptr, nullptr, nullptr) != SQLITE_OK)
            qWarning("Text capsule commit failed");
    });
}

inline void erase(const Scope& scope) {
    if (!local(scope)) return;
    queue()->start([scope] {
        auto db = database();
        if (!db || !maiCapsuleErase(db.get(), scope.accountId.c_str(), scope.backendId.c_str(),
                                    scope.conversationId.c_str())) qWarning("Text capsule deletion failed");
    });
}

inline QFuture<std::optional<QList<Row>>> read(const Scope& scope) {
    // Waiting on QtConcurrent::run may execute the read on the waiting thread
    // ahead of earlier writes. A plain promise preserves the queue's FIFO.
    auto job = [scope]() -> std::optional<QList<Row>> {
        auto db = database();
        if (!db || !local(scope)) return std::nullopt;
        std::unique_ptr<sqlite3_stmt, decltype(&sqlite3_finalize)> stmt(
            maiCapsuleRead(db.get(), scope.accountId.c_str(), scope.backendId.c_str(), scope.conversationId.c_str()),
            sqlite3_finalize);
        if (!stmt) return std::nullopt;
        QList<Row> rows;
        int status = SQLITE_OK;
        while ((status = sqlite3_step(stmt.get())) == SQLITE_ROW) {
            const auto stringAt = [&](int column) {
                return QString::fromUtf8(reinterpret_cast<const char*>(sqlite3_column_text(stmt.get(), column)),
                                         sqlite3_column_bytes(stmt.get(), column));
            };
            rows.append({stringAt(0) == "user", stringAt(1), sqlite3_column_int64(stmt.get(), 2), {}});
        }
        if (status != SQLITE_DONE) return std::nullopt;
        return rows;
    };
    auto promise = std::make_shared<QPromise<std::optional<QList<Row>>>>();
    promise->start();
    auto result = promise->future();
    queue()->start([job, promise] {
        promise->addResult(job());
        promise->finish();
    });
    return result;
}
} // namespace DesktopTextCapsule

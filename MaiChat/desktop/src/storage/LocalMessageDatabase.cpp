// 文件作用：桌面端本地数据持久化；LocalMessageDatabase 负责数据库结构与读写，本文件给出其实现。
// 主要入口：isOpen、migrate、loadInto、loadRecentInto。
// 直接依赖：vendored sqlite3、QtCore DTO、PerformanceLog 和 ContactGroups；不加载 Qt SQL 插件。
#include "diagnostics/PerformanceLog.h"
#include "storage/LocalMessageDatabase.h"

#include "model/ContactGroups.h"
#include "model/MessageSearch.h"
#include "model/RemoteIMTimeline.h"

#include <QCryptographicHash>
#include <QDir>
#include <QFileInfo>
#include <QJsonDocument>
#include <QJsonArray>
#include <QJsonObject>
#include <QPair>
#include <QScopeGuard>
#include <QSet>
#include <QStringList>
#include <QThread>
#include <QUuid>
#include <QVariant>
#include <sqlite3.h>
#ifdef Q_OS_WIN
#include <qt_windows.h>
#endif

#include <limits>
#include <utility>

namespace {

// 只适配本库使用的值和单条 SQL。保留原语句/位置绑定顺序，并由析构归还所有 cursor/锁。
// exec() 预读的首行留给 next()，避免 SELECT COUNT/EXISTS 或第一页丢掉第一条记录。
class Statement {
public:
    explicit Statement(sqlite3* database) : database_(database) {}
    ~Statement() { if (statement_) sqlite3_finalize(statement_); }
    Statement(const Statement&) = delete;
    Statement& operator=(const Statement&) = delete;

    bool prepare(const QString& sql) {
        if (statement_) sqlite3_finalize(statement_);
        statement_ = nullptr;
        columns_.clear();
        binding_ = 0;
        affected_ = 0;
        pendingRow_ = currentRow_ = false;
        const QByteArray bytes = sql.toUtf8();
        valid_ = database_ && bytes.size() <= std::numeric_limits<int>::max() &&
            sqlite3_prepare_v2(database_, bytes.constData(), int(bytes.size()), &statement_, nullptr) == SQLITE_OK &&
            statement_;
        if (valid_) {
            for (int index = 0; index < sqlite3_column_count(statement_); ++index)
                columns_.insert(QString::fromUtf8(sqlite3_column_name(statement_, index)), index);
        }
        return valid_;
    }
    void addBindValue(const QString& value) {
        if (!valid_) return;
        const int index = ++binding_;
        if (value.isNull()) {
            valid_ = sqlite3_bind_null(statement_, index) == SQLITE_OK;
            return;
        }
        const QByteArray bytes = value.toUtf8();
        // QByteArray::constData() 非空，即使字节数为 0 也会写 SQL TEXT 而非 NULL。
        // 显式长度保留 Unicode/内嵌 NUL；TRANSIENT 在局部 QByteArray 销毁前完成复制。
        valid_ = bytes.size() <= std::numeric_limits<int>::max() &&
            sqlite3_bind_text(statement_, index, bytes.constData(), int(bytes.size()), SQLITE_TRANSIENT) == SQLITE_OK;
    }
    void addBindValue(qint64 value) {
        if (valid_) valid_ = sqlite3_bind_int64(statement_, ++binding_, sqlite3_int64(value)) == SQLITE_OK;
    }
    bool exec(const QString& sql) { return prepare(sql) && exec(); }
    bool exec() {
        if (!valid_ || binding_ != sqlite3_bind_parameter_count(statement_)) return false;
        const int result = sqlite3_step(statement_);
        pendingRow_ = result == SQLITE_ROW;
        currentRow_ = false;
        valid_ = result == SQLITE_ROW || result == SQLITE_DONE;
        if (result == SQLITE_DONE) affected_ = sqlite3_changes(database_);
        return valid_;
    }
    bool next() {
        if (!valid_) return false;
        if (pendingRow_) {
            pendingRow_ = false;
            currentRow_ = true;
            return true;
        }
        if (!currentRow_) return false;
        const int result = sqlite3_step(statement_);
        currentRow_ = result == SQLITE_ROW;
        valid_ = result == SQLITE_ROW || result == SQLITE_DONE;
        return currentRow_;
    }
    QVariant value(int column) const {
        if (!currentRow_ || column < 0 || column >= sqlite3_column_count(statement_)) return {};
        switch (sqlite3_column_type(statement_, column)) {
            case SQLITE_INTEGER: return QVariant::fromValue(qint64(sqlite3_column_int64(statement_, column)));
            case SQLITE_FLOAT: return sqlite3_column_double(statement_, column);
            case SQLITE_TEXT: {
                const auto* text = reinterpret_cast<const char*>(sqlite3_column_text(statement_, column));
                return QString::fromUtf8(text, sqlite3_column_bytes(statement_, column));
            }
            default: return {};
        }
    }
    QVariant value(const QString& name) const { return value(columns_.value(name, -1)); }
    qint64 utf8TextBytes(const QString& name) const {
        const int column = columns_.value(name, -1);
        if (!currentRow_ || column < 0 || sqlite3_column_type(statement_, column) != SQLITE_TEXT) return -1;
        // Force UTF-8 conversion before counting. SQL length(TEXT) counts Unicode
        // characters; neither that nor database page size bounds QString payloads.
        if (!sqlite3_column_text(statement_, column)) return -1;
        return sqlite3_column_bytes(statement_, column);
    }
    int numRowsAffected() const { return affected_; }
    bool succeeded() const { return valid_; }

private:
    sqlite3* database_;
    sqlite3_stmt* statement_ = nullptr;
    QHash<QString, int> columns_;
    int binding_ = 0;
    int affected_ = 0;
    bool valid_ = false;
    bool pendingRow_ = false;
    bool currentRow_ = false;
};

class Transaction {
public:
    explicit Transaction(sqlite3* database) : database_(database) {
        // 先拿写锁再运行第一条业务语句；BEGIN 失败不能继续变成逐语句 autocommit。
        active_ = database_ && sqlite3_exec(database_, "BEGIN IMMEDIATE", nullptr, nullptr, nullptr) == SQLITE_OK;
    }
    ~Transaction() {
        // COMMIT 忙等/完整性失败后事务仍可能活着；所有失败出口都显式回滚，之后连接还能使用。
        if (active_) sqlite3_exec(database_, "ROLLBACK", nullptr, nullptr, nullptr);
    }
    Transaction(const Transaction&) = delete;
    Transaction& operator=(const Transaction&) = delete;
    explicit operator bool() const { return active_; }
    bool commit() {
        if (!active_ || sqlite3_exec(database_, "COMMIT", nullptr, nullptr, nullptr) != SQLITE_OK) return false;
        active_ = false;
        return true;
    }
private:
    sqlite3* database_;
    bool active_ = false;
};

// 联系人读取统一走这一句：LEFT JOIN 让「指向已不存在的分组」在读取时自动降级成
// 未分组，不必写库修数据，也不会因为一次删组失败就让联系人挂在幽灵分组上。
const auto kSelectContactsSql = QStringLiteral(
    "SELECT c.user_id, c.display_name, c.avatar_url,"
    "       CASE WHEN g.name IS NULL THEN '' ELSE c.group_name END "
    "FROM contacts c LEFT JOIN contact_groups g ON g.name = c.group_name "
    "ORDER BY c.user_id");

QString approvalActionsText(const QList<RemoteIMApprovalAction>& actions) {
    QStringList values;
    for (RemoteIMApprovalAction action : actions) {
        values.append(remoteIMApprovalActionWireName(action));
    }
    return values.join(QLatin1Char(','));
}

QList<RemoteIMApprovalAction> approvalActionsFromText(const QString& text) {
    QList<RemoteIMApprovalAction> actions;
    for (const QString& value : text.split(QLatin1Char(','), Qt::SkipEmptyParts)) {
        RemoteIMApprovalAction action;
        if (!remoteIMApprovalActionFromWireName(value, &action)) return {};
        actions.append(action);
    }
    return actions;
}

RemoteIMMessage messageFromQuery(const Statement& query) {
    RemoteIMMessage message;
    message.id = query.value(QStringLiteral("id")).toString();
    message.fromUserId = query.value(QStringLiteral("from_user")).toString();
    message.toUserId = query.value(QStringLiteral("to_user")).toString();
    message.direction = query.value(QStringLiteral("direction")).toInt() == 1
                            ? RemoteIMMessageDirection::Outgoing
                            : RemoteIMMessageDirection::Incoming;
    message.status = static_cast<RemoteIMMessageStatus>(query.value(QStringLiteral("status")).toInt());
    message.text = query.value(QStringLiteral("text")).toString();
    message.toolCardJson = query.value(QStringLiteral("tool_card_json")).toString();
    message.hasToolCard = !message.toolCardJson.isEmpty();
    if (message.hasToolCard) message.toolCardPresentation = prepareRemoteIMToolCardPresentation(message.toolCardJson);
    if (message.hasToolCard) message.origin = RemoteIMMessageOrigin::Machine;
    message.createdAtMillis = query.value(QStringLiteral("created_at")).toLongLong();
    message.hasImage = query.value(QStringLiteral("has_image")).toInt() != 0;
    message.captionAbove = query.value(QStringLiteral("caption_above")).toInt() != 0;
    // 引用块。digest 是判据而不是 msgId：msgId 允许缺失（本地消息没有服务端 ID），
    // 但没有摘要的引用块会渲染成空白，那比没有引用更难看，所以按摘要判定「有没有引用」。
    message.quote.msgId = query.value(QStringLiteral("quote_msg_id")).toString();
    message.quote.senderId = query.value(QStringLiteral("quote_sender")).toString();
    message.quote.digest = query.value(QStringLiteral("quote_digest")).toString();
    message.quote.kind = query.value(QStringLiteral("quote_kind")).toString();
    message.hasQuote = !message.quote.digest.isEmpty();
    message.image = RemoteIMImageAttachment{
        query.value(QStringLiteral("image_path")).toString(),
        query.value(QStringLiteral("image_w")).toInt(),
        query.value(QStringLiteral("image_h")).toInt(),
        query.value(QStringLiteral("image_bytes")).toLongLong()
    };
    message.hasVoice = query.value(QStringLiteral("has_voice")).toInt() != 0;
    message.voice = RemoteIMVoiceAttachment{
        query.value(QStringLiteral("voice_path")).toString(),
        query.value(QStringLiteral("voice_seconds")).toInt()
    };
    message.hasFile = query.value(QStringLiteral("has_file")).toInt() != 0;
    message.file = RemoteIMFileAttachment{
        query.value(QStringLiteral("file_path")).toString(),
        query.value(QStringLiteral("file_name")).toString(),
        query.value(QStringLiteral("file_mime")).toString(),
        query.value(QStringLiteral("file_bytes")).toLongLong()
    };
    message.hasVideo = query.value(QStringLiteral("has_video")).toInt() != 0;
    message.video = RemoteIMVideoAttachment{
        query.value(QStringLiteral("video_path")).toString(),
        query.value(QStringLiteral("video_name")).toString(),
        query.value(QStringLiteral("video_cover")).toString(),
        query.value(QStringLiteral("video_seconds")).toInt(),
        query.value(QStringLiteral("video_bytes")).toLongLong()
    };
    const QString approvalToken = query.value(QStringLiteral("approval_token")).toString();
    const QList<RemoteIMApprovalAction> approvalActions =
        approvalActionsFromText(query.value(QStringLiteral("approval_actions")).toString());
    message.approvalRequest = RemoteIMApprovalRequest{approvalToken, approvalActions};
    message.hasApprovalRequest = message.approvalRequest.isValid();
    if (!message.hasApprovalRequest && approvalActions.size() == 1) {
        message.approvalDecision = RemoteIMApprovalDecision{
            approvalToken,
            approvalActions.first()
        };
        message.hasApprovalDecision = message.approvalDecision.isValid();
    }
    return message;
}

}  // namespace

namespace {

QString searchScope(const QString& identity, const LocalMessageSearchRequest& request) {
    const QJsonObject scope{{QStringLiteral("identity"), identity},
        {QStringLiteral("query"), request.query.trimmed()},
        {QStringLiteral("peer"), request.peerId}, {QStringLiteral("kind"), request.kind},
        {QStringLiteral("direction"), request.direction},
        {QStringLiteral("since"), request.sinceMillis ? QString::number(*request.sinceMillis) : QString()},
        {QStringLiteral("until"), request.untilMillis ? QString::number(*request.untilMillis) : QString()}};
    return QString::fromLatin1(QCryptographicHash::hash(
        QJsonDocument(scope).toJson(QJsonDocument::Compact), QCryptographicHash::Sha256).toHex());
}

QString searchCursor(const QString& scope, const LocalMessageSearchMatch& last) {
    const QJsonObject cursor{{QStringLiteral("scope"), scope},
        {QStringLiteral("at"), QString::number(last.createdAtMillis)}, {QStringLiteral("id"), last.id}};
    return QString::fromLatin1(QJsonDocument(cursor).toJson(QJsonDocument::Compact)
        .toBase64(QByteArray::Base64UrlEncoding | QByteArray::OmitTrailingEquals));
}

bool searchCanceled(const std::shared_ptr<std::atomic_bool>& canceled) {
    return canceled && canceled->load();
}

bool validSearchRequest(const LocalMessageSearchRequest& request) {
    return request.limit >= 1 && request.limit <= 200 &&
        (request.kind.isEmpty() || QStringList{QStringLiteral("text"), QStringLiteral("image"),
            QStringLiteral("video"), QStringLiteral("voice"), QStringLiteral("file")}.contains(request.kind)) &&
        (request.direction.isEmpty() || request.direction == QStringLiteral("incoming") ||
            request.direction == QStringLiteral("outgoing")) &&
        (!request.sinceMillis || !request.untilMillis || *request.sinceMillis <= *request.untilMillis);
}

LocalMessageSearchResult failedSearch(const QString& error, int limit) {
    LocalMessageSearchResult result;
    result.errorCode = error;
    result.limit = limit;
    return result;
}

// One full-message projection for UI history and worker readers; payload/JSON
// decoding stays next to the authoritative SQLite column mapping.
LocalHistoryRows readHistoryRows(sqlite3* db, const QString& scope, const QString& peer,
                                 const std::optional<QPair<qint64, QString>>& before, int limit) {
    LocalHistoryRows result;
    if (!db || peer.isEmpty() || limit <= 0) {
        result.errorCode = "invalid_history_request";
        return result;
    }
    Statement query(db);
    QString sql = QStringLiteral("SELECT * FROM messages WHERE peer=? AND (tool_card_json='' OR tool_card_scope=?)");
    if (before) sql += QStringLiteral(" AND (created_at < ? OR (created_at = ? AND id < ?))");
    sql += QStringLiteral(" ORDER BY created_at DESC, id DESC LIMIT ?");
    query.prepare(sql);
    query.addBindValue(peer);
    query.addBindValue(scope);
    if (before) {
        query.addBindValue(before->first);
        query.addBindValue(before->first);
        query.addBindValue(before->second);
    }
    query.addBindValue(limit);
    if (!query.exec()) {
        result.errorCode = "history_read_failed";
        return result;
    }
    while (query.next()) result.messages.prepend(messageFromQuery(query));
    if (!query.succeeded()) {
        result.messages.clear();
        result.errorCode = "history_read_failed";
    }
    return result;
}

LocalGroupHistoryRows readGroupHistoryRows(sqlite3* db, const QString& groupId, qint64 beforeCreatedAt,
                                           const QString& beforeId, int limit, int prepareLimit = 0,
                                           quint64 prepareBytes = 0) {
    LocalGroupHistoryRows result;
    if (!db || groupId.isEmpty() || limit <= 0) return {{}, QStringLiteral("invalid_group_history")};
    Statement query(db);
    query.prepare(
        QStringLiteral("SELECT id, group_id, sender_id, text, created_at, seq, from_self, pending, failed, "
                       "media_path,media_name,media_kind,media_duration "
                       "FROM im_group_messages WHERE group_id = ? "
                       "AND (created_at < ? OR (created_at = ? AND id < ?)) "
                       "ORDER BY created_at DESC, id DESC LIMIT ?"));
    query.addBindValue(groupId);
    query.addBindValue(beforeCreatedAt);
    query.addBindValue(beforeCreatedAt);
    query.addBindValue(beforeId);
    query.addBindValue(qMax(limit, prepareLimit));
    if (!query.exec()) return {{}, QStringLiteral("group_history_read_failed")};
    quint64 bytes = 0;
    while (query.next()) {
        result.messages.prepend({query.value(0).toString(), query.value(1).toString(), query.value(2).toString(),
                                 query.value(3).toString(), query.value(4).toLongLong(), query.value(5).toLongLong(),
                                 query.value(6).toBool(), query.value(7).toBool(), query.value(8).toBool(),
                                 query.value(9).toString(),query.value(10).toString(),query.value(11).toString(),
                                 query.value(12).toInt()});
        if (prepareLimit <= limit) continue;
        const auto& row = result.messages.constFirst();
        bytes += sizeof(row) + 8 * quint64(row.id.size() + row.groupId.size() + row.senderId.size() + row.text.size());
        // SQL returns newest first. Once over budget, finish only the ordinary
        // page plus probe, without decoding the rest or issuing a second read.
        if (bytes > prepareBytes && result.messages.size() >= limit) {
            result.messages = result.messages.mid(result.messages.size() - limit);
            return result;
        }
    }
    if (!query.succeeded()) return {{}, QStringLiteral("group_history_read_failed")};
    return result;
}

struct SearchControl {
    std::shared_ptr<std::atomic_bool> canceled;
    QDeadlineTimer deadline;
    MessageSearch::PreparedQuery matcher;
    bool stopped() const { return searchCanceled(canceled) || deadline.hasExpired(); }
    QString error() const {
        return searchCanceled(canceled) ? QStringLiteral("canceled") : deadline.hasExpired()
            ? QStringLiteral("query_timeout") : QStringLiteral("local_storage_unavailable");
    }
};

bool enableWal(sqlite3* database) {
    Statement query(database);
    if (!query.exec(QStringLiteral("PRAGMA journal_mode=WAL")) || !query.next() ||
        query.value(0).toString() != QStringLiteral("wal")) return false;
    query.next();
    return query.succeeded();
}

}  // namespace

LocalMessageSearchReader::LocalMessageSearchReader(sqlite3* database, QString identity)
    : db_(database), identity_(std::move(identity)) {}

LocalMessageSearchReader::~LocalMessageSearchReader() {
    if (db_) sqlite3_close_v2(db_);
}

namespace {
template <class Read>
auto controlledHistoryRead(sqlite3* db, const std::shared_ptr<std::atomic_bool>& canceled, QDeadlineTimer deadline,
                           Read read) {
    using Result = decltype(read());
    SearchControl control{canceled, deadline, MessageSearch::PreparedQuery(QString{})};
    const auto stopped = [&] {
        Result result;
        result.errorCode = control.error();
        return result;
    };
    if (control.stopped()) return stopped();
    sqlite3_progress_handler(
        db, 256, [](void* data) { return static_cast<SearchControl*>(data)->stopped() ? 1 : 0; }, &control);
    sqlite3_busy_handler(
        db,
        [](void* data, int) {
            if (static_cast<SearchControl*>(data)->stopped()) return 0;
            QThread::msleep(5);
            return 1;
        },
        &control);
    const auto cleanup = qScopeGuard([&] {
        sqlite3_progress_handler(db, 0, nullptr, nullptr);
        sqlite3_busy_handler(db, nullptr, nullptr);
    });
    auto result = read();
    if (control.stopped()) return stopped();
    return result;
}
}  // namespace

LocalMessageStartupRows LocalMessageSearchReader::startupRows(
    const QString& scope, int perPeerLimit, const std::shared_ptr<std::atomic_bool>& canceled,
    QDeadlineTimer deadline) const {
    return controlledHistoryRead(db_, canceled, deadline, [&] {
        LocalMessageStartupRows rows;
        const auto failed = [] {
            LocalMessageStartupRows result;
            result.errorCode = QStringLiteral("startup_metadata_unavailable");
            return result;
        };
        if (!db_ || perPeerLimit <= 0) return failed();
        Statement groups(db_);
        if (!groups.exec(QStringLiteral("SELECT name FROM contact_groups ORDER BY sort_order, name"))) return failed();
        while (groups.next()) rows.contactGroups.append(groups.value(0).toString());
        if (!groups.succeeded()) return failed();
        Statement contacts(db_);
        if (!contacts.exec(kSelectContactsSql)) return failed();
        while (contacts.next())
            rows.contacts.append({contacts.value(0).toString(), contacts.value(1).toString(),
                                  contacts.value(2).toString(), contacts.value(3).toString()});
        if (!contacts.succeeded()) return failed();
        Statement peers(db_);
        if (!peers.exec(QStringLiteral("SELECT DISTINCT peer FROM messages"))) return failed();
        while (peers.next()) {
            const QString peer = peers.value(0).toString();
            auto page = readHistoryRows(db_, scope, peer, std::nullopt, perPeerLimit + 1);
            if (!page.errorCode.isEmpty()) return failed();
            const bool more = page.messages.size() > perPeerLimit;
            if (more) page.messages.removeFirst();
            rows.hasEarlier.insert(peer, more);
            rows.previews.append(page.messages);
        }
        if (!peers.succeeded()) return failed();
        Statement imGroups(db_);
        // One indexed tail lookup per group, on the startup worker. Warm recent
        // conversations first, independently of the order in which they joined.
        if (!imGroups.exec(QStringLiteral(
                "SELECT group_id, name, member_count, pending_activation FROM im_groups AS g "
                "ORDER BY (SELECT created_at FROM im_group_messages WHERE group_id=g.group_id "
                "ORDER BY created_at DESC, id DESC LIMIT 1) DESC, g.group_id")))
            return failed();
        while (imGroups.next()) rows.groups.append({imGroups.value(0).toString(), imGroups.value(1).toString(),
                                                   imGroups.value(2).toInt(), imGroups.value(3).toBool()});
        if (!imGroups.succeeded()) return failed();
        return rows;
    });
}

LocalHistoryRows LocalMessageSearchReader::historyPage(const QString& owner, const QString& peer, const QString& scope,
                                                       const std::optional<QPair<qint64, QString>>& before, int limit,
                                                       const std::shared_ptr<std::atomic_bool>& canceled,
                                                       QDeadlineTimer deadline, quint64 preparationBytes) const {
    return controlledHistoryRead(db_, canceled, deadline, [&]() -> LocalHistoryRows {
        // One read snapshot, including any additional windows needed to find
        // the end of a folded run. Keep raw readers and their LIMIT unchanged.
        if (owner.isEmpty() || limit <= 0 || limit > 150)
            return {{}, QStringLiteral("invalid_history_request")};
        if (sqlite3_exec(db_, "BEGIN", nullptr, nullptr, nullptr) != SQLITE_OK)
            return {{}, QStringLiteral("history_read_failed")};
        const auto finish = qScopeGuard([&] { sqlite3_exec(db_, "ROLLBACK", nullptr, nullptr, nullptr); });
        LocalHistoryRows result;
        auto cursor = before;
        MaiTimelinePage<QString> page(limit);
        quint64 bytes = 0;
        for (;;) {
            auto batch = readHistoryRows(db_, scope, peer, cursor, limit + 1);
            if (!batch.errorCode.isEmpty()) return batch;
            for (auto it = batch.messages.crbegin(); it != batch.messages.crend(); ++it) {
                if (!page.include(imTimelineGroup(*it, peer, owner))) {
                    result.hasEarlier = true;
                    return result;
                }
                if (preparationBytes) {
                    bytes += sizeof(RemoteIMMessage) + 8 * quint64(it->text.size() + it->toolCardJson.size() +
                                                                  it->toolFrameJson.size() + it->quote.digest.size());
                    if (bytes > preparationBytes)
                        return {{}, QStringLiteral("history_preparation_budget")};
                }
                result.messages.prepend(*it);
            }
            if (batch.messages.size() <= limit) return result;
            const auto& oldest = batch.messages.first();
            cursor = QPair<qint64, QString>{oldest.createdAtMillis, oldest.id};
        }
    });
}
std::optional<qint64> LocalMessageSearchReader::groupReadVersion() const {
    if (!db_ || sqlite3_db_readonly(db_, "main") != 1 || !sqlite3_get_autocommit(db_)) return {};
#ifdef Q_OS_WIN
    // Win32 VFS does not implement HAS_MOVED. Borrow, never close, SQLite's
    // handle and compare it with an attributes-only handle for the current path.
    HANDLE file = nullptr;
    BY_HANDLE_FILE_INFORMATION opened{}, current{};
    if (sqlite3_file_control(db_, "main", SQLITE_FCNTL_WIN32_GET_HANDLE, &file) != SQLITE_OK ||
        !file || file == INVALID_HANDLE_VALUE || !GetFileInformationByHandle(file, &opened)) return {};
    const auto path = QDir::toNativeSeparators(QString::fromUtf8(sqlite3_db_filename(db_, "main")));
    const HANDLE probe = CreateFileW(reinterpret_cast<LPCWSTR>(path.utf16()), FILE_READ_ATTRIBUTES,
        FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr, OPEN_EXISTING,
        FILE_FLAG_OPEN_REPARSE_POINT, nullptr);
    if (probe == INVALID_HANDLE_VALUE) return {};
    const bool ok = GetFileInformationByHandle(probe, &current);
    CloseHandle(probe);
    if (!ok || (current.dwFileAttributes & (FILE_ATTRIBUTE_DIRECTORY | FILE_ATTRIBUTE_REPARSE_POINT)) ||
        opened.dwVolumeSerialNumber != current.dwVolumeSerialNumber ||
        opened.nFileIndexHigh != current.nFileIndexHigh || opened.nFileIndexLow != current.nFileIndexLow) return {};
#else
    int moved = 0;
    if (sqlite3_file_control(db_, "main", SQLITE_FCNTL_HAS_MOVED, &moved) != SQLITE_OK || moved) return {};
#endif
    // PRAGMA refreshes visibility of other WAL commits. A pager getter alone
    // does not. No read transaction is retained between history requests.
    Statement version(db_);
    if (!version.exec(QStringLiteral("PRAGMA main.data_version")) || !version.next()) return {};
    bool okVersion = false;
    const auto value = version.value(0).toLongLong(&okVersion);
    if (!okVersion || version.next() || !version.succeeded()) return {};
    return value;
}

LocalGroupHistoryRows LocalMessageSearchReader::groupHistoryPage(const QString& group,
                                                                 const QPair<qint64, QString>& before, int limit,
                                                                 const std::shared_ptr<std::atomic_bool>& canceled,
                                                                 QDeadlineTimer deadline, int prepareLimit,
                                                                 quint64 prepareBytes) const {
    return controlledHistoryRead(db_, canceled, deadline, [&] {
        return readGroupHistoryRows(db_, group, before.first, before.second, limit, prepareLimit, prepareBytes);
    });
}

LocalMessageSearchResult LocalMessageSearchReader::search(
        const LocalMessageSearchRequest& request,
        const std::shared_ptr<std::atomic_bool>& canceled, QDeadlineTimer deadline) const {
    const qint64 remaining = deadline.remainingTime();
    SearchControl control{canceled, QDeadlineTimer(remaining < 0 ? 5000 : qMin<qint64>(5000, remaining)),
                          MessageSearch::PreparedQuery(request.query)};
    if (control.stopped()) return failedSearch(control.error(), request.limit);
    if (!db_) return failedSearch(QStringLiteral("local_storage_unavailable"), request.limit);
    if (!validSearchRequest(request)) return failedSearch(QStringLiteral("invalid_request"), request.limit);
    const QString scope = searchScope(identity_, request);
    qint64 afterTime = 0;
    QString afterId;
    if (!request.cursor.isEmpty()) {
        if (request.cursor.size() > 4096)
            return failedSearch(QStringLiteral("invalid_cursor"), request.limit);
        const auto decoded = QByteArray::fromBase64(request.cursor.toLatin1(),
            QByteArray::Base64UrlEncoding | QByteArray::AbortOnBase64DecodingErrors);
        const auto document = QJsonDocument::fromJson(decoded);
        const auto cursor = document.object();
        bool timeOk = false;
        afterTime = cursor.value(QStringLiteral("at")).toString().toLongLong(&timeOk);
        afterId = cursor.value(QStringLiteral("id")).toString();
        if (!document.isObject() || cursor.size() != 3 || !timeOk || afterId.isEmpty() ||
            cursor.value(QStringLiteral("scope")).toString() != scope)
            return failedSearch(QStringLiteral("invalid_cursor"), request.limit);
    }
    LocalMessageSearchResult result;
    result.limit = request.limit;
    result.localAvailable = true;
    result.coverage = QStringLiteral("local_persisted");
    {
        // Progress and lock waits inspect the same owned cancellation token. No
        // statement/handler is shared with the UI writer or another request.
        sqlite3_progress_handler(db_, 256, [](void* opaque) {
            return static_cast<SearchControl*>(opaque)->stopped() ? 1 : 0;
        }, &control);
        sqlite3_busy_handler(db_, [](void* opaque, int) {
            if (static_cast<SearchControl*>(opaque)->stopped()) return 0;
            QThread::msleep(5);
            return 1;
        }, &control);
        const auto handlers = qScopeGuard([&] {
            sqlite3_progress_handler(db_, 0, nullptr, nullptr);
            sqlite3_busy_handler(db_, nullptr, nullptr);
        });
        if (sqlite3_create_function_v2(db_, "maichat_matches", 2, SQLITE_UTF8 | SQLITE_DETERMINISTIC,
            &control, [](sqlite3_context* context, int, sqlite3_value** values) {
                auto* state = static_cast<SearchControl*>(sqlite3_user_data(context));
                if (state->stopped()) {
                    sqlite3_result_error_code(context, SQLITE_INTERRUPT);
                    return;
                }
                const QString text = QString::fromUtf8(
                    reinterpret_cast<const char*>(sqlite3_value_text(values[0])), sqlite3_value_bytes(values[0]));
                sqlite3_result_int(context, state->matcher.matches(text));
            }, nullptr, nullptr, nullptr) != SQLITE_OK)
            return failedSearch(control.error(), request.limit);
        const auto scalar = qScopeGuard([&] {
            // The function's user data points to this call's prepared matcher;
            // drop it after statement finalization, before that state is destroyed.
            sqlite3_create_function_v2(db_, "maichat_matches", 2, SQLITE_UTF8 | SQLITE_DETERMINISTIC,
                                      nullptr, nullptr, nullptr, nullptr, nullptr);
        });
        const QString kindSql = QStringLiteral(
            "CASE WHEN has_image != 0 THEN 'image' WHEN has_video != 0 THEN 'video' "
            "WHEN has_voice != 0 THEN 'voice' WHEN has_file != 0 THEN 'file' ELSE 'text' END");
        QString sql = QStringLiteral("SELECT id,peer,from_user,direction,text,created_at,") + kindSql +
                      QStringLiteral(" AS kind FROM messages WHERE COALESCE(tool_card_json,'') = ''");
        if (!request.peerId.isEmpty()) sql += QStringLiteral(" AND peer = ?");
        if (request.sinceMillis) sql += QStringLiteral(" AND created_at >= ?");
        if (request.untilMillis) sql += QStringLiteral(" AND created_at <= ?");
        if (!request.direction.isEmpty()) sql += QStringLiteral(" AND direction = ?");
        if (!request.kind.isEmpty()) sql += QStringLiteral(" AND (") + kindSql + QStringLiteral(") = ?");
        // Row-value comparison lets the existing (peer, created_at, id) index
        // seek directly to a continuation instead of rescanning prior pages.
        if (!request.cursor.isEmpty()) sql += QStringLiteral(
            " AND (created_at, id) < (?, ?)");
        if (!request.query.trimmed().isEmpty()) sql += QStringLiteral(" AND maichat_matches(text, ?)");
        sql += QStringLiteral(" ORDER BY created_at DESC, id DESC LIMIT ?");
        Statement query(db_);
        query.prepare(sql);
        if (!request.peerId.isEmpty()) query.addBindValue(request.peerId);
        if (request.sinceMillis) query.addBindValue(*request.sinceMillis);
        if (request.untilMillis) query.addBindValue(*request.untilMillis);
        if (!request.direction.isEmpty()) query.addBindValue(request.direction == QStringLiteral("outgoing") ? 1 : 0);
        if (!request.kind.isEmpty()) query.addBindValue(request.kind);
        if (!request.cursor.isEmpty()) {
            query.addBindValue(afterTime);
            query.addBindValue(afterId);
        }
        if (!request.query.trimmed().isEmpty()) query.addBindValue(request.query.trimmed());
        query.addBindValue(request.limit + 1);
        query.exec();
        while (query.next()) {
            if (control.stopped()) return failedSearch(control.error(), request.limit);
            result.matches.append({query.value(0).toString(), query.value(1).toString(),
                query.value(2).toString(), query.value(4).toString(), query.value(6).toString(),
                query.value(3).toInt() == 1 ? QStringLiteral("outgoing") : QStringLiteral("incoming"),
                query.value(5).toLongLong()});
        }
        if (!query.succeeded()) return failedSearch(control.error(), request.limit);
    }
    if (control.stopped()) return failedSearch(control.error(), request.limit);
    result.hasMore = result.matches.size() > request.limit;
    if (result.hasMore) {
        result.matches.removeLast();
        result.nextCursor = searchCursor(scope, result.matches.last());
    }
    // Empty later pages and errors never prove
    // that a message is absent from the account's complete local persisted set.
    result.noMatches = result.localAvailable && request.cursor.isEmpty() && result.matches.isEmpty();
    return result;
}

LocalMessageDatabase::LocalMessageDatabase(const QString& dbFilePath) {
    searchIdentity_ = QUuid::createUuid().toString(QUuid::WithoutBraces);
    if (dbFilePath.contains(QChar(0))) return;
    if (!QDir().mkpath(QFileInfo(dbFilePath).absolutePath())) return;
    const QByteArray path = dbFilePath.toUtf8();
    // Only startup preparation creates/migrates a file. Ordinary persistence
    // jobs open independent existing-file sessions; WAL keeps readers disjoint.
    const int flags = SQLITE_OPEN_READWRITE | SQLITE_OPEN_CREATE | SQLITE_OPEN_PRIVATECACHE | SQLITE_OPEN_FULLMUTEX;
    if (sqlite3_open_v2(path.constData(), &db_, flags, nullptr) != SQLITE_OK ||
        sqlite3_busy_timeout(db_, 5000) != SQLITE_OK ||
        sqlite3_extended_result_codes(db_, 1) != SQLITE_OK || !enableWal(db_) || !migrate()) {
        if (db_) sqlite3_close_v2(db_);
        db_ = nullptr;
    }
    if (db_) attachedDatabasePath_ = QDir::fromNativeSeparators(QString::fromUtf8(sqlite3_db_filename(db_, "main")));
}

LocalMessageDatabase::LocalMessageDatabase(sqlite3* database) : db_(database) {
    searchIdentity_ = QUuid::createUuid().toString(QUuid::WithoutBraces);
    attachedDatabasePath_ = QDir::fromNativeSeparators(QString::fromUtf8(sqlite3_db_filename(db_, "main")));
}

std::shared_ptr<LocalMessageDatabase> LocalMessageDatabase::createWriteSession() const {
    const QString path = attachedDatabasePath_;
    if (path.isEmpty()) return {};
    const auto unchanged = [this] {
        int moved = 0;
        const int status = sqlite3_file_control(db_, "main", SQLITE_FCNTL_HAS_MOVED, &moved);
        return status == SQLITE_NOTFOUND || (status == SQLITE_OK && !moved);
    };
    if (!unchanged()) return {};
    sqlite3* writer = nullptr;
    // No CREATE and no migrate: an accepted job belongs to this existing owner
    // file. Independent handles keep multi-statement transactions disjoint.
    if (sqlite3_open_v2(path.toUtf8().constData(), &writer,
                        SQLITE_OPEN_READWRITE | SQLITE_OPEN_PRIVATECACHE | SQLITE_OPEN_FULLMUTEX,
                        nullptr) != SQLITE_OK ||
        sqlite3_busy_timeout(writer, 5000) != SQLITE_OK ||
        sqlite3_extended_result_codes(writer, 1) != SQLITE_OK || !unchanged()) {
        if (writer) sqlite3_close_v2(writer);
        return {};
    }
    return std::shared_ptr<LocalMessageDatabase>(new LocalMessageDatabase(writer));
}

LocalMessageDatabase::~LocalMessageDatabase() {
    if (db_) sqlite3_close_v2(db_);
}

bool LocalMessageDatabase::isOpen() const {
    return db_ != nullptr;
}

QString LocalMessageDatabase::historyDatabasePath() const {
    return attachedDatabasePath_;
}

LocalMessagePersistenceResult LocalMessageDatabase::enrichMessageAttachments(
    const RemoteIMMessage& message, const QString& peer) {
    if (message.hasToolFrame || message.hasToolCard)
        return {false, false, QStringLiteral("Tool control data cannot enrich ordinary message metadata")};
    if (!db_ || message.id.isEmpty() || peer.isEmpty())
        return {false, false, QStringLiteral("Local message attachment storage is unavailable")};
    Transaction transaction(db_);
    if (!transaction) return {false, false, QStringLiteral("Local message attachment transaction could not start")};
    // Metadata owns the immutable row/participants/kind. Readiness only fills
    // missing safe fields; a late duplicate never clears an existing good cache.
    const QList<QPair<QString, QString>> textFields{
        {QStringLiteral("text"), message.text}, {QStringLiteral("image_path"), message.image.localPath},
        {QStringLiteral("voice_path"), message.voice.localPath}, {QStringLiteral("file_path"), message.file.localPath},
        {QStringLiteral("file_name"), message.file.fileName}, {QStringLiteral("file_mime"), message.file.mimeType},
        {QStringLiteral("video_path"), message.video.localPath}, {QStringLiteral("video_name"), message.video.fileName},
        {QStringLiteral("video_cover"), message.video.coverPath}};
    const QList<QPair<QString, qint64>> numberFields{
        {QStringLiteral("image_w"), message.image.width}, {QStringLiteral("image_h"), message.image.height},
        {QStringLiteral("image_bytes"), message.image.sizeBytes}, {QStringLiteral("voice_seconds"), message.voice.durationSeconds},
        {QStringLiteral("file_bytes"), message.file.sizeBytes}, {QStringLiteral("video_seconds"), message.video.durationSeconds},
        {QStringLiteral("video_bytes"), message.video.sizeBytes}};
    QStringList assignments;
    for (const auto& field : textFields)
        assignments.append(field.first + QStringLiteral("=CASE WHEN COALESCE(") + field.first +
            QStringLiteral(",'')='' THEN ? ELSE ") + field.first + QStringLiteral(" END"));
    for (const auto& field : numberFields)
        assignments.append(field.first + QStringLiteral("=CASE WHEN COALESCE(") + field.first +
            QStringLiteral(",0)=0 THEN ? ELSE ") + field.first + QStringLiteral(" END"));
    Statement update(db_);
    update.prepare(QStringLiteral("UPDATE messages SET ") + assignments.join(QLatin1Char(',')) +
        QStringLiteral(" WHERE id=? AND peer=? AND from_user=? AND to_user=? AND direction=? AND has_image=? AND has_voice=? AND has_file=? AND has_video=?"));
    for (const auto& field : textFields) update.addBindValue(field.second.isNull() ? QStringLiteral("") : field.second);
    for (const auto& field : numberFields) update.addBindValue(field.second);
    update.addBindValue(message.id);
    update.addBindValue(peer);
    update.addBindValue(message.fromUserId);
    update.addBindValue(message.toUserId);
    update.addBindValue(message.direction == RemoteIMMessageDirection::Outgoing ? 1 : 0);
    update.addBindValue(message.hasImage ? 1 : 0);
    update.addBindValue(message.hasVoice ? 1 : 0);
    update.addBindValue(message.hasFile ? 1 : 0);
    update.addBindValue(message.hasVideo ? 1 : 0);
    if (!update.exec() || update.numRowsAffected() != 1 || !transaction.commit())
        return {false, false, QStringLiteral("Local message attachment enrichment did not confirm the original row")};
    return {true, false, {}};
}

std::shared_ptr<LocalMessageSearchReader> LocalMessageDatabase::createSearchReader(const QString& sessionIdentity) const {
    if (!db_) return {};
    int moved = 0;
    if (sqlite3_file_control(db_, "main", SQLITE_FCNTL_HAS_MOVED, &moved) == SQLITE_OK && moved) return {};
    const char* filename = sqlite3_db_filename(db_, "main");
    if (!filename || !*filename) return {};
    sqlite3* reader = nullptr;
    if (sqlite3_open_v2(filename, &reader,
        SQLITE_OPEN_READONLY | SQLITE_OPEN_PRIVATECACHE | SQLITE_OPEN_FULLMUTEX, nullptr) != SQLITE_OK) {
        if (reader) sqlite3_close_v2(reader);
        return {};
    }
    // If the open writer's file was replaced while opening the reader, reject
    // the new path rather than silently searching another database's content.
    if (sqlite3_file_control(db_, "main", SQLITE_FCNTL_HAS_MOVED, &moved) == SQLITE_OK && moved) {
        sqlite3_close_v2(reader);
        return {};
    }
    return std::shared_ptr<LocalMessageSearchReader>(
        new LocalMessageSearchReader(reader, searchIdentity_ + QLatin1Char(':') + sessionIdentity));
}

// 作用：按数据库版本迁移本地消息表并保留旧记录。
bool LocalMessageDatabase::migrate() {
    Transaction transaction(db_);
    if (!transaction) return false;
    Statement query(db_);
    if (!query.exec(QStringLiteral(
        "CREATE TABLE IF NOT EXISTS contacts ("
        "  user_id      TEXT PRIMARY KEY,"
        "  display_name TEXT NOT NULL,"
        "  avatar_url   TEXT NOT NULL DEFAULT ''"
        ")"))) return false;
    bool hasAvatarUrl = false;
    if (!query.exec(QStringLiteral("PRAGMA table_info(contacts)"))) return false;
    while (query.next()) {
        if (query.value(1).toString() == QStringLiteral("avatar_url")) {
            hasAvatarUrl = true;
            break;
        }
    }
    if (!query.succeeded()) return false;
    if (!hasAvatarUrl) {
        if (!query.exec(QStringLiteral(
            "ALTER TABLE contacts ADD COLUMN avatar_url TEXT NOT NULL DEFAULT ''"))) return false;
    }
    // 分组同样按「PRAGMA 判存在再 ALTER」加列，不重建表——重建会丢已有联系人。
    bool hasGroupName = false;
    if (!query.exec(QStringLiteral("PRAGMA table_info(contacts)"))) return false;
    while (query.next()) {
        if (query.value(1).toString() == QStringLiteral("group_name")) {
            hasGroupName = true;
            break;
        }
    }
    if (!query.succeeded()) return false;
    if (!hasGroupName) {
        if (!query.exec(QStringLiteral(
            "ALTER TABLE contacts ADD COLUMN group_name TEXT NOT NULL DEFAULT ''"))) return false;
    }
    // 分组单独建表而不是从 contacts.group_name 里隐式推导：推导表示不出「空分组」，
    // 而用户新建一个分组、还没往里放人时，它必须看得见，否则「新建分组」看起来什么都没发生。
    if (!query.exec(QStringLiteral(
        "CREATE TABLE IF NOT EXISTS contact_groups ("
        "  name       TEXT PRIMARY KEY,"
        "  sort_order INTEGER NOT NULL DEFAULT 0"
        ")"))) return false;
    if (!query.exec(QStringLiteral(
        "CREATE TABLE IF NOT EXISTS messages ("
        "  id            TEXT PRIMARY KEY,"
        "  from_user     TEXT NOT NULL,"
        "  to_user       TEXT NOT NULL,"
        "  peer          TEXT NOT NULL,"
        "  direction     INTEGER NOT NULL,"
        "  status        INTEGER NOT NULL,"
        "  text          TEXT NOT NULL DEFAULT '',"
        "  created_at    INTEGER NOT NULL,"
        "  has_image     INTEGER NOT NULL DEFAULT 0,"
        "  image_path    TEXT, image_w INTEGER, image_h INTEGER, image_bytes INTEGER,"
        "  has_voice     INTEGER NOT NULL DEFAULT 0,"
        "  voice_path    TEXT, voice_seconds INTEGER,"
        "  has_file      INTEGER NOT NULL DEFAULT 0,"
        "  file_path     TEXT, file_name TEXT, file_mime TEXT, file_bytes INTEGER,"
        "  has_video     INTEGER NOT NULL DEFAULT 0,"
        "  video_path    TEXT, video_name TEXT, video_cover TEXT,"
        "  video_seconds INTEGER, video_bytes INTEGER,"
        "  approval_token TEXT, approval_actions TEXT,"
        "  caption_above INTEGER NOT NULL DEFAULT 0,"
        "  quote_msg_id TEXT, quote_sender TEXT, quote_digest TEXT, quote_kind TEXT"
        ")"))) return false;
    // 老库（建于视频功能之前）没有这几列，CREATE TABLE IF NOT EXISTS 不会补。
    // 与 contacts.avatar_url 一样按 PRAGMA 判存在再 ALTER，重复启动无副作用。
    QSet<QString> messageColumns;
    if (!query.exec(QStringLiteral("PRAGMA table_info(messages)"))) return false;
    while (query.next()) messageColumns.insert(query.value(1).toString());
    if (!query.succeeded()) return false;
    const QList<QPair<QString, QString>> optionalColumns{
        {QStringLiteral("has_video"), QStringLiteral("INTEGER NOT NULL DEFAULT 0")},
        {QStringLiteral("video_path"), QStringLiteral("TEXT")},
        {QStringLiteral("video_name"), QStringLiteral("TEXT")},
        {QStringLiteral("video_cover"), QStringLiteral("TEXT")},
        {QStringLiteral("video_seconds"), QStringLiteral("INTEGER")},
        {QStringLiteral("video_bytes"), QStringLiteral("INTEGER")},
        {QStringLiteral("caption_above"), QStringLiteral("INTEGER NOT NULL DEFAULT 0")},
        {QStringLiteral("approval_token"), QStringLiteral("TEXT")},
        {QStringLiteral("approval_actions"), QStringLiteral("TEXT")},
        {QStringLiteral("quote_msg_id"), QStringLiteral("TEXT")},
        {QStringLiteral("quote_sender"), QStringLiteral("TEXT")},
        {QStringLiteral("quote_digest"), QStringLiteral("TEXT")},
        {QStringLiteral("quote_kind"), QStringLiteral("TEXT")},
        {QStringLiteral("tool_card_json"), QStringLiteral("TEXT NOT NULL DEFAULT ''")},
        {QStringLiteral("tool_card_scope"), QStringLiteral("TEXT NOT NULL DEFAULT ''")}
    };
    for (const auto& column : optionalColumns) {
        if (messageColumns.contains(column.first)) continue;
        if (!query.exec(QStringLiteral("ALTER TABLE messages ADD COLUMN %1 %2")
                       .arg(column.first, column.second))) return false;
    }

    // 索引和补列同处一个事务；任何失败都会保留原 schema 和旧时间索引。
    if (!query.exec(QStringLiteral(
        "CREATE INDEX IF NOT EXISTS idx_messages_peer_page ON messages(peer, created_at, id)"))) return false;
    // Cross-peer searches need the same ordering index so LIMIT can stop the
    // scan at the next matching page without materializing a global sort.
    if (!query.exec(QStringLiteral(
        "CREATE INDEX IF NOT EXISTS idx_messages_page ON messages(created_at, id)"))) return false;
    if (!query.exec(QStringLiteral("DROP INDEX IF EXISTS idx_messages_peer_time"))) return false;
    // Wire fragments are control data, never paged chat messages or model history.
    if (!query.exec(QStringLiteral(
        "CREATE TABLE IF NOT EXISTS tool_event_frames (scope TEXT NOT NULL, peer TEXT NOT NULL,"
        "session_id TEXT NOT NULL, transfer_id TEXT NOT NULL, part_index INTEGER NOT NULL,"
        "frame_json TEXT NOT NULL, message_id TEXT NOT NULL, from_user TEXT NOT NULL,"
        "to_user TEXT NOT NULL, created_at INTEGER NOT NULL, received_at INTEGER NOT NULL,"
        "PRIMARY KEY(scope,peer,session_id,transfer_id,part_index))"))) return false;
    if (!query.exec(QStringLiteral(
        "CREATE TABLE IF NOT EXISTS im_groups ("
        "group_id TEXT PRIMARY KEY, name TEXT NOT NULL, member_count INTEGER NOT NULL,"
        "pending_activation INTEGER NOT NULL DEFAULT 0)"))) return false;
    if (!query.exec(QStringLiteral(
        "CREATE TABLE IF NOT EXISTS im_group_messages ("
        "id TEXT PRIMARY KEY, group_id TEXT NOT NULL, sender_id TEXT NOT NULL,"
        "text TEXT NOT NULL, created_at INTEGER NOT NULL, seq INTEGER NOT NULL DEFAULT 0,"
        "from_self INTEGER NOT NULL, pending INTEGER NOT NULL, failed INTEGER NOT NULL)"))) return false;
    if (!query.exec(QStringLiteral(
        "CREATE INDEX IF NOT EXISTS idx_im_group_messages_page "
        "ON im_group_messages(group_id, created_at, id)"))) return false;
    // Each ALTER is part of the same open transaction as table creation.
    QSet<QString> columns;
    if (!query.exec(QStringLiteral("PRAGMA table_info(im_group_messages)"))) return false;
    while (query.next()) columns.insert(query.value(1).toString());
    for (const auto& name : {QStringLiteral("media_path"),QStringLiteral("media_name"),
                            QStringLiteral("media_kind"),QStringLiteral("media_duration")}) {
        if (!columns.contains(name) && !query.exec("ALTER TABLE im_group_messages ADD COLUMN " + name +
                (name=="media_duration" ? " INTEGER DEFAULT 0" : " TEXT DEFAULT ''"))) return false;
    }
    return transaction.commit();
}

void LocalMessageDatabase::loadInto(ChatState& state) const {
    RemoteDiagnostics::PerformanceSpan performance("history-load");
    if (!isOpen()) return;

    Statement contactQuery(db_);
    contactQuery.exec(kSelectContactsSql);
    while (contactQuery.next()) {
        state.upsertContact(RemoteIMContact{
            contactQuery.value(0).toString(),
            contactQuery.value(1).toString(),
            contactQuery.value(2).toString(),
            contactQuery.value(3).toString()
        });
    }

    Statement messageQuery(db_);
    messageQuery.prepare(QStringLiteral("SELECT * FROM messages WHERE tool_card_json='' OR tool_card_scope=? ORDER BY created_at, id"));
    messageQuery.addBindValue(toolScope_); messageQuery.exec();
    while (messageQuery.next()) {
        state.appendMessageForRestore(messageFromQuery(messageQuery));
    }
}

QHash<QString, bool> LocalMessageDatabase::loadRecentInto(ChatState& state, int perPeerLimit) const {
    RemoteDiagnostics::PerformanceSpan performance("history-load");
    QHash<QString, bool> hasEarlier;
    if (!isOpen() || perPeerLimit <= 0) return hasEarlier;

    Statement contactQuery(db_);
    contactQuery.exec(kSelectContactsSql);
    while (contactQuery.next()) {
        state.upsertContact(RemoteIMContact{
            contactQuery.value(0).toString(),
            contactQuery.value(1).toString(),
            contactQuery.value(2).toString(),
            contactQuery.value(3).toString()
        });
    }

    // Enumerate only peer keys from the covering index. Reading full rows through a
    // window function would parse every historical payload before applying LIMIT.
    Statement peerQuery(db_);
    peerQuery.exec(QStringLiteral("SELECT DISTINCT peer FROM messages"));
    while (peerQuery.next()) {
        const QString peer = peerQuery.value(0).toString();
        const int readLimit = perPeerLimit < std::numeric_limits<int>::max() ? perPeerLimit + 1 : perPeerLimit;
        QList<RemoteIMMessage> recent = loadRecentMessages(peer, readLimit);
        const bool hasMore = recent.size() > perPeerLimit;
        if (hasMore) recent.removeFirst();
        hasEarlier.insert(peer, hasMore);
        state.appendDatabaseHistoryPage(recent);
    }
    return hasEarlier;
}

QList<RemoteIMMessage> LocalMessageDatabase::loadRecentMessages(const QString& peer, int limit) const {
    return readHistoryRows(db_, toolScope_, peer, std::nullopt, limit).messages;
}

QList<RemoteIMMessage> LocalMessageDatabase::loadMessagesBefore(const QString& peer, qint64 beforeCreatedAt,
                                                                const QString& beforeId, int limit) const {
    return readHistoryRows(db_, toolScope_, peer, QPair<qint64, QString>{beforeCreatedAt, beforeId}, limit).messages;
}

bool LocalMessageDatabase::persistToolFrame(const QString& scope, const QString& peer,
                                           const RemoteIMMessage& message) {
    if (!isOpen() || scope.isEmpty() || peer.isEmpty() || !message.hasToolFrame ||
        message.toolFrameJson.toUtf8().size() > 8192) return false;
    const auto frame = QJsonDocument::fromJson(message.toolFrameJson.toUtf8()).object();
    const QString session = frame.value(QStringLiteral("sourceSessionId")).toString();
    const QString transfer = frame.value(QStringLiteral("transferId")).toString();
    const int index = frame.value(QStringLiteral("partIndex")).toInt(-1);
    const int count = frame.value(QStringLiteral("partCount")).toInt(0);
    if (frame.value(QStringLiteral("namespace")).toString() != QStringLiteral("multi-ai-code-tool") ||
        frame.value(QStringLiteral("version")).toInt() != 1 || session.isEmpty() || transfer.isEmpty() ||
        count < 1 || count > 128 || index < 0 || index >= count) return false;
    Transaction transaction(db_);
    if (!transaction) return false;
    Statement prune(db_);
    prune.prepare(QStringLiteral("DELETE FROM tool_event_frames WHERE received_at < ?"));
    prune.addBindValue(QDateTime::currentMSecsSinceEpoch() - 120000);
    if (!prune.exec()) return false;
    Statement budget(db_);
    if (!budget.exec(QStringLiteral("SELECT COUNT(*),COALESCE(SUM(LENGTH(CAST(frame_json AS BLOB))),0) FROM tool_event_frames")) ||
        !budget.next() || budget.value(0).toLongLong() >= 8192 || budget.value(1).toLongLong() > 8 * 1024 * 1024)
        return false;
    Statement query(db_);
    query.prepare(QStringLiteral(
        "INSERT OR IGNORE INTO tool_event_frames(scope,peer,session_id,transfer_id,part_index,"
        "frame_json,message_id,from_user,to_user,created_at,received_at) VALUES(?,?,?,?,?,?,?,?,?,?,?)"));
    query.addBindValue(scope); query.addBindValue(peer); query.addBindValue(session);
    query.addBindValue(transfer); query.addBindValue(index); query.addBindValue(message.toolFrameJson);
    query.addBindValue(message.id); query.addBindValue(message.fromUserId); query.addBindValue(message.toUserId);
    query.addBindValue(message.createdAtMillis); query.addBindValue(QDateTime::currentMSecsSinceEpoch());
    if (!query.exec()) return false;
    // Conflicting reuse of one part identity is not an idempotent retransmission.
    Statement verify(db_);
    verify.prepare(QStringLiteral("SELECT frame_json FROM tool_event_frames WHERE scope=? AND peer=? "
                                   "AND session_id=? AND transfer_id=? AND part_index=?"));
    verify.addBindValue(scope); verify.addBindValue(peer); verify.addBindValue(session);
    verify.addBindValue(transfer); verify.addBindValue(index);
    return verify.exec() && verify.next() && verify.value(0).toString() == message.toolFrameJson && transaction.commit();
}

QList<RemoteIMMessage> LocalMessageDatabase::loadToolFrames(const QString& scope, QString* error) const {
    QList<RemoteIMMessage> result;
    if (error) error->clear();
    const auto failed = [&] {
        if (error) *error = QStringLiteral("tool_restore_frames_failed");
        return QList<RemoteIMMessage>{};
    };
    if (!isOpen() || scope.isEmpty()) return failed();
    Statement query(db_);
    query.prepare(QStringLiteral("SELECT * FROM tool_event_frames WHERE scope=? AND received_at>=? "
                                  "ORDER BY received_at,session_id,transfer_id,part_index LIMIT 8192"));
    query.addBindValue(scope); query.addBindValue(QDateTime::currentMSecsSinceEpoch() - 120000);
    if (!query.exec()) return failed();
    qint64 loadedBytes = 0;
    while (query.next()) {
        const auto bytes = query.utf8TextBytes(QStringLiteral("frame_json"));
        if (bytes < 0 || bytes > 8192 || bytes > 8 * 1024 * 1024 - loadedBytes) return failed();
        loadedBytes += bytes;
        RemoteIMMessage message;
        message.id = query.value(QStringLiteral("message_id")).toString();
        message.fromUserId = query.value(QStringLiteral("from_user")).toString();
        message.toUserId = query.value(QStringLiteral("to_user")).toString();
        message.createdAtMillis = query.value(QStringLiteral("created_at")).toLongLong();
        message.hasToolFrame = true;
        message.toolFrameJson = query.value(QStringLiteral("frame_json")).toString();
        result.append(message);
    }
    if (!query.succeeded()) return failed();
    return result;
}

QList<RemoteIMMessage> LocalMessageDatabase::loadToolCards(qint64 maxJsonBytes, QString* error) const {
    QList<RemoteIMMessage> result;
    if (error) error->clear();
    const auto failed = [&] {
        if (error) *error = QStringLiteral("tool_restore_cards_failed");
        return QList<RemoteIMMessage>{};
    };
    const qint64 budget = qBound(qint64(0), maxJsonBytes, qint64(32 * 1024 * 1024));
    if (!isOpen()) return failed();
    if (budget == 0) return result;
    Statement query(db_);
    query.prepare(QStringLiteral("SELECT * FROM messages WHERE tool_card_json<>'' AND tool_card_scope=? "
                                  "ORDER BY created_at DESC,id DESC LIMIT 4096"));
    query.addBindValue(toolScope_);
    if (!query.exec()) return failed();
    qint64 loadedBytes = 0;
    while (query.next()) {
        const qint64 bytes = query.utf8TextBytes(QStringLiteral("tool_card_json"));
        if (bytes < 0) continue;
        // Keep a contiguous recent window and stop before copying the first row
        // that does not fit. This does not remove/modify any paginated history.
        if (bytes > budget - loadedBytes) break;
        result.prepend(messageFromQuery(query));
        loadedBytes += bytes;
    }
    if (!query.succeeded()) return failed();
    return result;
}

LocalToolRestoreRows LocalMessageDatabase::loadToolRestore(const QString& scope) {
    setToolScope(scope);
    LocalToolRestoreRows result;
    result.cards = loadToolCards(32 * 1024 * 1024, &result.error);
    if (!result.error.isEmpty()) return result;
    result.frames = loadToolFrames(scope, &result.error);
    result.ok = result.error.isEmpty();
    return result;
}

LocalMessagePersistenceResult LocalMessageDatabase::upsertToolCard(
    const QString& scope, const QString& peer, const QString& transferId, const RemoteIMMessage& message) {
    if (!isOpen() || scope.isEmpty() || peer.isEmpty() || !message.hasToolCard || message.hasToolFrame ||
        message.toolCardJson.isEmpty() || message.id.isEmpty() || message.fromUserId.isEmpty() || message.toUserId.isEmpty())
        return {false, false, QStringLiteral("Tool card identity is invalid")};
    // Display projections never authorize or validate durable identities.
    const auto card = QJsonDocument::fromJson(message.toolCardJson.toUtf8()).object();
    if (card.value(QStringLiteral("schema")).toString() != QStringLiteral("multi-ai-code-tool-card") ||
        card.value(QStringLiteral("scopeKey")).toString() != scope ||
        card.value(QStringLiteral("peerId")).toString() != peer ||
        card.value(QStringLiteral("cardKey")).toString() != message.id)
        return {false, false, QStringLiteral("Tool card scope is invalid")};
    Transaction transaction(db_);
    if (!transaction) return {false, false, QStringLiteral("Tool card transaction could not start")};
    Statement previous(db_);
    previous.prepare(QStringLiteral("SELECT peer,from_user,to_user,tool_card_json FROM messages WHERE id=?"));
    previous.addBindValue(message.id);
    if (!previous.exec()) return {false, false, QStringLiteral("Tool card lookup failed")};
    const bool inserted = !previous.next();
    if (!inserted && (previous.value(0).toString() != peer ||
        previous.value(1).toString() != message.fromUserId || previous.value(2).toString() != message.toUserId ||
        previous.value(3).toString().isEmpty()))
        return {false, false, QStringLiteral("Tool card conflicts with another message")};
    const auto old = QJsonDocument::fromJson(previous.value(3).toString().toUtf8()).object();
    const bool applied = inserted || (!old.value(QStringLiteral("completed")).toBool() &&
        old.value(QStringLiteral("sequence")).toDouble(-1) < card.value(QStringLiteral("sequence")).toDouble(-1));
    Statement write(db_);
    if (applied && inserted) {
        write.prepare(QStringLiteral("INSERT INTO messages(id,from_user,to_user,peer,direction,status,text,created_at,tool_card_json,tool_card_scope) "
                                      "VALUES(?,?,?,?,?,?,?,?,?,?)"));
        write.addBindValue(message.id); write.addBindValue(message.fromUserId); write.addBindValue(message.toUserId);
        write.addBindValue(peer); write.addBindValue(message.direction == RemoteIMMessageDirection::Outgoing ? 1 : 0);
        write.addBindValue(static_cast<int>(message.status)); write.addBindValue(message.text);
        write.addBindValue(message.createdAtMillis); write.addBindValue(message.toolCardJson);
        write.addBindValue(scope);
    } else if (applied) {
        write.prepare(QStringLiteral("UPDATE messages SET tool_card_json=?,text=?,status=? WHERE id=?"));
        write.addBindValue(message.toolCardJson); write.addBindValue(message.text);
        write.addBindValue(static_cast<int>(message.status)); write.addBindValue(message.id);
    }
    if (applied && !write.exec()) return {false, false, QStringLiteral("Tool card upsert failed")};
    if (!transferId.isEmpty()) {
        Statement clear(db_);
        clear.prepare(QStringLiteral("DELETE FROM tool_event_frames WHERE scope=? AND peer=? AND session_id=? AND transfer_id=?"));
        clear.addBindValue(scope); clear.addBindValue(peer);
        clear.addBindValue(card.value(QStringLiteral("sourceSessionId")).toString()); clear.addBindValue(transferId);
        if (!clear.exec()) return {false, false, QStringLiteral("Tool frame completion failed")};
    }
    if (!transaction.commit()) return {false, false, QStringLiteral("Tool card commit failed")};
    return {true, inserted, {}, applied};
}

bool LocalMessageDatabase::upsertContact(const RemoteIMContact& contact) {
    if (!isOpen() || contact.userId.trimmed().isEmpty()) return false;
    Statement query(db_);
    query.prepare(QStringLiteral(
        "INSERT INTO contacts(user_id, display_name, avatar_url) VALUES(?, ?, ?) "
        "ON CONFLICT(user_id) DO UPDATE SET "
        "display_name = CASE "
        "  WHEN excluded.display_name = excluded.user_id AND contacts.display_name <> contacts.user_id "
        "  THEN contacts.display_name ELSE excluded.display_name END, "
        "avatar_url = CASE WHEN excluded.avatar_url = '' THEN contacts.avatar_url ELSE excluded.avatar_url END"));
    query.addBindValue(contact.userId);
    query.addBindValue(contact.displayName.isEmpty() ? contact.userId : contact.displayName);
    const QString avatarUrl = contact.avatarUrl.trimmed();
    query.addBindValue(avatarUrl.isEmpty() ? QStringLiteral("") : avatarUrl);
    return query.exec();
}

bool LocalMessageDatabase::removeMessagesForPeer(const QString& userId) {
    if (!isOpen()) return false;
    Transaction transaction(db_);
    if (!transaction) return false;
    Statement deleteMessages(db_);
    deleteMessages.prepare(QStringLiteral("DELETE FROM messages WHERE peer = ?"));
    deleteMessages.addBindValue(userId);
    if (!deleteMessages.exec()) return false;
    Statement frames(db_);
    frames.prepare(QStringLiteral("DELETE FROM tool_event_frames WHERE peer=?"));
    frames.addBindValue(userId);
    if (!frames.exec()) return false;
    return transaction.commit();
}

QStringList LocalMessageDatabase::contactGroups() const {
    QStringList groups;
    if (!isOpen()) return groups;
    Statement query(db_);
    // 二级按 name 排序：sort_order 撞车或断档时顺序也是稳定的，不会每次启动跳来跳去。
    query.exec(QStringLiteral("SELECT name FROM contact_groups ORDER BY sort_order, name"));
    while (query.next()) groups.append(query.value(0).toString());
    return groups;
}

bool LocalMessageDatabase::createContactGroup(const QString& name) {
    if (!isOpen()) return false;
    const QString clean = ContactGroups::normalize(name);
    if (!ContactGroups::isAcceptableName(clean)) return false;
    Statement query(db_);
    // 新组排在末尾：创建顺序就是用户给出的顺序，无需再让他手工排一遍。
    query.prepare(QStringLiteral(
        "INSERT INTO contact_groups(name, sort_order) "
        "VALUES(?, (SELECT COALESCE(MAX(sort_order), -1) + 1 FROM contact_groups))"));
    query.addBindValue(clean);
    // 主键冲突即重名，exec 返回 false——不必先查一次。
    return query.exec();
}

bool LocalMessageDatabase::renameContactGroup(const QString& from, const QString& to) {
    if (!isOpen()) return false;
    const QString oldName = ContactGroups::normalize(from);
    const QString newName = ContactGroups::normalize(to);
    if (!ContactGroups::isAcceptableName(newName)) return false;
    if (oldName == newName) return true;

    Transaction transaction(db_);
    if (!transaction) return false;
    Statement rename(db_);
    rename.prepare(QStringLiteral("UPDATE contact_groups SET name = ? WHERE name = ?"));
    rename.addBindValue(newName);
    rename.addBindValue(oldName);
    // 目标名已存在会撞主键；此时整笔回滚，绝不把两个组悄悄合并成一个。
    if (!rename.exec() || rename.numRowsAffected() <= 0) {
        return false;
    }
    Statement move(db_);
    move.prepare(QStringLiteral("UPDATE contacts SET group_name = ? WHERE group_name = ?"));
    move.addBindValue(newName);
    move.addBindValue(oldName);
    if (!move.exec()) {
        return false;
    }
    return transaction.commit();
}

bool LocalMessageDatabase::deleteContactGroup(const QString& name) {
    if (!isOpen()) return false;
    const QString clean = ContactGroups::normalize(name);
    if (clean.isEmpty()) return false;

    // 先清成员再删组，且放在同一个事务里。顺序反过来的话，中途失败会留下一批
    // 指向已删分组的联系人；而删组顺手删人是那种一旦发生就无法挽回的事，
    // 所以这里只动 group_name，永远不碰 contacts 的行本身。
    Transaction transaction(db_);
    if (!transaction) return false;
    Statement clear(db_);
    clear.prepare(QStringLiteral("UPDATE contacts SET group_name = '' WHERE group_name = ?"));
    clear.addBindValue(clean);
    if (!clear.exec()) {
        return false;
    }
    Statement drop(db_);
    drop.prepare(QStringLiteral("DELETE FROM contact_groups WHERE name = ?"));
    drop.addBindValue(clean);
    if (!drop.exec()) {
        return false;
    }
    return transaction.commit();
}

bool LocalMessageDatabase::setContactGroup(const QString& userId, const QString& groupName) {
    if (!isOpen() || userId.trimmed().isEmpty()) return false;
    const QString clean = ContactGroups::normalize(groupName);
    // 必须是「空但非 null」的 QString：默认构造的 QString 是 null，绑定进去写的是
    // SQL NULL，而 group_name 是 NOT NULL 列，整条 UPDATE 会被约束静默拒绝——
    // 表现就是「移出分组」点了没反应。upsertContact 里的 avatar_url 同理。
    QString target = QStringLiteral("");
    if (!clean.isEmpty()) {
        // 只认已存在的分组。写入一个不存在的组名等于凭空造组，
        // 而分组的存在与否只由 contact_groups 说了算。
        Statement exists(db_);
        exists.prepare(QStringLiteral("SELECT 1 FROM contact_groups WHERE name = ?"));
        exists.addBindValue(clean);
        if (!exists.exec()) return false;
        if (exists.next()) target = clean;
        if (!exists.succeeded()) return false;
    }
    Statement query(db_);
    query.prepare(QStringLiteral("UPDATE contacts SET group_name = ? WHERE user_id = ?"));
    query.addBindValue(target);
    query.addBindValue(userId);
    return query.exec();
}

bool LocalMessageDatabase::removeContactCascade(const QString& userId) {
    if (!isOpen()) return false;
    // 两次 DELETE 是同一用户操作。第二步失败必须留下联系人及其原有消息。
    Transaction transaction(db_);
    if (!transaction) return false;
    Statement deleteMessages(db_);
    deleteMessages.prepare(QStringLiteral("DELETE FROM messages WHERE peer = ?"));
    deleteMessages.addBindValue(userId);
    if (!deleteMessages.exec()) return false;

    Statement frames(db_);
    frames.prepare(QStringLiteral("DELETE FROM tool_event_frames WHERE peer=?"));
    frames.addBindValue(userId);
    if (!frames.exec()) return false;

    Statement deleteContact(db_);
    deleteContact.prepare(QStringLiteral("DELETE FROM contacts WHERE user_id = ?"));
    deleteContact.addBindValue(userId);
    if (!deleteContact.exec()) return false;
    return transaction.commit();
}

// 作用：以稳定消息标识写入新记录并避免重复消息。
LocalMessagePersistenceResult LocalMessageDatabase::persistMessageMetadata(const RemoteIMMessage& message, const QString& peer) {
    RemoteDiagnostics::PerformanceSpan performance("history-write");
    if (message.hasToolFrame || message.hasToolCard)
        return {false, false, QStringLiteral("Tool control data requires its dedicated persistence entry")};
    if (!isOpen() || message.id.isEmpty() || message.fromUserId.isEmpty() || message.toUserId.isEmpty() || peer.isEmpty())
        return {false, false, QStringLiteral("Local message metadata storage is unavailable or identity is invalid")};
    Transaction transaction(db_);
    if (!transaction) return {false, false, QStringLiteral("Local message metadata transaction could not start")};
    Statement query(db_);
    query.prepare(QStringLiteral(
        "INSERT OR IGNORE INTO messages("
        "  id, from_user, to_user, peer, direction, status, text, created_at,"
        "  has_image, image_path, image_w, image_h, image_bytes,"
        "  has_voice, voice_path, voice_seconds,"
        "  has_file, file_path, file_name, file_mime, file_bytes,"
        "  has_video, video_path, video_name, video_cover, video_seconds, video_bytes,"
        "  approval_token, approval_actions, caption_above,"
        "  quote_msg_id, quote_sender, quote_digest, quote_kind"
        ") VALUES(?,?,?,?,?,?,?,?,?,?,?,?,?,?,?,?,?,?,?,?,?,?,?,?,?,?,?,?,?,?,?,?,?,?)"));
    query.addBindValue(message.id);
    query.addBindValue(message.fromUserId);
    query.addBindValue(message.toUserId);
    query.addBindValue(peer);
    query.addBindValue(message.direction == RemoteIMMessageDirection::Outgoing ? 1 : 0);
    query.addBindValue(static_cast<int>(message.status));
    query.addBindValue(message.text.isNull() ? QStringLiteral("") : message.text);
    query.addBindValue(message.createdAtMillis);
    query.addBindValue(message.hasImage ? 1 : 0);
    query.addBindValue(message.image.localPath);
    query.addBindValue(message.image.width);
    query.addBindValue(message.image.height);
    query.addBindValue(message.image.sizeBytes);
    query.addBindValue(message.hasVoice ? 1 : 0);
    query.addBindValue(message.voice.localPath);
    query.addBindValue(message.voice.durationSeconds);
    query.addBindValue(message.hasFile ? 1 : 0);
    query.addBindValue(message.file.localPath);
    query.addBindValue(message.file.fileName);
    query.addBindValue(message.file.mimeType);
    query.addBindValue(message.file.sizeBytes);
    query.addBindValue(message.hasVideo ? 1 : 0);
    query.addBindValue(message.video.localPath);
    query.addBindValue(message.video.fileName);
    query.addBindValue(message.video.coverPath);
    query.addBindValue(message.video.durationSeconds);
    query.addBindValue(message.video.sizeBytes);
    const QString approvalToken = message.hasApprovalRequest
        ? message.approvalRequest.token
        : message.hasApprovalDecision ? message.approvalDecision.token : QString();
    const QList<RemoteIMApprovalAction> approvalActions = message.hasApprovalRequest
        ? message.approvalRequest.actions
        : message.hasApprovalDecision
            ? QList<RemoteIMApprovalAction>{message.approvalDecision.action}
            : QList<RemoteIMApprovalAction>{};
    query.addBindValue(approvalToken);
    query.addBindValue(approvalActionsText(approvalActions));
    query.addBindValue(message.captionAbove ? 1 : 0);
    // 没有引用时写空串而不是默认构造的 QString：后者是 null，绑进去成 SQL NULL。
    // 这几列虽然可空，但读取侧统一按空串判定，混进 NULL 会让判据出现两种形状。
    query.addBindValue(message.hasQuote ? message.quote.msgId : QStringLiteral(""));
    query.addBindValue(message.hasQuote ? message.quote.senderId : QStringLiteral(""));
    query.addBindValue(message.hasQuote ? message.quote.digest : QStringLiteral(""));
    query.addBindValue(message.hasQuote ? message.quote.kind : QStringLiteral(""));
    if (!query.exec()) return {false, false, QStringLiteral("Local message metadata insert failed")};
    const bool inserted = query.numRowsAffected() > 0;
    if (!inserted) {
        Statement exists(db_);
        exists.prepare(QStringLiteral("SELECT 1 FROM messages WHERE id=? AND peer=? AND from_user=? AND to_user=? AND direction=?"));
        exists.addBindValue(message.id);
        exists.addBindValue(peer);
        exists.addBindValue(message.fromUserId);
        exists.addBindValue(message.toUserId);
        exists.addBindValue(message.direction == RemoteIMMessageDirection::Outgoing ? 1 : 0);
        if (!exists.exec() || !exists.next())
            return {false, false, QStringLiteral("Local message metadata was not inserted or confirmed as the same row")};
    }
    if (!inserted && message.createdAtMillis > 0) {
        Statement enrich(db_);
        enrich.prepare(QStringLiteral("UPDATE messages SET created_at = ? WHERE id = ?"));
        enrich.addBindValue(message.createdAtMillis);
        enrich.addBindValue(message.id);
        if (!enrich.exec()) return {false, false, QStringLiteral("Local message metadata time update failed")};
    }
    if (!transaction.commit()) return {false, false, QStringLiteral("Local message metadata transaction did not commit")};
    return {true, inserted, {}};
}

bool LocalMessageDatabase::insertMessageIfAbsent(const RemoteIMMessage& message, const QString& peer) {
    // Preserve the ordinary legacy NULL-versus-empty contract. Raw attachment
    // metadata deliberately uses the explicit metadata API with an empty body.
    if (message.text.isNull()) return false;
    const auto receipt = persistMessageMetadata(message, peer);
    return receipt.ok && receipt.inserted;
}

bool LocalMessageDatabase::adoptMessageId(const QString& oldId, const QString& newId) {
    if (!isOpen() || oldId.isEmpty() || newId.isEmpty()) return false;
    if (oldId == newId) return true;
    Transaction transaction(db_);
    if (!transaction) return false;
    Statement rename(db_);
    rename.prepare(QStringLiteral("UPDATE OR IGNORE messages SET id = ? WHERE id = ?"));
    rename.addBindValue(newId);
    rename.addBindValue(oldId);
    if (!rename.exec()) return false;
    if (rename.numRowsAffected() == 0) {
        Statement exists(db_);
        exists.prepare(QStringLiteral("SELECT 1 FROM messages WHERE id = ?"));
        exists.addBindValue(newId);
        // OR IGNORE 也可能由其它约束/trigger 触发；只有稳定 id 确实存在才允许清理旧行。
        if (!exists.exec() || !exists.next()) return false;
    }
    // 稳定 id 已存在（漫游先落库）时上面被 IGNORE，旧临时行是重复项，清掉。
    Statement cleanup(db_);
    cleanup.prepare(QStringLiteral("DELETE FROM messages WHERE id = ?"));
    cleanup.addBindValue(oldId);
    if (!cleanup.exec()) return false;
    return transaction.commit();
}

bool LocalMessageDatabase::redactMessage(const QString& id, const QString& group, const QString& peer) {
    if (!isOpen() || id.isEmpty()) return false;
    // Match a literal SDK prefix, including '#'. LIKE would treat '_' in a server ID as a wildcard.
    const int split = id.lastIndexOf('#');
    const bool tim = split > 0;
    if (tim ? group.isEmpty() == peer.isEmpty() : !id.startsWith("mi_")) return false;
    const auto key = tim ? id.left(split + 1) : id;
    QString sql = group.isEmpty()
        ? QStringLiteral("UPDATE messages SET text=?,has_image=0,image_path='',has_voice=0,voice_path='',"
            "has_file=0,file_path='',file_name='',has_video=0,video_path='',video_name='',video_cover='',"
            "approval_token='',approval_actions='',quote_msg_id='',quote_digest='',quote_sender='',quote_kind='' WHERE ")
        : QStringLiteral("UPDATE im_group_messages SET text=?,media_path='',media_name='',media_kind='',media_duration=0 WHERE ");
    sql += tim ? QStringLiteral("instr(id,?)=1") : QStringLiteral("id=?");
    if (!group.isEmpty()) sql += QStringLiteral(" AND group_id=?");
    else if (tim) sql += QStringLiteral(" AND peer=?");
    Statement query(db_);
    query.prepare(sql);
    query.addBindValue(QStringLiteral("消息已撤回"));
    query.addBindValue(key);
    if (!group.isEmpty()) query.addBindValue(group);
    else if (tim) query.addBindValue(peer);
    return query.exec();
}

bool LocalMessageDatabase::updateMessageStatus(const QString& messageId, RemoteIMMessageStatus status) {
    RemoteDiagnostics::PerformanceSpan performance("history-write");
    if (!isOpen()) return false;
    Statement query(db_);
    query.prepare(QStringLiteral("UPDATE messages SET status = ? WHERE id = ?"));
    query.addBindValue(static_cast<int>(status));
    query.addBindValue(messageId);
    return query.exec();
}

bool LocalMessageDatabase::updateMessageTime(const QString& messageId, qint64 createdAtMillis) {
    if (!isOpen() || messageId.isEmpty()) return false;
    Statement query(db_);
    query.prepare(QStringLiteral("UPDATE messages SET created_at = ? WHERE id = ? AND ? > 0"));
    query.addBindValue(createdAtMillis);
    query.addBindValue(messageId);
    query.addBindValue(createdAtMillis);
    return query.exec();
}

QList<RemoteIMGroup> LocalMessageDatabase::groups() const {
    QList<RemoteIMGroup> result;
    if (!isOpen()) return result;
    Statement query(db_);
    query.exec(QStringLiteral("SELECT group_id, name, member_count, pending_activation FROM im_groups"));
    while (query.next()) result.append({query.value(0).toString(), query.value(1).toString(),
                                        query.value(2).toInt(), query.value(3).toBool()});
    return result;
}

bool LocalMessageDatabase::upsertGroup(const RemoteIMGroup& group) {
    if (!isOpen() || group.groupId.isEmpty()) return false;
    Statement query(db_);
    query.prepare(QStringLiteral(
        "INSERT INTO im_groups(group_id, name, member_count, pending_activation) VALUES(?,?,?,?) "
        "ON CONFLICT(group_id) DO UPDATE SET name=excluded.name, "
        "member_count=excluded.member_count, pending_activation=excluded.pending_activation"));
    query.addBindValue(group.groupId);
    query.addBindValue(group.name);
    query.addBindValue(group.memberCount);
    query.addBindValue(group.pendingActivation ? 1 : 0);
    return query.exec();
}

bool LocalMessageDatabase::removeGroup(const QString& groupId) {
    if (!isOpen() || groupId.isEmpty()) return false;
    Statement query(db_);
    query.prepare(QStringLiteral("DELETE FROM im_groups WHERE group_id = ?"));
    query.addBindValue(groupId);
    return query.exec();
}

QList<RemoteIMGroupMessage> LocalMessageDatabase::groupMessagesBefore(
    const QString& groupId, qint64 beforeCreatedAt, const QString& beforeId, int limit) const {
    return readGroupHistoryRows(db_, groupId, beforeCreatedAt, beforeId, limit).messages;
}

int LocalMessageDatabase::groupMessageCount(const QString& groupId) const {
    if (!isOpen() || groupId.isEmpty()) return 0;
    Statement query(db_);
    query.prepare(QStringLiteral("SELECT COUNT(*) FROM im_group_messages WHERE group_id = ?"));
    query.addBindValue(groupId);
    return query.exec() && query.next() ? query.value(0).toInt() : 0;
}

bool LocalMessageDatabase::insertGroupMessageIfAbsent(const RemoteIMGroupMessage& message) {
    return persistGroupMessage(message).inserted;
}

LocalMessagePersistenceResult LocalMessageDatabase::persistGroupMessage(const RemoteIMGroupMessage& message) {
    if (!isOpen() || message.id.isEmpty() || message.groupId.isEmpty())
        return {false, false, QStringLiteral("Group message storage is unavailable")};
    Statement query(db_);
    query.prepare(QStringLiteral(
        "INSERT OR IGNORE INTO im_group_messages "
        "(id,group_id,sender_id,text,created_at,seq,from_self,pending,failed,media_path,media_name,media_kind,media_duration) "
        "VALUES(?,?,?,?,?,?,?,?,?,?,?,?,?)"));
    query.addBindValue(message.id);
    query.addBindValue(message.groupId);
    query.addBindValue(message.senderId);
    query.addBindValue(message.text);
    query.addBindValue(message.createdAtMillis);
    query.addBindValue(message.sequence);
    query.addBindValue(message.fromSelf ? 1 : 0);
    query.addBindValue(message.pending ? 1 : 0);
    query.addBindValue(message.failed ? 1 : 0);
    query.addBindValue(message.mediaPath);
    query.addBindValue(message.mediaName);
    query.addBindValue(message.mediaKind);
    query.addBindValue(message.durationSeconds);
    if (!query.exec()) return {false, false, QStringLiteral("Group message could not be saved")};
    return {true, query.numRowsAffected() > 0, {}};
}

LocalMessagePersistenceResult LocalMessageDatabase::persistGroupMessages(
    const QList<RemoteIMGroupMessage>& messages, const QHash<QString, QString>& previousIds, QSet<QString>* insertedIds) {
    if (insertedIds) insertedIds->clear();
    Transaction transaction(db_);
    if (!transaction) return {false, false, QStringLiteral("Group message transaction could not start")};
    QSet<QString> inserted;
    for (const auto& message : messages) {
        const auto receipt = persistGroupMessage(message);
        if (!receipt.ok) return receipt;
        if (receipt.inserted) inserted.insert(message.id);
        const QString previous = previousIds.value(message.id);
        if (!previous.isEmpty() &&
            (!adoptGroupMessageInTransaction(previous, message.id, message.createdAtMillis, message.sequence) ||
             !updateGroupMessageStatus(message.id, false, false)))
            return {false, false, QStringLiteral("Group message adoption could not be saved")};
    }
    if (!transaction.commit()) return {false, false, QStringLiteral("Group message transaction could not commit")};
    if (insertedIds) *insertedIds = inserted;
    return {true, !inserted.isEmpty(), {}};
}

bool LocalMessageDatabase::adoptGroupMessageId(const QString& oldId, const QString& remoteId,
                                                qint64 createdAtMillis, qint64 sequence) {
    if (!isOpen() || oldId.isEmpty()) return false;
    Transaction transaction(db_);
    if (!transaction || !adoptGroupMessageInTransaction(oldId, remoteId, createdAtMillis, sequence)) return false;
    return transaction.commit();
}

bool LocalMessageDatabase::adoptGroupMessageInTransaction(const QString& oldId, const QString& remoteId,
                                                         qint64 createdAtMillis, qint64 sequence) {
    Statement query(db_);
    query.prepare(QStringLiteral(
        "UPDATE OR IGNORE im_group_messages SET id=?, created_at=?, seq=?, pending=0 "
        "WHERE id=?"));
    query.addBindValue(remoteId.isEmpty() ? oldId : remoteId);
    query.addBindValue(createdAtMillis);
    query.addBindValue(sequence);
    query.addBindValue(oldId);
    if (!query.exec()) return false;
    if (!remoteId.isEmpty() && remoteId != oldId) {
        if (query.numRowsAffected() == 0) {
            Statement exists(db_);
            exists.prepare(QStringLiteral("SELECT 1 FROM im_group_messages WHERE id = ?"));
            exists.addBindValue(remoteId);
            if (!exists.exec() || !exists.next()) return false;
        }
        query.prepare(QStringLiteral("DELETE FROM im_group_messages WHERE id=?"));
        query.addBindValue(oldId);
        if (!query.exec()) return false;
    }
    return true;
}

bool LocalMessageDatabase::updateGroupMessageStatus(const QString& id, bool pending, bool failed) {
    if (!isOpen() || id.isEmpty()) return false;
    Statement query(db_);
    query.prepare(QStringLiteral("UPDATE im_group_messages SET pending=?, failed=? WHERE id=?"));
    query.addBindValue(pending ? 1 : 0);
    query.addBindValue(failed ? 1 : 0);
    query.addBindValue(id);
    return query.exec();
}

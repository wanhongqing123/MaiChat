// 文件作用：桌面端本地数据持久化；LocalMessageDatabase 负责数据库结构与读写，本文件给出其声明。
// 对外边界：本文件给出 LocalMessageDatabase 的类型和函数声明；参数、返回值和对象生命周期以此为准。
// 直接依赖：model/ChatState.h；实现与这些接口协作。
#pragma once

#include <QHash>
#include <QDeadlineTimer>
#include <QList>
#include <QSet>
#include <QString>
#include <atomic>
#include <memory>
#include <optional>

#include "model/ChatState.h"
#include "model/RemoteIMGroup.h"

struct sqlite3;

// Ordinary query contract shared by pages and Agent adapters. Timestamps are
// inclusive; continuation uses descending (created_at, id), independent of UI pages.
// Each page reads the current local store; edits between pages are visible, and
// continuation is not a retained snapshot of deleted or time-corrected records.
// An empty query browses stored messages with the remaining filters.
struct LocalMessageSearchRequest {
    QString query;
    QString peerId;
    QString kind;
    QString direction;
    std::optional<qint64> sinceMillis;
    std::optional<qint64> untilMillis;
    int limit = 50;
    QString cursor;
};

// Deliberately contains only public message content, never attachment paths,
// approval tokens or any account authentication material.
struct LocalMessageSearchMatch {
    QString id;
    QString peerId;
    QString senderId;
    QString text;
    QString kind;
    QString direction;
    qint64 createdAtMillis = 0;
};

struct LocalMessageSearchResult {
    QList<LocalMessageSearchMatch> matches;
    QString errorCode;
    QString coverage;
    bool localAvailable = false;
    bool hasMore = false;
    bool noMatches = false;
    int limit = 50;
    QString nextCursor;
};

struct LocalHistoryRows {
    QList<RemoteIMMessage> messages;
    QString errorCode;
    bool hasEarlier = false;
};
struct LocalGroupHistoryRows {
    QList<RemoteIMGroupMessage> messages;
    QString errorCode;
};

// Immutable startup/list data only. Preparing it never mutates the owner's
// ChatState, and a failed query is not an authoritative empty conversation list.
struct LocalMessageStartupRows {
    QStringList contactGroups;
    QList<RemoteIMContact> contacts;
    QList<RemoteIMMessage> previews;
    QHash<QString, bool> hasEarlier;
    QList<RemoteIMGroup> groups;
    QString errorCode;
};
struct LocalToolRestoreRows {
    QList<RemoteIMMessage> cards;
    QList<RemoteIMMessage> frames;
    QString error;
    bool ok = false;
};

// Each request owns an independent read-only handle for its query. The source
// database must remain alive through reader creation, which belongs on I/O too;
// the opened reader then retains its own identity across source-owner changes.
class LocalMessageSearchReader {
public:
    ~LocalMessageSearchReader();
    LocalMessageSearchReader(const LocalMessageSearchReader&) = delete;
    LocalMessageSearchReader& operator=(const LocalMessageSearchReader&) = delete;
    LocalMessageStartupRows startupRows(const QString& toolScope, int perPeerLimit,
                                       const std::shared_ptr<std::atomic_bool>& canceled,
                                       QDeadlineTimer deadline) const;
    // limit counts visible timeline slots. hasEarlier is computed by probing
    // the next distinct row. Optional preparation budgets apply to all raw
    // records in a folded group. Invoke only on the history worker.
    LocalHistoryRows historyPage(const QString& owner, const QString& peer, const QString& toolScope,
                                 const std::optional<QPair<qint64, QString>>& before, int limit,
                                 const std::shared_ptr<std::atomic_bool>& canceled, QDeadlineTimer deadline,
                                 quint64 preparationBytes = 0) const;
    // Only compare on this same, read-only worker connection. Unknown file
    // identity or a failed version read disables prepared group pages.
    std::optional<qint64> groupReadVersion() const;
    // Optional read-ahead returns only the ordinary page on a budget miss.
    // Both limits include the extra cursor probe.
    LocalGroupHistoryRows groupHistoryPage(const QString& groupId, const QPair<qint64, QString>& before, int limit,
                                           const std::shared_ptr<std::atomic_bool>& canceled,
                                           QDeadlineTimer deadline, int prepareLimit = 0,
                                           quint64 prepareBytes = 0) const;
    LocalMessageSearchResult search(const LocalMessageSearchRequest& request,
                                   const std::shared_ptr<std::atomic_bool>& canceled,
                                   QDeadlineTimer deadline = QDeadlineTimer(5000)) const;
private:
    friend class LocalMessageDatabase;
    LocalMessageSearchReader(sqlite3* database, QString identity);
    sqlite3* db_ = nullptr;
    QString identity_;
};

// Ordinary writer receipt: duplicate delivery and failed storage are distinct.
// Metadata is committed before a live attachment download or history fence.
struct LocalMessagePersistenceResult {
    bool ok = false;
    bool inserted = false;
    QString error;
    // Tool upserts may be valid but stale; ordinary metadata receipts keep the default.
    bool applied = true;
};

// 本地消息库（SQLite，每账号一个库文件）。
//
// Desktop IM 的历史消息不能依赖腾讯 IM SDK 的漫游拉取（只保留最近几条），
// 因此所有通讯消息即时落库；登录只加载会话预览，打开会话后再分页读取，
// 搜索独立读取本地完整范围。SDK 漫游作为补充源，按消息 id 主键去重合并。
class LocalMessageDatabase {
public:
    // dbFilePath: 库文件完整路径（父目录不存在会自动创建）。
    explicit LocalMessageDatabase(const QString& dbFilePath);
    ~LocalMessageDatabase();

    LocalMessageDatabase(const LocalMessageDatabase&) = delete;
    LocalMessageDatabase& operator=(const LocalMessageDatabase&) = delete;

    bool isOpen() const;
    // Immutable attached identity only; no stat/file-control/query on the owner.
    // Worker session opens separately validate that this source has not moved.
    QString historyDatabasePath() const;
    LocalMessagePersistenceResult persistMessageMetadata(const RemoteIMMessage& message,
                                                         const QString& peer);
    LocalMessagePersistenceResult enrichMessageAttachments(const RemoteIMMessage& message,
                                                           const QString& peer);
    // Raw fragments are stored outside messages; a completed transfer is removed
    // atomically with its canonical card upsert. Restore does not hydrate UI pages.
    bool persistToolFrame(const QString& scope, const QString& peer, const RemoteIMMessage& message);
    QList<RemoteIMMessage> loadToolFrames(const QString& scope, QString* error = nullptr) const;
    // Recent reducer restore window, bounded by actual UTF-8 JSON bytes before
    // materializing Qt strings; full durable history remains available via pages.
    QList<RemoteIMMessage> loadToolCards(qint64 maxJsonBytes = 32 * 1024 * 1024, QString* error = nullptr) const;
    LocalToolRestoreRows loadToolRestore(const QString& scope);
    // Owner files predate SDK scoping; only cards in the connected account's
    // stable SDK/owner scope participate in ordinary chat pagination.
    void setToolScope(const QString& scope) { toolScope_ = scope; }
    QString toolScope() const {
        return toolScope_;
    }
    LocalMessagePersistenceResult upsertToolCard(const QString& scope, const QString& peer,
                                                const QString& transferId, const RemoteIMMessage& message);

    // Open only: no schema migration, creation or account data changes. A null
    // reader is an unavailable store, never an authoritative empty search.
    // sessionIdentity scopes cursors to the caller's current account session.
    // Opening/stat may block: invoke on preparation I/O while retaining this
    // source object. FULLMUTEX serializes the original handle's identity checks;
    // subsequent query/JSON decoding uses only the independent reader.
    std::shared_ptr<LocalMessageSearchReader> createSearchReader(const QString& sessionIdentity = {}) const;

    // Open an existing attached database on I/O without creation or migration.
    // Each serialized persistence job owns its connection and transaction scope;
    // it cannot borrow the UI writer's transaction or switch to a replaced file.
    std::shared_ptr<LocalMessageDatabase> createWriteSession() const;

    // 联系人 + 全部消息（按 created_at 升序）恢复进 ChatState。
    void loadInto(ChatState& state) const;
    // 分页启动加载：联系人 + 每个会话最近 perPeerLimit 条。返回各会话是否还有
    // 更早的消息（供 UI 决定是否显示「加载更早」）。大历史下避免全量进内存。
    QHash<QString, bool> loadRecentInto(ChatState& state, int perPeerLimit) const;
    // 按覆盖索引读取单个会话的最近 limit 条，按时间和 id 升序返回。
    QList<RemoteIMMessage> loadRecentMessages(const QString& peer, int limit) const;
    // 键集分页取更早的消息：严格早于 (beforeCreatedAt, beforeId)，按时间升序返回，
    // 最多 limit 条。
    QList<RemoteIMMessage> loadMessagesBefore(const QString& peer,
                                              qint64 beforeCreatedAt,
                                              const QString& beforeId,
                                              int limit) const;

    bool upsertContact(const RemoteIMContact& contact);

    // ---- 联系人分组 ----
    // 分组是纯本地概念（联系人本身就不跨端同步）。空串表示未分组。

    // 自定义分组，按用户排序。「未分组」不在其中——它不是一个真的分组。
    QStringList contactGroups() const;
    // 名字会先归一化。空名以及重名都返回 false 且不写库。
    bool createContactGroup(const QString& name);
    // 事务内改组名并把成员一起迁过去。目标名不合法或已存在则返回 false。
    bool renameContactGroup(const QString& from, const QString& to);
    // 事务内先把成员置为未分组再删组——绝不删联系人。
    bool deleteContactGroup(const QString& name);
    // 把联系人移入分组；groupName 为空串即移出到未分组。
    // 分组不存在则当作未分组处理，不会凭空造出一个组。
    bool setContactGroup(const QString& userId, const QString& groupName);
    // 删除联系人并级联删除与该 peer 的全部消息。
    bool removeContactCascade(const QString& userId);
    // 仅删除与该 peer 的全部消息（联系人保留）。
    bool removeMessagesForPeer(const QString& userId);

    // 以消息 id 为主键 INSERT OR IGNORE；返回是否真的插入（false=已存在，
    // 供 SDK 漫游合并去重）。peer 为会话对端（按方向由调用方计算）。
    bool insertMessageIfAbsent(const RemoteIMMessage& message, const QString& peer);
    bool redactMessage(const QString& id, const QString& group, const QString& peer = {});
    bool updateMessageStatus(const QString& messageId, RemoteIMMessageStatus status);
    bool updateMessageTime(const QString& messageId, qint64 createdAtMillis);
    // 出站消息发送成功后把临时 UUID 主键换成 SDK 稳定 id；若稳定 id 已存在
    //（漫游先落库），删除旧临时行。
    bool adoptMessageId(const QString& oldId, const QString& newId);

    QList<RemoteIMGroup> groups() const;
    bool upsertGroup(const RemoteIMGroup& group);
    bool removeGroup(const QString& groupId);
    QList<RemoteIMGroupMessage> groupMessagesBefore(const QString& groupId,
                                                    qint64 beforeCreatedAt,
                                                    const QString& beforeId, int limit) const;
    int groupMessageCount(const QString& groupId) const;
    bool insertGroupMessageIfAbsent(const RemoteIMGroupMessage& message);
    LocalMessagePersistenceResult persistGroupMessage(const RemoteIMGroupMessage& message);
    // One durable receipt for one SDK batch. A partial failure rolls all rows
    // back; redelivery can still distinguish a duplicate from a new unread row.
    LocalMessagePersistenceResult persistGroupMessages(const QList<RemoteIMGroupMessage>& messages,
                                                       const QHash<QString, QString>& previousIds,
                                                       QSet<QString>* insertedIds);
    bool adoptGroupMessageId(const QString& oldId, const QString& remoteId,
                             qint64 createdAtMillis, qint64 sequence);
    bool updateGroupMessageStatus(const QString& id, bool pending, bool failed);

private:
    explicit LocalMessageDatabase(sqlite3* database);
    bool migrate();
    bool adoptGroupMessageInTransaction(const QString& oldId, const QString& remoteId,
                                        qint64 createdAtMillis, qint64 sequence);

    // 句柄由本对象独占；语句不跨方法逃逸。与原 Qt SQL 对象一样，调用方须串行使用。
    // 初始化/增量迁移失败时关闭句柄，isOpen() 不会把半迁移的库报告为可用。
    sqlite3* db_ = nullptr;
    QString attachedDatabasePath_;
    QString searchIdentity_;
    QString toolScope_;
};

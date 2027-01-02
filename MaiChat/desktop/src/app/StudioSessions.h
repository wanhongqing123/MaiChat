#pragma once
#include "app/WorkstationChannel.h"
#include "im/RemoteIMClient.h"
#include "model/RemoteIMMessage.h"
#include "model/ComposerAttachment.h"
#include <QHash>
#include <QJsonArray>
#include <QJsonObject>
#include <QMap>
#include <QSet>
#include <QFutureWatcher>
#include <QTimer>
#include <memory>

// Each authorized installation is a managed friend. Its conversations keep
// separate identities and must not enter the ordinary one-to-one IM store.
class StudioSessions final : public QObject {
    Q_OBJECT
  public:
    using Reply = WorkstationChannel::Reply;
    using Relay = WorkstationChannel::Relay;
    using Loader = WorkstationChannel::Loader;
    void setRelay(Relay relay) { relay_ = relay; channel_->setRelay(std::move(relay)); }
    void readCommand(const QJsonObject& card, Reply done);
    void acceptDirectory(const QString& owner, const QJsonObject& entry);
    explicit StudioSessions(std::unique_ptr<WorkstationChannel> channel, QObject* parent = nullptr);
    explicit StudioSessions(RemoteIMClient& client, QObject* parent = nullptr);
    ~StudioSessions() override;
    void configure(QString owner, QString human, Loader loader);
    void refresh();
    void list(const QString& device);
    bool select(const QString& key, const QString& recentDevice = {});
    void leave();
    QString send(QString text, const QString& path, bool image);
    QString send(QString text, const QList<ComposerAttachment>& files);
    QString sendVoice(const QString& path);
    void saveDraft(const QString& text, const QList<ComposerAttachment>& files, const QString& quote = {});
    QJsonObject draft() const;
    QString selected() const { return selected_; }
    QString currentDevice() const { return device_; }
    QString title() const;
    QList<RemoteIMMessage> messages() const;
    RemoteIMActivitySignal activity() const;
    // Live capabilities only. Never serialize a button into a conversation.
    struct Approval {
        QString room, input, id, grant, command, cwd, reason;
        qint64 expires = 0;
        bool submitted = false;
    };
    Approval approval() const;
    void decide(const Approval& shown, bool allow);
    struct Item {
        QString key, sessionId, title, detail;
        int unread = 0;
    };
    QList<Item> entries() const;
    // Present a shortcut to the original room, not another conversation store.
    struct Recent {
        QString device, key, title, preview, platform;
        int unread = 0;
        qint64 time = 0;
    };
    QList<Recent> recent() const;
    int unread() const;
    QString notice() const { return notice_; }
    // All three surfaces use the same device, even for a cached read-only room.
    // Keep presence separate from active(), which authorizes offline delivery.
    bool online(const QString& id) const { return active(id) && devices_.value(id).online; }
    // Count the last complete device catalog, never this client's recent rows.
    int sessionCount(const QString& device) const;
    QString currentPlatform() const {
        const auto platform = devices_.value(device_).platform.toLower();
        return platform.isEmpty() ? QStringLiteral("desktop") : platform;
    }
    bool showingOfflineDirectory() const { return listed(device_) && !online(device_); }
    struct Friend {
        QString device, im, name, platform;
        int unread = 0;
    };
    QList<Friend> friends(const QString& nickname) const;
    QString friendName(const QString& device, const QString& nickname) const;
    void setReading(bool reading);
  signals:
    void changed();
    // Only the live indicator changed. No directory, preview or message row did.
    void activityChanged();
    // Background attempt completed, distinct from an edit in memory.
    void draftWriteFinished(const QString& room, bool saved);
    void problem(const QString& message);

  private:
    QString submit(QString text, const QList<ComposerAttachment>& files, bool consumeDraft);
    using Device = WorkstationChannel::Device;
    using Submission = WorkstationChannel::Submission;
    using Outcome = WorkstationChannel::Outcome;
    struct Catalog {
        QString id;
        QMap<QString, QString> entries;
    };
    bool active(const QString& device) const;
    bool listed(const QString& device) const;
    void requestDirectory();
    void requestHistory();
    void loadCommand(const QString& device, const QString& room, const QJsonObject& card, Reply done);
    QMap<QString,QList<Reply>> pendingCommands_;
    QList<std::function<void()>> commandQueue_;
    void drainCommands();
    void projectHistory();
    void fetchHistoryFiles();
    QMap<QString,std::shared_ptr<class QTemporaryDir>> historyFiles_;
    QMap<QString,QJsonObject> displayRooms() const;
    // Implicitly shared Qt snapshots. Cache only display values; all grant
    // checks, reads and writes continue to use the authoritative stores.
    struct DisplayCache {
        QMap<QString,QJsonObject> live, history, merged;
        QMap<QString,QPair<qint64,QString>> previews;
        QString selected;
        QList<RemoteIMMessage> messages;
    };
    mutable DisplayCache display_;
    QPair<qint64,QString> latest(const QString& room, const QJsonArray& rows) const;
    qint64 historyCursor_ = 0;
    qint64 nextHistoryPreview_ = 0;
    bool smallHistoryPage_ = false;
    QMap<QString,QJsonObject> history_, sources_, publicRooms_;
    // One generation only. The room key includes owner, installation and
    // grant. A change of detail access also invalidates the rendered card.
    struct HistoryTool {
        QString room;
        bool withDetail;
        QJsonObject source, entry;
    };
    QHash<QString, HistoryTool> historyTools_;
    void prepareRoom(const QString& device, const QString& session);
    QString displayTitle(const QJsonObject& room) const;
    bool titleRefreshQueued_ = false;
    bool applyTitles(const QString& device, const QMap<QString, QString>& entries);
    Relay relay_;
    QMap<QString, QJsonObject> snapshots_;
    QString key(const QString& device, const QString& session) const;
    bool persist(const QString& key);
    void queueDraftWrites();
    void finishDraftWrite(const QString& id, bool canRetry = false);
    void flushDrafts();
    void updateRoster(const WorkstationChannel::Roster& devices, const QString& error);
    Outcome receive(const WorkstationChannel::Delivery& delivery);
    struct Outgoing {
        QString id, path, name;
        QByteArray data;
    };
    // Each room has one in-flight packet at the head of its own queue.
    QMap<QString, QList<Outgoing>> outgoing_;
    void dispatchNext(const QString& key);
    void completed(const QString& key, const QString& id, Submission status);
    void load(const QString& key);
    bool commitRows(const QString& key, QJsonArray rows, bool incoming);
    std::unique_ptr<WorkstationChannel> channel_;
    QString owner_, human_, root_, device_, selected_, notice_;
    QMap<QString, Device> devices_;
    QMap<QString, Catalog> pending_;
    // Keep the count only after a matching list/end, until a change or grant rotation.
    QMap<QString, int> legacyCatalogSizes_;
    QMap<QString, QJsonObject> rooms_;
    // Drafts share the room's on-disk transaction, but never its display cache.
    QMap<QString, QJsonObject> drafts_;
    QSet<QString> dirtyDrafts_;
    QSet<QString> retryDrafts_;
    QMap<QString, QFutureWatcher<bool>*> draftWrites_;
    QTimer draftTimer_;
    // Only live acknowledgements drive the spinner. History and restored
    // rows may contain old progress but cannot establish a running task.
    struct LiveActivity {
        RemoteIMActivitySignal signal;
        QString state;
        QString event;
        Approval prompt;
        QSet<QString> closed;
        bool updatePrompt(const QJsonObject& progress, const QString& room, const QString& input,
                          const QString& grant);
    };
    QMap<QString, QMap<QString, LiveActivity>> activities_;
    QSet<QString> downloading_;
    quint64 generation_ = 0;
    bool reading_ = false;
};

#pragma once

#include "im/DesktopIMBindings.h"
#include "im/RemoteMessageTransport.h"
#include "im/RemoteChatMedia.h"
#include "remote/RemoteDesktopSignal.h"
#include <QJsonArray>
#include <QJsonDocument>
#include <QMimeDatabase>
#include <QTimer>
#include <QSet>
#include <QUuid>

// This is the composition boundary between the public C++ interfaces, the
// installed platform SDK and the account-scoped HTTP and storage adapters.
class DesktopIMClient final : public QObject, public IM::IIMClient, private IM::IGroupManager,
                              private IM::IFriendshipManager, private IM::IConversationManager {
public:
    DesktopIMClient(RemoteIMClient& client, DesktopIMBindings bindings, DesktopIMSink sink,
                    IM::MessageEvents& events)
        : client_(client), sink_(std::move(sink)), events_(events), chatPost_(std::move(bindings.post)),
          sessions_(std::move(bindings.sessions)) {
        if (chatPost_) {
            native_ = std::make_unique<MaiIM::ChatClient>(events_, chatPost_, std::move(bindings.account),
                                                          makeChatTransport(), sessions_);
            QTimer::singleShot(0, this, [this] { pollChat(); });
        } else {
            messages_ = std::make_unique<PlatformMessages>(client_);
            connect(&client_, &RemoteIMClient::groupsReceived, this, sink_.directory);
            connect(&client_, &RemoteIMClient::groupUnreadReceived, this, sink_.unread);
            connect(&client_, &RemoteIMClient::customMessageReceived, this,
                    [this](const QString& peer, const QByteArray& data) {
                sink_.custom(peer, data, [](bool) {});
            });
        }
    }

    void Connect(const std::string& owner, IM::ValueCallback<bool> cb) const override {
        if (native_) native_->Connect(owner, std::move(cb));
        else IM::unsupported(cb);
    }
    void Disconnect(IM::ValueCallback<bool> cb) const override {
        if (native_) native_->Disconnect(std::move(cb));
        else IM::unsupported(cb);
    }
    IM::IMessageManager& Messages() override { return native_ ? native_->Messages() : *messages_; }
    IM::IGroupManager& Groups() override { return native_ ? native_->Groups() : static_cast<IM::IGroupManager&>(*this); }
    IM::IConversationManager& Conversations() override {
        return native_ ? native_->Conversations() : static_cast<IM::IConversationManager&>(*this);
    }
    IM::IFriendshipManager& Friends() override {
        return native_ ? native_->Friends() : static_cast<IM::IFriendshipManager&>(*this);
    }
    IM::IIMEvents& Events() override { return events_; }
    std::unique_ptr<IM::SessionTransport> CreateSessionTransport(IM::SessionTransport::Handler handler) override {
        return sessions_ ? sessions_(std::move(handler)) : nullptr;
    }

private:
    void MarkGroupRead(const std::string& group) const override {
        client_.markGroupRead(QString::fromStdString(group), {});
    }
    bool OwnsDirectoryEntry(const std::string& id) const override { return id.rfind("mig_",0)!=0; }
    void GetJoinedGroupList(IM::ValueCallback<std::vector<IM::GroupInfo>> cb) const override {
        client_.joinedGroups([cb](bool ok, const QString& error, const QList<RemoteIMGroup>& rows) {
            if (!ok) return reportFailure(cb, error);
            std::vector<IM::GroupInfo> groups;
            for (const auto& g : rows)
                groups.push_back({g.groupId.toStdString(),g.name.toStdString(),unsigned(qMax(g.memberCount,0)),
                                  g.pendingActivation,g.unreadCount});
            if (cb.OnSuccess) cb.OnSuccess(groups);
        });
    }
    void CreateGroup(const std::string& name,const std::vector<std::string>& members,const std::string&,
                     IM::ValueCallback<IM::GroupInfo> cb) const override {
        QStringList users;
        for (const auto& member : members) users << QString::fromStdString(member);
        client_.createGroup(QString::fromStdString(name),users,[cb](bool ok,const QString& error,const RemoteIMGroup& g) {
            // The server can create a group before its first notification
            // fails. Preserve its ID so a retry cannot create another group.
            if (!ok && g.groupId.isEmpty()) return reportFailure(cb, error);
            if (cb.OnSuccess) cb.OnSuccess({g.groupId.toStdString(),g.name.toStdString(),unsigned(qMax(g.memberCount,0)),
                                            !ok || g.pendingActivation,g.unreadCount,error.toStdString()});
        });
    }
    class PlatformMessages final : public IM::MessageManager {
    public:
        explicit PlatformMessages(RemoteIMClient& client)
            : IM::MessageManager(RemoteMessageTransport::chat(client)), client_(client) {}
        bool SupportsReadReceiptsFor(const std::string& id) const override {
            return client_.supportsReadReceipt(id);
        }
        void SendMessageReadReceipts(const std::string& receiver, const std::string& group,
                                     const std::string& through, IM::ValueCallback<bool> cb) const override {
            client_.sendReadReceipts(receiver, group, through, std::move(cb));
        }
        void GetMessageReadReceipts(const std::vector<std::string>& ids,
                                    IM::ValueCallback<std::vector<IM::MessageReadReceipt>> cb) const override {
            client_.queryReadReceipts(ids, std::move(cb));
        }
        void GetHistoryMessageList(const IM::HistoryOption& option,
                                   IM::ValueCallback<IM::Page<IM::ReceivedMessage>> cb) const override {
            client_.queryHistory(option, std::move(cb));
        }
    private:
        RemoteIMClient& client_;
    };
    void GetConversationList(const std::string& before, std::uint32_t count,
                             IM::ValueCallback<IM::Page<IM::Conversation>> cb) const override {
        client_.queryConversations(before, count, std::move(cb));
    }
    void GetTotalUnreadMessageCount(IM::ValueCallback<std::uint64_t> cb) const override {
        client_.queryTotalUnread(std::move(cb));
    }

    template<class T> static void reportFailure(const IM::ValueCallback<T>& cb,const QString& error) {
        if (cb.OnError) cb.OnError(IM::SendError::Rejected,error.toStdString());
    }
    static RemoteIMCompletion completion(IM::ValueCallback<bool> callback) {
        return [callback](bool ok,const QString& error) {
            if (!ok) return reportFailure(callback,error);
            if (callback.OnSuccess) callback.OnSuccess(true);
        };
    }
    void RefreshFriendList() const override { client_.refreshFriendList(); }
    void AddFriend(const std::string& id,IM::ValueCallback<bool> cb) const override {
        client_.requestFriend(QString::fromStdString(id),completion(std::move(cb)));
    }
    void DeleteFriend(const std::string& id,IM::ValueCallback<bool> cb) const override {
        client_.deleteContact(QString::fromStdString(id),completion(std::move(cb)));
    }
    void DecideApplication(const std::string& id,bool accept,IM::ValueCallback<bool> cb) const override {
        client_.decideFriendRequest(QString::fromStdString(id),accept,completion(std::move(cb)));
    }
    void GetFriendApplicationList(IM::ValueCallback<std::vector<IM::FriendApplication>> cb) const override {
        client_.friendRequests([cb](bool ok,const QString& error,const QList<RemoteIMFriendRequest>& rows) {
            if (!ok) return reportFailure(cb,error);
            std::vector<IM::FriendApplication> requests;
            for (const auto& row : rows)
                requests.push_back({row.userId.toStdString(),row.displayName.toStdString(),
                                    row.avatarUrl.toStdString(),row.message.toStdString()});
            if (cb.OnSuccess) cb.OnSuccess(requests);
        });
    }

    IM::MessageManager::Transport makeChatTransport();
    void pollChat(QString cursor = {});
    RemoteIMClient& client_;
    const DesktopIMSink sink_;
    IM::MessageEvents& events_;
    const DesktopChatPost chatPost_;
    const DesktopSessionFactory sessions_;
    std::unique_ptr<IM::IMessageManager> messages_;
    std::unique_ptr<MaiIM::ChatClient> native_;
    QSet<QString> chatDownloads_;
};

inline IM::MessageManager::Transport DesktopIMClient::makeChatTransport() {
    if (!chatPost_) return {};
    return [this](const MaiIM::OutgoingMessage& item, MaiIM::SendCallback done) {
        const auto generation = sink_.generation();
        const QPointer<DesktopIMClient> guard(this);
        RemoteChatMedia::prepare(this, item, [this, generation, guard, done](const MaiIM::OutgoingMessage& ready) {
            if (!guard || sink_.generation() != generation || !sink_.ready()) return;
            // A completed PUT must never submit into a replacement login.
            auto post = [guard, generation](std::string action, std::string body, MaiIM::ChatReply reply) {
                if (!guard || !guard->sink_.ready() || generation != guard->sink_.generation()) return;
                guard->chatPost_(action, body, [guard, generation, reply](int status, std::string data) {
                    if (guard && guard->sink_.generation() == generation) reply(status, std::move(data));
                });
            };
            MaiIM::ChatTransport(post, RemoteChatMedia::objects(this))(ready, done);
        });
    };
}

inline void DesktopIMClient::pollChat(QString cursor) {
    if (!chatPost_) return;
    if (!sink_.ready() || !sink_.hasStore()) {
        QTimer::singleShot(2000, this, [this] { pollChat(); });
        return;
    }
    const auto generation = sink_.generation();
    const auto owner = sink_.owner();
    const QPointer<DesktopIMClient> self(this);
    const auto schedule = [self, generation](int delay, const QString& next) {
        if (!self) return;
        QTimer::singleShot(delay, self, [self, generation, next] {
            if (self) self->pollChat(self->sink_.generation() == generation ? next : QString{});
        });
    };
    // The SDK validates the address, file metadata and pagination. The host
    // alone knows when the row has been saved for this particular login.
    native_->Poll(owner.toStdString(), cursor.toStdString(), {
      [self, generation, owner, schedule](const IM::Page<MaiIM::ChatClient::Delivery>& page) {
        if (!self) return;
        schedule(page.isFinished ? 2000 : 200, QString::fromStdString(page.nextCursor));
        for (const auto& item : page.items) {
            if (!self || self->sink_.generation() != generation || !self->sink_.ready() ||
                self->sink_.owner() != owner) return;
            const auto& message = item.message;
            const auto& draft = message.content;
            const auto delivery = QString::fromStdString(item.ticket);
            const auto id = QString::fromStdString(message.messageID);
            const auto sender = QString::fromStdString(message.sender);
            const auto group = QString::fromStdString(message.groupID);
            const auto content = QString::fromStdString(draft.kind == IM::MessageKind::Custom ? draft.data : draft.text);
            const auto created = message.timestampMillis;
            const auto settle = [self, generation, owner, delivery](bool ok) {
                if (!self || self->sink_.generation() != generation || !self->sink_.ready() ||
                    self->sink_.owner() != owner) return;
                self->native_->SettleDelivery(delivery.toStdString(), ok);
            };
            if (message.recalled) {
                self->sink_.recall(id,group,settle);
                continue;
            }
            // A custom control message never becomes human text, including
            // when this client cannot resolve a matching application handler.
            if (draft.kind == IM::MessageKind::Custom && group.isEmpty() &&
                QJsonDocument::fromJson(content.toUtf8()).object()["ns"] == "maichat.session.relay") {
                self->sink_.custom(sender, content.toUtf8(), settle);
                continue;
            }
            if (!item.media.empty() && !RemoteDesktopSignals::isSignalText(content)) {
                if (self->chatDownloads_.contains(delivery)) continue;
                const auto name = QString::fromStdString(draft.fileName);
                if (name.isEmpty() || name != QFileInfo(name).fileName() || name == "." || name == "..") continue;
                const auto root = QStandardPaths::writableLocation(QStandardPaths::AppDataLocation);
                if (root.isEmpty()) continue;
                const auto path = root + "/ChatFiles/" + RemoteChatMedia::digest(owner.toUtf8() + '/' + id.toUtf8()) + '/' + name;
                self->chatDownloads_.insert(delivery);
                MaiIM::DownloadFile(self->chatPost_, RemoteChatMedia::objects(self),
                    item.media, path.toStdString(),
                    [=](bool ok) {
                        if (!self) return;
                        self->chatDownloads_.remove(delivery);
                        if (!ok || generation != self->sink_.generation() || !self->sink_.ready()) return settle(false);
                        if (!group.isEmpty()) {
                            RemoteIMGroupMessage m;
                            m.id=id; m.groupId=group; m.senderId=sender; m.createdAtMillis=created;
                            m.mediaPath=path; m.mediaName=name; m.durationSeconds=int(draft.duration);
                            m.mediaKind=draft.kind==IM::MessageKind::Image?"image":draft.kind==IM::MessageKind::Sound?"voice":
                                        draft.kind==IM::MessageKind::Video?"video":"file";
                            m.text=content.trimmed().isEmpty() ? name : content;
                            self->sink_.group(m,settle);
                            return;
                        }
                        RemoteIMMessage row;
                        row.id = id;
                        row.fromUserId = sender;
                        row.toUserId = owner;
                        row.createdAtMillis = created;
                        row.origin = RemoteIMMessageOrigin::Human;
                        row.text = content;
                        row.captionAbove = draft.captionAbove;
                        const auto size = qint64(draft.sizeBytes);
                        if (draft.kind == IM::MessageKind::Image) {
                            row.hasImage = true;
                            row.image = {path, 0, 0, size};
                        } else if (draft.kind == IM::MessageKind::Sound) {
                            row.hasVoice = true;
                            row.voice = {path, int(draft.duration)};
                        } else if (draft.kind == IM::MessageKind::Video) {
                            row.hasVideo = true;
                            row.video = {path, name, {}, int(draft.duration), size};
                        } else {
                            row.hasFile = true;
                            row.file = {path, name, QMimeDatabase().mimeTypeForFile(path).name(), size};
                        }
                        self->sink_.incoming(row, settle);
                    });
                continue;
            }
            if (draft.kind != IM::MessageKind::Text || RemoteDesktopSignals::isSignalText(content)) {
                settle(false);
                continue;
            }
            if (!group.isEmpty()) {
                RemoteIMGroupMessage row;
                row.id = id;
                row.groupId = group;
                row.senderId = sender;
                row.text = content;
                row.createdAtMillis = created;
                self->sink_.group(row, settle);
                continue;
            }
            RemoteIMMessage row;
            row.id = id;
            row.fromUserId = sender;
            row.toUserId = owner;
            row.text = content;
            row.createdAtMillis = created;
            row.origin = RemoteIMMessageOrigin::Human;
            if (draft.quote) {
                const auto& quote = *draft.quote;
                row.hasQuote = true;
                row.quote = {QString::fromStdString(quote.messageID), QString::fromStdString(quote.senderID),
                             QString::fromStdString(quote.digest), QString::fromStdString(quote.kind)};
            }
            self->sink_.incoming(row, settle);
        }
      },
      [schedule](IM::SendError, const std::string&) { schedule(5000, {}); }
    });
}

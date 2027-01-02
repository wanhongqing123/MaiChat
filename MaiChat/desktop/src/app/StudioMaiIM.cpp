// Qt adapter for the shared Studio SDK. The account client supplies POST
// authorization; the object store never receives it.
#include "app/StudioSessions.h"
#include "../../../MaiIM/MaiIM.h"
#include "im/RemoteIMClient.h"
#include <QRegularExpression>
#include "im/RemoteMessageTransport.h"
#include "im/RemoteChatMedia.h"
#include <QFile>
#include <QFutureWatcher>
#include <QJsonArray>
#include <QJsonDocument>
#include <QPointer>
#include <QTimer>
#include <QtConcurrent>
#include <utility>

namespace {
std::string bytes(const QJsonObject& obj) {
    return QJsonDocument(obj).toJson(QJsonDocument::Compact).toStdString();
}
QJsonObject parse(const std::string& value) {
    return QJsonDocument::fromJson(QByteArray::fromStdString(value)).object();
}
bool transfer(const QJsonObject& req, const QString& path) {
    return RemoteChatMedia::transfer(req["url"].toString().toUtf8(), path, req["size"].toInteger(),
                                     req["method"] == "PUT");
}
bool validId(const QString& id) {
    static const QRegularExpression pattern("^[a-zA-Z0-9_:@.-]{1,96}\\z");
    return pattern.match(id).hasMatch() &&
           !QStringList{".", "..", "__proto__", "prototype", "constructor"}.contains(id);
}

class InstalledChannel final : public WorkstationChannel {
public:
    explicit InstalledChannel(RemoteIMClient& client) : client_(client) {
        connect(&client_, &RemoteIMClient::studioReceived, this,
                [this](QString login, QString sender, QByteArray data, QString url, QString name, qint64 size) {
                    if (human_.isEmpty() || login != human_ || data.size() > 10000) return;
                    auto dispatch = [this, login, sender, data, url, name, size] {
                        if (login != human_ || !receive_) return;
                        const auto obj = QJsonDocument::fromJson(data).object();
                        const bool file = obj.contains("studio");
                        const auto frame = file ? obj["studio"].toObject() : obj;
                        const auto device = frame["from"].toObject()["device"].toString();
                        if (!active(device) || native_.contains(device) || devices_[device].im != sender) return;
                        Delivery item{sender, data, false, name, size, {}, {}};
                        if (file) {
                            if (url.isEmpty() || data.size() > 1000) return;
                            item.download = [this, url, size](QString path, Finish done) {
                                client_.downloadStudio(url, path, size, [done](bool ok, const QString&) { done(ok); });
                            };
                        }
                        receive_(item);
                    };
                    // Offline legacy events can arrive before the first roster.
                    if (!refreshing_ || !devices_.isEmpty())
                        dispatch();
                    else if (waitingForRoster_.size() < 128)
                        waitingForRoster_.push_back(dispatch);
                });
    }
    void subscribe(Changed roster, Receiver receive) override {
        changed_ = std::move(roster);
        receive_ = std::move(receive);
    }
    void setRelay(Relay relay) override {
        relay_ = std::move(relay);
    }
    void configure(QString owner, QString login, Loader loader) override {
        ++generation_;
        ++refreshID_;
        waitingForRoster_.clear();
        devices_.clear();
        native_.clear();
        inbox_.reset();
        refreshing_ = false;
        nextRoster_ = 0;
        owner_ = owner;
        human_ = login;
        loader_ = std::move(loader);
        if (relay_ && loader_) QTimer::singleShot(1000, this, [this, g = generation_] { poll(g); });
    }
    void refresh() override;
    void send(const QString&, const QByteArray&, const QString&, const QString&, Submitted) override;

private:
    bool active(const QString& device) const {
        return devices_.value(device).expires > QDateTime::currentMSecsSinceEpoch();
    }
    void updateRoster(const QJsonObject&, const QString&);
    void installRelay();
    void poll(quint64 generation);
    void drive(MaiIM::Step step, QString path, Reply done);
    MaiIM::MessageManager::Transport studioTransport(const QString&, const Device&);
    void acceptMail(const MaiIM::Message&);
    void acknowledge(const QString&);
    void postpone(const QString&);
    RemoteIMClient& client_;
    const QString pin_ = qEnvironmentVariable("MAICHAT_STUDIO_TRANSPORT");
    QString owner_, human_;
    Changed changed_;
    Receiver receive_;
    Relay relay_;
    Loader loader_;
    Roster devices_;
    QSet<QString> native_;
    std::shared_ptr<MaiIM::Client> inbox_;
    QJsonObject nativePeers_, nativeGrants_;
    qint64 nextRoster_ = 0;
    quint64 generation_ = 0, refreshID_ = 0;
    QList<std::function<void()>> waitingForRoster_;
    bool refreshing_ = false, defer_ = false;
};

void InstalledChannel::refresh() {
    if (!loader_) return changed_({}, tr("请先登录 MaiChat"));
    const auto serial = ++refreshID_;
    refreshing_ = true;
    loader_([self = QPointer<InstalledChannel>(this), serial](QJsonObject data, QString error) {
        if (!self || self->refreshID_ != serial) return;
        self->refreshing_ = false;
        const auto buffered = std::exchange(self->waitingForRoster_, {});
        self->updateRoster(data, error);
        for (const auto& resume : buffered) {
            if (!self || self->refreshID_ != serial) break;
            resume();
        }
    });
}

void InstalledChannel::updateRoster(const QJsonObject& r, const QString& error) {
    if (!error.isEmpty() || r["app_id"] != "maistudio" || r["owner_id"] != owner_ || r["human"] != human_ ||
        r["mock"].toBool() || !r["devices"].isArray()) {
        devices_.clear();
        installRelay();
        native_.clear();
        changed_({}, error.isEmpty() ? tr("暂时无法验证授权设备") : error);
        return;
    }
    QSet<QString> native;
    QMap<QString, Device> fresh;
    QSet<QString> peers;
    for (auto item : r["devices"].toArray()) {
        const auto obj = item.toObject();
        const auto id = obj["device_id"].toString(), im = obj["im_user_id"].toString();
        const auto expires = obj["expires"].toInteger();
        if (expires <= QDateTime::currentMSecsSinceEpoch()) continue;
        const auto route = maiim_resolve_route("studio", obj["transport"].toString().toUtf8().constData(), "custom", 0);
        const auto grant = obj["grant_id"].toString();
        if (route == MaiIMUnsupported || (r["delivery_version"].toInt() >= 2 && !validId(grant)) || !validId(id) ||
            !validId(im) || im == human_ || QStringList{"owner", "catalog", "inbox"}.contains(id) ||
            fresh.contains(id) || peers.contains(im)) {
            updateRoster({}, tr("授权设备信息异常"));
            return;
        }
        fresh.insert(id, {obj["device_name"].toString(), im, obj["platform"].toString(), expires, grant,
                          obj["online"].toBool(true), route == MaiIMNative});
        if (route == MaiIMNative) native.insert(id);
        peers.insert(im);
    }
    // A test pin can only restrict installed routes, never change a route.
    for (auto it = fresh.begin(); it != fresh.end();) {
        const auto route = native.contains(it.key()) ? "maiim" : "tencent";
        if (!pin_.isEmpty() && pin_ != "auto" && pin_ != route)
            it = fresh.erase(it);
        else
            ++it;
    }
    devices_ = fresh;
    native_ = native;
    defer_ = r["delivery_version"].toInt() >= 2;
    nextRoster_ = QDateTime::currentMSecsSinceEpoch() + 30000;
    installRelay();
    changed_(devices_, {});
}

void InstalledChannel::installRelay() {
    QJsonObject peers, grants;
    for (auto it = devices_.cbegin(); it != devices_.cend(); ++it)
        if (native_.contains(it.key()) && active(it.key())) {
            peers.insert(it.key(), it->im);
            if (!it->grant.isEmpty()) grants.insert(it.key(), it->grant);
        }
    if (peers == nativePeers_ && grants == nativeGrants_ && inbox_ && inbox_->IsLoggedIn()) return;
    nativePeers_ = peers;
    nativeGrants_ = grants;
    inbox_.reset();
    if (!relay_ || peers.isEmpty()) return;
    inbox_ = std::make_shared<MaiIM::Client>(bytes({{"self", human_},
                                                    {"human", human_},
                                                    {"device", "owner"},
                                                    {"peers", peers},
                                                    {"grants", grants},
                                                    {"sync_inputs", true},
                                                    {"expires", QDateTime::currentMSecsSinceEpoch() + 86400000}}));
    inbox_->AddAdvancedMsgListener([this](const MaiIM::Message& message) { acceptMail(message); });
}

void InstalledChannel::drive(MaiIM::Step step, QString path, Reply done) {
    const auto out = parse(step.json);
    if (!inbox_ || !relay_ || !out["ok"].toBool()) return done(out, tr("MaiIM 消息未确认，请稍后重试"));
    if (out.contains("result")) return done(out["result"].toObject(), {});
    const auto request = out["request"].toObject();
    auto complete = [self = QPointer<InstalledChannel>(this), client = inbox_, path, done,
                     ticket = out["ticket"].toString().toStdString()](int status, QJsonObject body, qint64 size = 0) {
        if (!self) return;
        if (client != self->inbox_) return done({}, self->tr("设备名录已更新"));
        auto result = client->Complete(ticket, status, bytes(body), size);
        if (self && client == self->inbox_) self->drive(result, path, done);
    };
    if (request["method"] == "POST") return relay_(request["path"].toString(), request["body"].toObject(), complete);
    auto* task = new QFutureWatcher<bool>(this);
    connect(task, &QFutureWatcher<bool>::finished, this, [task, request, complete] {
        task->deleteLater();
        complete(task->result() ? 200 : 0, {}, request["size"].toInteger());
    });
    task->setFuture(QtConcurrent::run([request, path] { return transfer(request, path); }));
}

void InstalledChannel::poll(quint64 generation) {
    if (!relay_ || generation != generation_ || human_.isEmpty()) return;
    auto again = [self = QPointer<InstalledChannel>(this), generation](QJsonObject page, QString error) {
        if (!self || self->generation_ != generation) return;
        if (page["needs_roster"].toBool() && !self->refreshing_) self->refresh();
        const int delay = error.isEmpty() && page["more"].toBool() && !page["needs_roster"].toBool() ? 200 : 2000;
        QTimer::singleShot(delay, self, [self, generation] {
            if (self) self->poll(generation);
        });
    };
    // Refresh quietly so a newly authorized installation can receive messages
    // without disturbing a draft or clearing a working list on a network error.
    const auto at = QDateTime::currentMSecsSinceEpoch();
    if (at >= nextRoster_ && !refreshing_ && loader_) {
        nextRoster_ = at + 30000;
        const auto serial = ++refreshID_;
        loader_([self = QPointer<InstalledChannel>(this), serial](QJsonObject roster, QString error) {
            if (self && serial == self->refreshID_ && error.isEmpty()) self->updateRoster(roster, error);
        });
    }
    if (!inbox_ || !inbox_->IsLoggedIn()) {
        QTimer::singleShot(15000, this, [this, generation] { poll(generation); });
        return;
    }
    drive(inbox_->Poll(), {}, again);
}

void InstalledChannel::acknowledge(const QString& id) {
    if (inbox_ && !id.isEmpty()) drive(inbox_->Ack({id.toStdString()}), {}, [](QJsonObject, QString) {});
}

void InstalledChannel::postpone(const QString& id) {
    if (defer_ && inbox_ && !id.isEmpty())
        drive(inbox_->Defer({id.toStdString()}, 3000), {}, [](QJsonObject, QString) {});
}

void InstalledChannel::acceptMail(const MaiIM::Message& message) {
    const auto m = parse(message.json), frame = m["frame"].toObject(), a = m["attachment"].toObject();
    const auto sender = m["sender"].toString(), delivery = m["id"].toString();
    const bool copy = m["projection"].toBool();
    const auto device = frame[copy ? "to" : "from"].toObject()["device"].toString();
    if (!receive_ || !active(device) || !native_.contains(device)) return;
    const auto peer = devices_.value(device);
    if (copy ? (sender != human_ || peer.grant.isEmpty() || m["target_grant"] != peer.grant)
             : (sender != peer.im || (m.contains("source_grant") && m["source_grant"] != peer.grant)))
        return;
    // Legacy deliveries without a grant may still update activity. Never
    // treat unbound progress as an actionable authorization request.
    if (frame["kind"] == "progress" && !peer.grant.isEmpty() && !m.contains("source_grant")) {
        const auto state = QJsonDocument::fromJson(frame["text"].toString().toUtf8()).object();
        if (state.contains("approval") || state.contains("approvalClosed")) return acknowledge(delivery);
    }
    Delivery item;
    item.sender = sender;
    item.projection = copy;
    // Never settle a delivery against a replacement SDK or a new login.
    item.settle = [self = QPointer<InstalledChannel>(this), sdk = inbox_, delivery](bool stored) {
        if (!self || sdk != self->inbox_) return;
        if (stored)
            self->acknowledge(delivery);
        else
            self->postpone(delivery);
    };
    if (a.isEmpty()) {
        item.data = QByteArray::fromStdString(bytes(frame));
    } else {
        item.name = a["name"].toString();
        item.size = a["size"].toInteger();
        item.data = QByteArray::fromStdString(bytes({{"namespace", "multi-ai-code"},
                                                     {"version", 2},
                                                     {"origin", copy ? "human" : "machine"},
                                                     {"studio", frame},
                                                     {"attachment", a}}));
        item.download = [this, message](QString path, Finish done) {
            drive(inbox_->DownloadFile(message), path, [done](QJsonObject, QString error) { done(error.isEmpty()); });
        };
    }
    const auto status = receive_(item);
    if (status != Outcome::Downloading) item.settle(status == Outcome::Stored);
}

// The roster already selected one provider. Neither the transport nor a
// failed callback is allowed to re-select a different installation.
MaiIM::MessageManager::Transport InstalledChannel::studioTransport(const QString& device, const Device& peer) {
    if (!native_.contains(device)) return RemoteMessageTransport::legacyStudio(client_);
    return [this, device, peer](const MaiIM::OutgoingMessage& request, MaiIM::SendCallback cb) {
        const auto& draft = request.message;
        const bool file = draft.kind == MaiIM::MessageKind::File;
        if (!inbox_) return cb.OnError(MaiIM::SendError::Unavailable, tr("MaiIM 未连接").toStdString());
        if (request.receiver != peer.im.toStdString() || (!file && draft.kind != MaiIM::MessageKind::Custom))
            return cb.OnError(MaiIM::SendError::Unsupported, {});
        const auto payload = parse(file ? draft.cloudCustomData : draft.data);
        const auto frame = file ? payload["studio"].toObject() : payload;
        if (frame["to"].toObject()["device"].toString() != device)
            return cb.OnError(MaiIM::SendError::InvalidArgument, {});
        MaiIM::Message message;
        if (file) {
            message = inbox_->CreateFileMessage(bytes(frame), bytes(payload["attachment"].toObject()));
        } else if (frame["kind"] == "input" && !peer.grant.isEmpty()) {
            const auto room = frame["to"].toObject()["session"].toString();
            const MaiIM::SessionRoute target{{device.toStdString(), room.toStdString(), peer.grant.toStdString()}, {}};
            message = inbox_->CreateSessionTextMessage(target, frame["text"].toString().toStdString(),
                                                       frame["id"].toString().toStdString());
            // Preserve the application header across the SDK's address
            // construction. Its verified route and grant remain untouched.
            if (message && frame.contains("conversation")) {
                auto bound = parse(message.json);
                auto inner = bound["frame"].toObject();
                inner["conversation"] = frame["conversation"];
                bound["frame"] = inner;
                message.json = bytes(bound);
            }
        } else {
            message = inbox_->CreateCustomMessage(draft.data);
        }
        if (!message) return cb.OnError(MaiIM::SendError::InvalidArgument, {});
        // CreateCustomMessage binds the SDK roster outside the nine-field
        // frame. Check the exact grant before submitting even a single byte.
        if (frame["kind"] == "approval_decision" && parse(message.json)["target_grant"] != peer.grant)
            return cb.OnError(MaiIM::SendError::InvalidArgument, {});
        drive(inbox_->SendMessage(message), QString::fromStdString(draft.path),
              [cb](QJsonObject response, QString error) {
                  if (!error.isEmpty()) {
                      const auto code = response["outcome_unknown"].toBool() ? MaiIM::SendError::OutcomeUnknown
                                                                             : MaiIM::SendError::Rejected;
                      return cb.OnError(code, error.toStdString());
                  }
                  cb.OnSuccess({response["id"].toString().toStdString(), 0});
              });
    };
}

void InstalledChannel::send(const QString& device, const QByteArray& data, const QString& path, const QString& name,
                            Submitted done) {
    if (!active(device)) return done(Submission::Failed);
    // Both providers must enforce the same endpoint even for a forged
    // envelope passed by a local caller.
    const auto payload = QJsonDocument::fromJson(data).object();
    const auto frame = path.isEmpty() ? payload : payload["studio"].toObject();
    if (frame["to"].toObject()["device"].toString() != device ||
        frame["from"].toObject()["device"] != "owner")
        return done(Submission::Failed);
    const auto peer = devices_.value(device);
    if (frame["kind"] == "approval_decision" &&
        (!peer.native || !peer.online || peer.grant.isEmpty() || !path.isEmpty()))
        return done(Submission::Failed);
    using Manager = MaiIM::MessageManager;
    auto draft = path.isEmpty() ? Manager::CreateCustomMessage(data.toStdString())
                                : Manager::CreateFileMessage(path.toStdString(), name.toStdString());
    if (!path.isEmpty()) draft.cloudCustomData = data.toStdString();
    Manager(studioTransport(device, peer))
        .SendMessage(std::move(draft), peer.im.toStdString(), {},
                     {[done](const MaiIM::SendReceipt&) { done(Submission::Accepted); },
                      [done](MaiIM::SendError error, const std::string&) {
                          done(error == MaiIM::SendError::OutcomeUnknown ? Submission::Unknown : Submission::Failed);
                      }});
}

}  // namespace

// Composition root retained for existing callers and UI tests.
StudioSessions::StudioSessions(RemoteIMClient& client, QObject* parent)
    : StudioSessions(std::make_unique<InstalledChannel>(client), parent) {}

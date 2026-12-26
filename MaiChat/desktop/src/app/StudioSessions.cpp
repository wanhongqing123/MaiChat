#include "im/AttachmentMetadata.h"
#include "app/StudioSessions.h"
#include <QCryptographicHash>
#include <QDir>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QMimeDatabase>
#include <QPointer>
#include <QRegularExpression>
#include <QSaveFile>
#include <QStandardPaths>
#include <QTimer>
#include <QUuid>
#include <algorithm>
#include <utility>

namespace {
using IMMetadata::validFile;
QString digest(const QString& text) {
    return QString::fromLatin1(QCryptographicHash::hash(text.toUtf8(), QCryptographicHash::Sha256).toHex());
}
QString uuid() {
    return QUuid::createUuid().toString(QUuid::WithoutBraces);
}
qint64 now() {
    return QDateTime::currentMSecsSinceEpoch();
}
QByteArray encode(const QJsonObject& value) {
    return QJsonDocument(value).toJson(QJsonDocument::Compact);
}
bool validId(const QString& id) {
    static const QRegularExpression pattern("^[a-zA-Z0-9_:@.-]{1,96}\\z");
    return pattern.match(id).hasMatch() &&
           !QStringList{".", "..", "__proto__", "prototype", "constructor"}.contains(id);
}
bool imageMatches(const QString& file, const QString& name) {
    const auto mime = QMimeDatabase().mimeTypeForFile(file, QMimeDatabase::MatchContent).name();
    const auto suffix = QFileInfo(name).suffix().toLower();
    return mime == "image/" + (suffix == "jpg" ? QString("jpeg") : suffix);
}
QJsonObject frame(const QString& device, const QString& session, const QString& kind, const QString& text) {
    return {{"ns", "maistudio.session"},
            {"v", 1},
            {"id", uuid()},
            {"kind", kind},
            {"text", text},
            {"from", QJsonObject{{"device", "owner"}, {"session", "inbox"}}},
            {"to", QJsonObject{{"device", device}, {"session", session}}}};
}
int requestRow(const QJsonArray& rows, const QString& id) {
    if (!validId(id))
        return -1;
    for (int i = rows.size() - 1; i >= 0; --i) {
        auto row = rows.at(i).toObject();
        if (row["out"].toBool() && row["id"] == id)
            return i;
    }
    return -1;
}
} // namespace

StudioSessions::StudioSessions(RemoteIMClient& client, QObject* parent) : QObject(parent), client_(client) {
    connect(&client_, &RemoteIMClient::studioReceived, this,
        [this](QString login,QString sender,QByteArray data,QString url,QString name,qint64 size) {
            receive(login,sender,data,url,name,size);
        });
}

void StudioSessions::configure(QString owner, QString human, Loader loader) {
    nextRoster_ = 0;
    inbox_.reset();
    nativePeers_ = {};
    nativeGrants_ = {};
    loader_ = std::move(loader);
    ++generation_;
    ++refreshID_;
    owner_ = owner;
    human_ = human;
    pending_.clear();
    waitingForRoster_.clear();
    refreshing_ = false;
    devices_.clear();
    rooms_.clear();
    downloading_.clear();
    device_.clear();
    selected_.clear();
    notice_.clear();
    reading_ = false;
    root_.clear();
    const auto base = QStandardPaths::writableLocation(QStandardPaths::AppLocalDataLocation);
    if (owner.isEmpty() || human.isEmpty() || base.isEmpty())
        return;
    root_ = base + "/Studio/" + digest(owner + "/" + human);
    if (!QDir().mkpath(root_))
        root_.clear();
    if (relay_ && loader_ && !root_.isEmpty())
        QTimer::singleShot(1000,this,[this,g=generation_]{poll(g);});
}

bool StudioSessions::active(const QString& device) const {
    return devices_.contains(device) && devices_.value(device).expires > now();
}
QString StudioSessions::key(const QString& device, const QString& session) const {
    // A new authorization must not restore the previous grant's waiting jobs.
    const auto peer=devices_.value(device);
    const auto suffix=peer.grant.isEmpty()?QString():("/"+peer.grant);
    return digest(owner_ + "/" + human_ + "/" + device + "/" + peer.im + "/" + session + suffix);
}
void StudioSessions::refresh() {
    if (root_.isEmpty() || !loader_) {
        notice_ = tr("请先登录 MaiChat");
        emit changed();
        return;
    }
    const auto serial = ++refreshID_;
    refreshing_ = true;
    notice_ = tr("正在获取授权设备…");
    emit changed();
    loader_([self = QPointer<StudioSessions>(this), serial](QJsonObject data, QString error) {
        if (!self || self->refreshID_ != serial)
            return;
        self->refreshing_ = false;
        const auto buffered = std::exchange(self->waitingForRoster_, {});
        self->updateRoster(data, error);
        for (const auto& resume : buffered) {
            if (!self || self->refreshID_ != serial)
                break;
            resume();
        }
    });
}

void StudioSessions::updateRoster(const QJsonObject& r, const QString& error) {
    if (!error.isEmpty() || r["app_id"] != "maistudio" || r["owner_id"] != owner_ || r["human"] != human_ ||
        r["mock"].toBool() || !r["devices"].isArray()) {
        devices_.clear();
        installRelay();
        pending_.clear();
        selected_.clear();
        device_.clear();
        rooms_.clear();
        notice_ = error.isEmpty() ? tr("无法验证授权设备，请刷新") : error;
        emit changed();
        return;
    }
    QMap<QString, Device> fresh;
    QSet<QString> peers;
    for (auto item : r["devices"].toArray()) {
        const auto obj = item.toObject();
        const auto id = obj["device_id"].toString(), im = obj["im_user_id"].toString();
        const auto expires = obj["expires"].toInteger();
        if (expires <= now())
            continue;
        const auto route=maiim_resolve_route("studio",obj["transport"].toString().toUtf8().constData(),"custom",0);
        const auto grant=obj["grant_id"].toString();
        if (route==MaiIMUnsupported || (r["delivery_version"].toInt()>=2 && !validId(grant)) ||
            !validId(id) || !validId(im) || im == human_ ||
            QStringList{"owner", "catalog", "inbox"}.contains(id) || fresh.contains(id) || peers.contains(im)) {
            updateRoster({},tr("授权设备信息异常"));
            return;
        }
        fresh.insert(id, {obj["device_name"].toString(), im, obj["platform"].toString(), expires, route==MaiIMNative, grant});
        peers.insert(im);
    }
    for (const auto& id : pending_.keys()) {
        if (!fresh.contains(id) || fresh.value(id).im != devices_.value(id).im ||
            fresh.value(id).native != devices_.value(id).native || fresh.value(id).grant != devices_.value(id).grant)
            pending_.remove(id);
    }
    nextRoster_ = now() + 30000;
    devices_ = fresh;
    installRelay();
    for (auto it = rooms_.begin(); it != rooms_.end();) {
        auto dev = it.value()["device"].toString();
        if (!active(dev) || devices_[dev].im != it.value()["im"].toString() || it.key()!=key(dev,it.value()["session"].toString()))
            it = rooms_.erase(it);
        else
            ++it;
    }
    if (!rooms_.contains(selected_))
        selected_.clear();
    if (!active(device_))
        device_.clear();
    for (const auto& path : QDir(root_).entryList({"*.json"}, QDir::Files | QDir::NoSymLinks))
        load(path.chopped(5));
    notice_ = devices_.isEmpty() ? tr("请先用手机扫码授权 MaiStudio") : QString();
    emit changed();
}

void StudioSessions::load(const QString& id) {
    if (rooms_.contains(id))
        return;
    QFile f(root_ + "/" + id + ".json");
    if (!f.open(QIODevice::ReadOnly))
        return;
    auto room = QJsonDocument::fromJson(f.readAll()).object();
    const auto dev = room["device"].toString(), session = room["session"].toString();
    if (!active(dev) || !validId(session) || room["im"] != devices_[dev].im || key(dev, session) != id)
        return;
    rooms_[id] = room;
}

bool StudioSessions::persist(const QString& id) {
    if (!rooms_.contains(id) || root_.isEmpty())
        return false;
    QSaveFile file(root_ + "/" + id + ".json");
    const auto bytes = encode(rooms_.value(id));
    if (file.open(QIODevice::WriteOnly) && file.write(bytes) == bytes.size() && file.commit())
        return true;
    emit problem(tr("无法保存 MaiStudio 本地会话，请检查磁盘空间"));
    return false;
}

QString StudioSessions::friendName(const QString& id, const QString& nickname) const {
    const auto device = devices_.value(id);
    const auto display = device.name.trimmed().isEmpty() ? device.platform : device.name.trimmed();
    QStringList matches;
    // A label can change, and two computers can have the same hostname.
    // Installation IDs are stable across refreshes and determine the tie break.
    for (auto it = devices_.cbegin(); it != devices_.cend(); ++it)
        if (active(it.key()) && it->name == device.name)
            matches.append(it.key());
    // Use the authenticated owner's nickname, just like the Studio sidebar.
    // Neither this presentation value nor the hostname identifies a room.
    const auto label = nickname.trimmed();
    const auto title = (label.isEmpty() ? owner_ : label) + QStringLiteral(" · ") + display;
    return matches.size() > 1 ? title + tr(" (%1)").arg(matches.indexOf(id) + 1) : title;
}

QList<StudioSessions::Friend> StudioSessions::friends(const QString& nickname) const {
    QList<Friend> result;
    QMap<QString, int> counts;
    for (const auto& room : rooms_)
        counts[room["device"].toString()] += room["unread"].toInt();
    // Group by platform in installation ID order. A rename or roster refresh
    // cannot reorder the numbers. A single computer needs no corner badge.
    QMap<QString, QStringList> byPlatform;
    for (auto it = devices_.cbegin(); it != devices_.cend(); ++it) {
        if (!active(it.key())) continue;
        auto platform = it->platform.toLower();
        if (platform == "macos") platform = "mac";
        byPlatform[platform].append(it.key());
    }
    for (auto group = byPlatform.cbegin(); group != byPlatform.cend(); ++group) {
        int ordinal = 0;
        for (const auto& id : group.value()) {
            const int number = group->size() > 1 ? ++ordinal : 0;
            result.append({id, devices_.value(id).im, friendName(id, nickname), group.key(), counts.value(id), number});
        }
    }
    return result;
}

void StudioSessions::leave() {
    device_.clear();
    selected_.clear();
    reading_ = false;
}
void StudioSessions::list(const QString& device) {
    if (!active(device)) {
        leave();
        emit problem(tr("授权已过期，请重新扫码"));
        emit changed();
        return;
    }
    if (device_ != device)
        selected_.clear();
    device_ = device;
    const auto f = frame(device, "catalog", "list", "sessions");
    const auto id = f["id"].toString();
    pending_[device] = {id, {}};
    notice_ = tr("正在刷新会话…");
    emit changed();
    const auto fail = [self = QPointer<StudioSessions>(this), device, id] {
        if (!self || self->pending_.value(device).id != id)
            return;
        self->pending_.remove(device);
        if (self->device_ == device) {
            self->notice_ = tr("未收到会话列表，请确认电脑在线后刷新");
            emit self->changed();
        }
    };
    QTimer::singleShot(12000, this, fail);
    sendToDevice(device, encode(f), {}, {}, [fail](Submission status) {
        if (status != Submission::Accepted)
            fail();
    });
}

QList<StudioSessions::Item> StudioSessions::entries() const {
    QList<Item> result;
    if (!active(device_))
        return result;
    for (auto it = rooms_.cbegin(); it != rooms_.cend(); ++it) {
        const auto& r = it.value();
        if (r["device"] != device_)
            continue;
        const auto rows = r["rows"].toArray();
        const auto preview = r["archived"].toBool()             ? tr("仅本地历史")
                             : !r["draft"].toObject().isEmpty() ? tr("[草稿]")
                             : rows.isEmpty()
                                 ? QString()
                                 : rows.last().toObject()["text"].toString().simplified().left(54);
        result.append({it.key(), r["session"].toString(), r["title"].toString(), preview, r["unread"].toInt()});
    }
    std::sort(result.begin(), result.end(),
              [](const Item& a, const Item& b) { return a.title.localeAwareCompare(b.title) < 0; });
    return result;
}

int StudioSessions::unread() const {
    int count = 0;
    for (auto r : rooms_)
        count += r["unread"].toInt();
    return count;
}
QString StudioSessions::title() const {
    return selected_.isEmpty() ? devices_.value(device_).name : rooms_.value(selected_)["title"].toString();
}
bool StudioSessions::select(const QString& k) {
    if (!active(device_) || !rooms_.contains(k) || rooms_[k]["device"] != device_)
        return false;
    selected_ = k;
    setReading(true);
    emit changed();
    return true;
}
void StudioSessions::setReading(bool reading) {
    reading_ = reading;
    if (reading && rooms_.contains(selected_) && rooms_[selected_]["unread"].toInt()) {
        rooms_[selected_]["unread"] = 0;
        persist(selected_);
        emit changed();
    }
}

void StudioSessions::saveDraft(const QString& text, const QString& path, bool image, int position) {
    if (!rooms_.contains(selected_))
        return;
    QJsonObject draft;
    if (!text.isEmpty() || !path.isEmpty())
        draft = {{"text", text}, {"path", path}, {"image", image}, {"position", position}};
    if (draft == this->draft())
        return;
    rooms_[selected_]["draft"] = draft;
    persist(selected_);
}
QJsonObject StudioSessions::draft() const {
    return rooms_.value(selected_)["draft"].toObject();
}

void StudioSessions::commitRows(const QString& id, QJsonArray rows, bool incoming) {
    if (!rooms_.contains(id))
        return;
    auto& r = rooms_[id];
    r["rows"] = rows;
    if (incoming && (!reading_ || id != selected_))
        r["unread"] = r["unread"].toInt() + 1;
    stored_ = persist(id);
    emit changed();
}

QString StudioSessions::send(QString text, const QString& path, bool image) {
    if (!active(device_) || !rooms_.contains(selected_) || rooms_[selected_]["archived"].toBool())
        return tr("会话或授权已失效，请刷新设备");
    const auto k = selected_, session = rooms_[k]["session"].toString();
    if (text.trimmed().isEmpty() && path.isEmpty())
        return tr("请输入消息");
    if (text.trimmed().isEmpty())
        text = image ? tr("请查看图片") : tr("请查看文件");
    const auto input = frame(device_, session, "input", text);
    const auto id = input["id"].toString();
    auto data = encode(input);
    QJsonObject row{{"id", id}, {"text", text}, {"out", true}, {"time", now()}, {"status", "sending"}};
    QString owned, name;
    if (!path.isEmpty()) {
        const QFileInfo src(path);
        name = src.fileName();
        const auto size = src.size();
        const QString kind = image ? "image" : "file";
        if (!src.isFile() || !validFile(name, size, kind) || (image && !imageMatches(path, name)))
            return tr("请检查附件名称和格式，文件须非空且不超过 20 MiB");
        const QJsonObject info{{"kind", kind}, {"name", name}, {"size", size}};
        data = encode({{"namespace", "multi-ai-code"},
                       {"version", 2},
                       {"origin", "human"},
                       {"attachment", info},
                       {"studio", input}});
        if (data.size() > 1000)
            return tr("附件信息超过 1000 字节，请缩短说明或文件名");
        owned = root_ + "/" + k + "/" + id + "/" + name;
        if (!QDir().mkpath(QFileInfo(owned).absolutePath()) || !QFile::copy(path, owned) ||
            QFileInfo(owned).size() != size)
            return tr("无法读取附件，请重新选择");
        row["path"] = owned;
        row["attachment"] = info;
    } else if (text.toUtf8().size() > 8000 || data.size() > 10000)
        return tr("消息过长，请缩短后发送");
    auto rows = rooms_[k]["rows"].toArray();
    rows.append(row);
    rooms_[k]["rows"] = rows;
    if (!persist(k)) {
        rows.removeLast();
        rooms_[k]["rows"] = rows;
        if (!owned.isEmpty())
            QFile::remove(owned);
        return tr("发送前无法保存会话");
    }
    sendToDevice(
        device_, data, owned, name,
        [self = QPointer<StudioSessions>(this), g = generation_, k, id](Submission status) {
            if (self && self->generation_ == g)
                self->completed(k, id, status);
        });
    emit changed();
    return {};
}

void StudioSessions::completed(const QString& k, const QString& id, Submission status) {
    if (!rooms_.contains(k))
        return;
    auto rows = rooms_[k]["rows"].toArray();
    const int index = requestRow(rows, id);
    if (index < 0)
        return;
    auto row = rows.at(index).toObject();
    if (row["status"] != "sending")
        return;
    // A missing send response can be followed by a receipt or result.
    // Never offer an automatic resend for the same uncertain operation.
    row["status"] = status == Submission::Accepted ? "sent" :
                    status == Submission::Unknown ? "unknown" : "failed";
    rows[index] = row;
    commitRows(k, rows, false);
}

QList<RemoteIMMessage> StudioSessions::messages() const {
    QList<RemoteIMMessage> result;
    static const QMap<QString, QString> status{
        {"sending", tr("等待确认")},      {"sent", tr("等待回执")}, {"receipt", tr("已接收")},
        {"running", tr("执行中")},        {"item", tr("执行中")},   {"approval", tr("请在电脑审批")},
        {"question", tr("请在电脑回答")}, {"result", tr("已完成")}, {"error", tr("执行失败")},
        {"failed", tr("发送失败")}, {"unknown", tr("发送结果未知")}};
    for (const auto& entry : rooms_.value(selected_)["rows"].toArray()) {
        const auto r = entry.toObject();
        RemoteIMMessage m;
        const bool out = r["out"].toBool();
        m.id = "studio/" + selected_ + (out ? "/out/" : "/in/") + r["id"].toString();
        m.fromUserId = out ? human_ : selected_;
        m.toUserId = out ? selected_ : human_;
        m.direction = out ? RemoteIMMessageDirection::Outgoing : RemoteIMMessageDirection::Incoming;
        m.status = !out                      ? RemoteIMMessageStatus::Received
                   : r["status"] == "failed" ? RemoteIMMessageStatus::Failed
                   : r["status"] == "unknown" ? RemoteIMMessageStatus::Pending
                                             : RemoteIMMessageStatus::Sent;
        m.origin = out ? RemoteIMMessageOrigin::Human : RemoteIMMessageOrigin::Machine;
        m.text = r["text"].toString();
        if (out)
            m.text += "\n" + status.value(r["status"].toString());
        m.createdAtMillis = r["time"].toInteger();
        const auto file = r["attachment"].toObject();
        const auto path = r["path"].toString();
        if (file["kind"] == "image") {
            m.hasImage = true;
            m.image = {path, 0, 0, file["size"].toInteger()};
        } else if (!file.isEmpty()) {
            m.hasFile = true;
            m.file = {path, file["name"].toString(), QMimeDatabase().mimeTypeForFile(path).name(),
                      file["size"].toInteger()};
        }
        result.append(m);
    }
    return result;
}

void StudioSessions::receive(const QString& login, const QString& sender, const QByteArray& bytes,
                             const QString& url, const QString& name, qint64 size, const QJsonObject& mail) {
    if (human_.isEmpty() || login != human_ || bytes.size() > 10000 || !bytes.isValidUtf8())
        return;
    if (refreshing_ && devices_.isEmpty()) {
        if (waitingForRoster_.size() < 128)
            waitingForRoster_.push_back([this, login, sender, bytes, url, name, size, mail] {
                receive(login, sender, bytes, url, name, size, mail);
            });
        return;
    }
    const auto payload = QJsonDocument::fromJson(bytes).object();
    const bool file = payload.contains("studio");
    const auto f = file ? payload["studio"].toObject() : payload;
    const auto from = f["from"].toObject(), to = f["to"].toObject();
    // A sibling installation's input is an outgoing timeline row. It can
    // never enter the workstation execution path or an ordinary chat.
    const bool copy=mail["projection"].toBool();
    const auto endpoint=copy?to:from, ownerAddress=copy?from:to;
    const auto dev=endpoint["device"].toString(), session=endpoint["session"].toString();
    const auto id=f["id"].toString(), kind=f["kind"].toString(), text=f["text"].toString();
    const auto reply=f["replyTo"].toString();
    if (from.size()!=2 || to.size()!=2 || ownerAddress["device"]!="owner" || ownerAddress["session"]!="inbox" ||
        f["ns"]!="maistudio.session" || f["v"].toInt()!=1 || !validId(id) || !validId(session) ||
        !active(dev) || devices_.value(dev).native!=!mail.isEmpty() ||
        (copy ? (sender!=human_ || kind!="input" || mail["target_grant"]!=devices_[dev].grant)
              : devices_.value(dev).im!=sender) ||
        text.trimmed().isEmpty() || text.toUtf8().size()>8000 || (f.contains("replyTo") && !validId(reply))) {
        stored_=false;
        return;
    }
    if (!file && kind == "changed" && reply.isEmpty() && session == "catalog") {
        if (dev == device_ && !pending_.contains(dev))
            list(dev);
        return;
    }
    if (!file && (kind == "session" || kind == "end")) {
        if (!pending_.contains(dev) || pending_[dev].id != reply)
            return;
        if (kind == "session") {
            if (session != "catalog")
                pending_[dev].entries[session] = text.left(120);
            return;
        }
        if (session != "catalog")
            return;
        const auto entries = pending_.take(dev).entries;
        for (auto it = rooms_.begin(); it != rooms_.end(); ++it) {
            if (it.value()["device"] == dev && !entries.contains(it.value()["session"].toString())) {
                it.value()["archived"] = true;
                persist(it.key());
            }
        }
        for (auto it = entries.cbegin(); it != entries.cend(); ++it) {
            const auto k = key(dev, it.key());
            auto& room = rooms_[k];
            room["device"] = dev;
            room["im"] = sender;
            room["session"] = it.key();
            room["title"] = it.value();
            room["archived"] = false;
            persist(k);
        }
        if (dev == device_)
            notice_ = entries.isEmpty() ? tr("电脑上暂无会话") : QString();
        emit changed();
        return;
    }
    if (session == "catalog")
        return;
    const auto k = key(dev, session);
    auto rows = rooms_.value(k)["rows"].toArray();
    const int index = requestRow(rows, reply);
    if (!copy && index < 0 && !(file && !f.contains("replyTo"))) {
        // A result can beat an input whose attachment is still downloading.
        stored_=false;
        if (file && !mail.isEmpty()) postpone(mail["id"].toString());
        return;
    }
    for (auto entry : rows) {
        const auto item = entry.toObject();
        if ((item["out"].toBool()==copy && item["id"]==id) || item["lastEvent"]==id) {
            stored_=persist(k);
            if (file && !mail.isEmpty() && stored_) acknowledge(mail["id"].toString());
            return;
        }
    }
    QJsonObject incoming{{"id", id}, {"text", text}, {"time", now()}, {"replyTo", reply}};
    if (copy) {
        incoming["out"]=true;
        incoming["status"]="sent";
        if (!file) {
            if (!rooms_.contains(k))
                rooms_[k]={{"device",dev},{"session",session},{"title",session},{"im",devices_[dev].im}};
            rows.append(incoming);
            commitRows(k,rows,false);
            return;
        }
    }
    if (file) {
        const auto info = payload["attachment"].toObject();
        const auto type = info["kind"].toString();
        if ((!copy && kind != "attachment") || (mail.isEmpty() && bytes.size() > 1000) || payload["origin"] != (copy?"human":"machine") ||
            payload["namespace"] != "multi-ai-code" || payload["version"].toInt() != 2 ||
            info["name"] != name || info["size"].toInteger() != size || !validFile(name, size, type) ||
            url.isEmpty())
            return;
        const auto token = k + "/" + digest(id);
        if (downloading_.contains(token))
            return;
        const auto target = root_ + "/" + token + "/" + name;
        if (!QDir().mkpath(QFileInfo(target).absolutePath()))
            return;
        downloading_.insert(token);
        incoming["path"] = target;
        incoming["attachment"] = info;
        auto finished = [self = QPointer<StudioSessions>(this), g = generation_, k, token, dev, sender, session, target,
             name, type, size, incoming, mail, copy, grant=devices_[dev].grant](bool ok, const QString&) {
                if (!self || g != self->generation_)
                    return;
                self->downloading_.remove(token);
                if (!self->active(dev) || self->devices_.value(dev).grant!=grant || (!copy && self->devices_.value(dev).im != sender))
                    return;
                if (!ok || QFileInfo(target).size() != size ||
                    (type == "image" && !imageMatches(target, name))) {
                    QFile::remove(target);
                    if (!mail.isEmpty()) self->postpone(mail["id"].toString());
                    else emit self->problem(tr("未能接收 MaiStudio 附件，请在电脑上重发"));
                    return;
                }
                auto& room = self->rooms_[k];
                if (room.isEmpty())
                    room = {{"device", dev}, {"session", session}, {"title", session}, {"im", self->devices_[dev].im}};
                auto latest = room["rows"].toArray();
                latest.append(incoming);
                self->commitRows(k, latest, !copy);
                if (!mail.isEmpty() && self->stored_) self->acknowledge(mail["id"].toString());
            };
        if (mail.isEmpty()) client_.downloadStudio(url,target,size,finished);
        else if (inbox_) drive(inbox_->DownloadFile({encode(mail).toStdString()}),target,
            [finished](QJsonObject,QString error){ finished(error.isEmpty(),error); });
        return;
    }
    auto request = rows[index].toObject();
    const auto previous = request["status"].toString();
    if (previous == "result" || previous == "error")
        return;
    const bool terminal = kind == "result" || kind == "error";
    if (terminal) {
        request["status"] = kind;
        rows.append(incoming);
    } else if (kind == "receipt") {
        if (previous != "sending" && previous != "sent" && previous != "failed" && previous != "unknown")
            return;
        request["status"] = kind;
    } else if (kind == "progress") {
        const auto state = QJsonDocument::fromJson(text.toUtf8()).object()["state"].toString();
        if (!QStringList{"running", "item", "approval", "question"}.contains(state))
            return;
        request["status"] = state;
    } else
        return;
    request["lastEvent"] = id;
    rows[index] = request;
    commitRows(k, rows, terminal);
}

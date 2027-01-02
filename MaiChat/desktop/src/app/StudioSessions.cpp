#include "model/ConversationAttachment.h"
#include "im/AttachmentMetadata.h"
#include "../../../SessionIM/MaiStudioConversation.h"
#include "../../../Conversation/MaiRemoteEvent.h"
#include "app/StudioSessions.h"
#include "markdown/MarkdownDocument.h"
#include "model/MessageOrder.h"
#include <QCryptographicHash>
#include <QDir>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QMimeDatabase>
#include <QPointer>
#include <QRegularExpression>
#include <QSaveFile>
#include <QScopeGuard>
#include <QStandardPaths>
#include <QTimer>
#include <QTemporaryDir>
#include <QFutureWatcher>
#include <QtConcurrent>
#include "im/RemoteChatMedia.h"
#include <QUuid>
#include <algorithm>
#include <limits>
#include <utility>

namespace {
using IMMetadata::validFile;
// Match the SDK's blank-caption check, including a pasted byte-order mark.
bool blankInput(const QString& text) {
    return std::all_of(text.cbegin(), text.cend(), [](QChar c) {
        return c.isSpace() || c == QChar::ByteOrderMark;
    });
}
// Studio voice messages are regular file envelopes. Treat duration as
// presentation metadata only, with the same limits as the mobile sender.
int voiceDuration(const QJsonObject& file) {
    if (file["kind"] != "file") return 0;
    static const QRegularExpression voice(R"(^studio-voice-([1-9][0-9]{0,3})s\.m4a\z)");
    const auto seconds = voice.match(file["name"].toString()).captured(1).toInt();
    return seconds <= 1200 ? seconds : 0;
}

QString previewText(const QJsonObject& row) {
    const auto file = row["attachment"].toObject();
    if (voiceDuration(file)) return QObject::tr("[语音]");
    if (file["kind"] == "image") return QObject::tr("[图片]");
    if (!file.isEmpty()) return QObject::tr("[文件] ") + file["name"].toString();
    return MarkdownDocument::preview(row["text"].toString());
}

// Input IDs bind steps to their request for storage and deduplication.
// Once projected, each completed step has its own position in the IM timeline.
struct StudioLine {
    MessageOrder order;
    QJsonObject row;
    QJsonObject step;

    bool operator<(const StudioLine& other) const { return order < other.order; }
    QString preview() const {
        return step.isEmpty() ? previewText(row) : MarkdownDocument::preview(step["text"].toString());
    }
};

QList<StudioLine> timeline(const QJsonArray& rows) {
    // Older journals stored terminal bodies as incoming rows without a
    // kind. Require their matching outgoing success before hiding a receipt.
    QSet<QString> successful;
    QHash<QString, qint64> ends;
    for (const auto& value : rows) {
        const auto row = value.toObject();
        if (row["out"].toBool() && row["status"]=="result") successful.insert(row["id"].toString());
        if (row.contains("replyTo") && !row.contains("attachment"))
            ends.insert(row["replyTo"].toString(), row["time"].toInteger());
    }
    QList<StudioLine> lines;
    lines.reserve(rows.size());
    for (const auto& value : rows) {
        const auto row = value.toObject();
        if (!row["out"].toBool() && !row.contains("attachment") && row.contains("replyTo") &&
            (row["joined"].toBool() || (!row.contains("terminal") && successful.contains(row["replyTo"].toString()) &&
                                       row["text"] == QString::fromUtf8(mai_studio_joined_receipt())))) continue;
        const auto start = row["time"].toInteger();
        // Published desktop steps have no outgoing input or delivery status.
        if (!row["published"].toBool()) {
            lines.append({{start, lines.size()}, row, {}});
            if (!row["out"].toBool()) continue;
        }
        const auto end = ends.value(row["id"].toString(), std::numeric_limits<qint64>::max());
        // Match StudioInbox on iOS. Keep protocol sequence within a turn
        // even if a missing fragment arrived after its final answer.
        const auto first = lines.size();
        QList<qint64> times;
        for (const auto& part : row["commentary"].toArray()) {
            const auto step = part.toObject();
            if (!step["text"].isString()) continue;
            times.append(qMax(start, qMin(end, step["time"].toInteger(start))));
            lines.append({{start, lines.size()}, row, step});
        }
        std::sort(times.begin(), times.end());
        for (qsizetype i = 0; i < times.size(); ++i) lines[first + i].order.time = times.at(i);
        if (row["waitingForLongResult"].toBool()) {
            const auto time = row["resultTime"].toInteger(times.isEmpty() ? start : times.last());
            lines.append({{time, lines.size()}, row, {{"text",QObject::tr("正在接收长答复…")}}});
        }
    }
    return lines;
}

StudioLine latestLine(const QJsonArray& rows) {
    const auto lines = timeline(rows);
    if (lines.isEmpty()) return {};
    return *std::max_element(lines.cbegin(), lines.cend());
}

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
// Both durable message commits and background drafts keep the original
// single-file format. Only the writer constructs and encodes the snapshot.
bool writeRoom(const QString& path, QJsonObject room, const QJsonObject& draft) {
    if (!draft.isEmpty()) room.insert("draft", draft);
    QSaveFile file(path);
    if (!file.open(QIODevice::WriteOnly)) return false;
    const auto bytes = encode(room);
    return file.write(bytes) == bytes.size() && file.commit();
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
bool desktopTurn(const QString& id) {
    static const QRegularExpression pattern(R"(^desktop-[a-f0-9]{8}-[a-f0-9]{4}-[a-f0-9]{4}-[a-f0-9]{4}-[a-f0-9]{12}\z)");
    return pattern.match(id).hasMatch();
}

// A send has its own message identity, even if a published change in the
// same desktop turn mentions that filename. Never infer a tool from a caption.
bool standaloneShare(const QJsonObject& row) {
    const auto turn=row["turnId"].toString();
    const auto info=row["attachment"].toObject();
    return row["kind"]=="attachment" && (turn==row["itemId"].toString() || desktopTurn(turn))
        && validId(row["fileId"].toString())
        && validFile(info["name"].toString(),info["size"].toInteger(),info["kind"].toString());
}

// Read-only desktop events must never participate in request/receipt matching.
int stepRow(const QJsonArray& rows,const QString& turn) {
    if (!desktopTurn(turn)) return requestRow(rows,turn);
    for (int i=0;i<rows.size();++i) {
        const auto row=rows[i].toObject();
        if (row["published"].toBool() && row["id"]==turn) return i;
    }
    return -1;
}
} // namespace

StudioSessions::StudioSessions(std::unique_ptr<WorkstationChannel> channel, QObject* parent)
    : QObject(parent), channel_(std::move(channel)) {
    draftTimer_.setSingleShot(true);
    draftTimer_.setInterval(350);
    connect(&draftTimer_, &QTimer::timeout, this, &StudioSessions::queueDraftWrites);
    channel_->subscribe([this](const auto& devices, const auto& error) { updateRoster(devices, error); },
                        [this](const auto& item) { return receive(item); });
}

StudioSessions::~StudioSessions() {
    flushDrafts();
}

void StudioSessions::configure(QString owner, QString human, Loader loader) {
    flushDrafts();
    drafts_.clear();
    dirtyDrafts_.clear();
    retryDrafts_.clear();
    ++generation_;
    outgoing_.clear();
    pendingCommands_.clear();
    commandQueue_.clear();
    owner_ = owner;
    human_ = human;
    pending_.clear();
    legacyCatalogSizes_.clear();
    snapshots_.clear();
    display_ = {};
    history_.clear();
    historyTools_.clear();
    historyFiles_.clear();
    sources_.clear();
    publicRooms_.clear();
    historyCursor_ = 0;
    nextHistoryPreview_ = 0;
    smallHistoryPage_ = false;
    titleRefreshQueued_ = false;
    devices_.clear();
    rooms_.clear();
    activities_.clear();
    downloading_.clear();
    device_.clear();
    selected_.clear();
    notice_.clear();
    reading_ = false;
    root_.clear();
    const auto base = QStandardPaths::writableLocation(QStandardPaths::AppLocalDataLocation);
    if (!owner.isEmpty() && !human.isEmpty() && !base.isEmpty()) {
        root_ = base + "/Studio/" + digest(owner + "/" + human);
        if (!QDir().mkpath(root_)) root_.clear();
    }
    channel_->configure(owner, human, root_.isEmpty() ? Loader{} : std::move(loader));
    if (!root_.isEmpty() && relay_ && qEnvironmentVariable("MAICHAT_STUDIO_TRANSPORT") != "tencent")
        QTimer::singleShot(0,this,[this,epoch=generation_]{ if (epoch==generation_) requestHistory(); });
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
// Listing a cached installation never makes it eligible for send, receive or file transfer.
bool StudioSessions::listed(const QString& id) const {
    return active(id) || (sources_.contains(id) && devices_.contains(id) &&
        sources_.value(id)["imUserId"] == devices_.value(id).im) || (devices_.contains(id) && snapshots_.contains(id) &&
        devices_.value(id).im == snapshots_.value(id)["imUserId"].toString());
}

bool StudioSessions::applyTitles(const QString& dev, const QMap<QString,QString>& entries) {
    bool saved = true;
    for (auto it = rooms_.begin(); it != rooms_.end(); ++it) {
        if (it.value()["device"] == dev && !entries.contains(it.value()["session"].toString())) {
            if (it.value()["archived"].toBool()) continue;
            activities_.remove(it.key());
            it.value()["archived"] = true;
            it.value()["unread"] = 0;
            if (!persist(it.key())) saved = false;
        }
    }
    for (auto it = entries.cbegin(); it != entries.cend(); ++it) {
        const auto k = key(dev, it.key());
        auto& room = rooms_[k];
        if (room["title"] == it.value() && !room["archived"].toBool() && room["im"] == devices_.value(dev).im)
            continue;
        room["device"] = dev;
        room["im"] = devices_.value(dev).im;
        room["session"] = it.key();
        room["title"] = it.value();
        room["archived"] = false;
        if (!persist(k)) saved = false;
    }
    return saved;
}

// An old summary can be retried by the open room. Normal delivery stores
// details immediately even when another room is currently selected.
void StudioSessions::readCommand(const QJsonObject& card, Reply done) {
    loadCommand(device_,selected_,card,std::move(done));
}

void StudioSessions::drainCommands() {
    // Share a small in-flight budget with disclosure retries.
    while (!commandQueue_.isEmpty() && pendingCommands_.size()<2) {
        auto next=commandQueue_.takeFirst();
        next();
    }
}

void StudioSessions::loadCommand(const QString& dev,const QString& key,const QJsonObject& card,Reply done) {
    const auto peer=devices_.value(dev);
    const bool file=studioFileCompleted(card);
    const auto room=file ? displayRooms().value(key) : rooms_.value(key);
    const auto session=room["session"].toString(), turn=card["turnId"].toString(), item=card["itemId"].toString();
    const auto rows=room["rows"].toArray();
    const int index=stepRow(rows,turn);
    const auto missing=file ? tr("文件详情暂不可用，重新展开可重试") : tr("命令详情暂不可用，重新展开可重试");
    if (file && (!relay_ || !active(dev) || room["archived"].toBool() || !validId(peer.grant)))
        return done({}, tr("原工作站未连接或授权已失效，暂时无法读取变更。"));
    if (!relay_ || !active(dev) || room["archived"].toBool() || !validId(peer.grant) ||
        index<0 || card["peerId"]!=key || card["sourceSessionId"]!=session ||
        (!file && card["toolType"]!="commandExecution") || !QRegularExpression("^[0-9a-f]{64}$").match(item).hasMatch())
        return done({},missing);
    const auto request=rows[index].toObject();
    const auto entries=request["commentary"].toArray();
    const auto stored=request["receivedCards"].toObject()[item].toString();
    QString summary;
    for (const auto& value:entries) {
        const auto entry=value.toObject();
        if (entry["itemId"]==item) summary=entry["toolCard"].toString();
    }
    if (summary.isEmpty() || (QJsonDocument::fromJson(summary.toUtf8()).object()!=card &&
        QJsonDocument::fromJson(stored.toUtf8()).object()!=card)) return done({},missing);
    if (file) {
        const auto cached=QJsonDocument::fromJson((stored.isEmpty()?summary:stored).toUtf8()).object()["item"].toObject();
        if (cached["content"].isString() && cached["truncated"].isBool())
            return done({{"content",cached["content"]},{"truncated",cached["truncated"]}},{});
    } else if (!stored.isEmpty()) {
        const auto value=QJsonDocument::fromJson(stored.toUtf8()).object();
        return done({{"command",value["item"].toObject()["command"]},{"output",value["output"]},
                     {"truncated",value["truncated"]}},{});
    }
    const auto token=key+"/"+turn+"/"+item;
    if (pendingCommands_.size()>=2 && !pendingCommands_.contains(token)) {
        commandQueue_.append([this,dev,key,card,done=std::move(done)]{ loadCommand(dev,key,card,done); });
        return;
    }
    const bool started=pendingCommands_.contains(token);
    pendingCommands_[token].append(std::move(done));
    if (started) return;
    const QJsonObject query{{"device",dev},{"grant",peer.grant},{"session",session},{"turn",turn},{"item",item}};
    auto settled=std::make_shared<bool>(false);
    auto resolve=[self=QPointer<StudioSessions>(this),epoch=generation_,dev,key,peer,session,turn,item,
                  token,summary,missing,settled,file](int status,QJsonObject result) {
        if (!self || self->generation_!=epoch || std::exchange(*settled,true)) return;
        const auto callbacks=self->pendingCommands_.take(token);
        QTimer::singleShot(0,self,&StudioSessions::drainCommands);
        const auto finish=[&](bool success){
            // Report only the status class, never paths or raw relay errors.
            QString reason = missing;
            if (file && status == 404) reason = tr("未找到这次变更的快照，可在原工作站查看。");
            if (file && status == 403) reason = tr("当前授权无法读取这次变更，请在原工作站查看。");
            if (file && (status == 504 || status == 0)) reason = tr("工作站未及时响应，重新展开可重试。");
            for (const auto& callback:callbacks)
                callback(success ? result : QJsonObject{}, success ? QString{} : reason);
        };
        const auto room=file ? self->displayRooms().value(key) : self->rooms_.value(key);
        if (status!=200 || !self->active(dev) || self->devices_.value(dev).grant!=peer.grant ||
            self->key(dev,session)!=key || room["archived"].toBool()) return finish(false);
        auto rows=room["rows"].toArray();
        const int index=stepRow(rows,turn);
        if (index<0) return finish(false);
        auto request=rows[index].toObject();
        const auto entries=request["commentary"].toArray();
        if (!std::any_of(entries.begin(),entries.end(),[&](const auto& part) {
            return part.toObject()["toolCard"]==summary;
        })) return finish(false);
        char* raw=mai_studio_command_card(summary.toUtf8(),dev.toUtf8(),peer.grant.toUtf8(),
            session.toUtf8(),turn.toUtf8(),item.toUtf8(),encode(result));
        if (!raw) return finish(false);
        const QString validated=QString::fromUtf8(raw);
        mai_studio_merge_free(raw);
        // Never copy the merged display journal into the live room. An
        // archive-only detail expires with its own authorized history row.
        rows=self->rooms_.value(key)["rows"].toArray();
        const int live=stepRow(rows,turn);
        request=live<0 ? QJsonObject{} : rows.at(live).toObject();
        const auto parts=request["commentary"].toArray();
        if (file && !std::any_of(parts.begin(),parts.end(),[&](const auto& part) {
                return part.toObject()["toolCard"]==summary;
            })) {
            const auto source=digest(dev+"/"+peer.grant+"/"+session+"/"+turn+"/"+item);
            if (!self->history_.contains(source)) return finish(false);
            self->history_[source]["detail"]=result;
            self->projectHistory();
            emit self->changed();
            return finish(true);
        }
        if (live<0) return finish(false);
        auto cards=request["receivedCards"].toObject();
        cards[item]=validated;
        request["receivedCards"]=cards;
        rows[live]=request;
        self->commitRows(key,rows,false);
        finish(true);
    };
    QTimer::singleShot(12000,this,[resolve]{resolve(0,{});});
    relay_("detail",query,resolve);
}

// A mirrored input or an attachment can arrive before the directory.
// Its session address is only a routing key. Older files stored that UUID
// as the title, so repair their presentation without changing row identity.
QString StudioSessions::displayTitle(const QJsonObject& room) const {
    const auto id = room["session"].toString();
    const auto title = room["title"].toString().trimmed();
    if (!title.isEmpty() && (title != id || QUuid(id).isNull())) return title;
    const auto snapshot = snapshots_.value(room["device"].toString());
    if (snapshot["imUserId"] == room["im"]) {
        const auto name = snapshot["titles"].toObject().value(id).toString().trimmed();
        if (!name.isEmpty() && name != id) return name;
    }
    return tr("工作站会话");
}

void StudioSessions::prepareRoom(const QString& device, const QString& session) {
    const auto k = key(device,session);
    if (rooms_.contains(k)) return;
    const auto title = snapshots_.value(device)["titles"].toObject().value(session).toString();
    rooms_[k] = {{"device",device},{"session",session},{"title",title},{"im",devices_.value(device).im}};
    if (!title.isEmpty() || !relay_ || titleRefreshQueued_) return;
    // Coalesce one inbox batch. Never open a directory or change the selection
    // to fetch metadata. A login change invalidates this delayed request.
    titleRefreshQueued_ = true;
    QTimer::singleShot(150, this, [this, generation=generation_] {
        if (generation != generation_) return;
        titleRefreshQueued_ = false;
        requestDirectory();
    });
}

// History is an account projection. Never pass it to receive(), receipt
// processing, command lookup or persist(). Each page reattests its sources.
void StudioSessions::requestHistory() {
    if (!relay_ || root_.isEmpty()) return;
    // An older service ignores the batch hint. Retry a failed large read
    // from the same cursor with the legacy budget, never replay an input.
    QJsonObject request{{"after",historyCursor_},{"chat_version",1}};
    const bool preview = now() >= nextHistoryPreview_;
    if (preview) request.insert("recent_desktop",true);
    if (!smallHistoryPage_) request.insert("history_batch",1);
    relay_("history", request, [self=QPointer<StudioSessions>(this),epoch=generation_,preview]
           (int status, QJsonObject page) {
        if (!self || self->generation_!=epoch) return;
        int delay=30000;
        const auto next=page["next"].toInteger(-1);
        if (status==200 && page["ownerId"]==self->owner_ && page["human"]==self->human_ &&
            page["sources"].isArray() && page["rows"].isArray() && next>=self->historyCursor_ &&
            page["now"].toInteger()>0 && (!page.contains("more") || page["more"].isBool()) &&
            (!page["more"].toBool() || next>self->historyCursor_)) {
            self->smallHistoryPage_=false;
            if (preview) self->nextHistoryPreview_=now()+15000;
            QMap<QString,QJsonObject> sources;
            for (const auto item:page["sources"].toArray()) {
                const auto source=item.toObject();
                const auto id=source["deviceId"].toString(), im=source["imUserId"].toString();
                if (validId(id) && validId(im) && im!=self->human_ && validId(source["grantId"].toString()))
                    sources.insert(id,source);
            }
            const auto allowed=[&](const QJsonObject& row) {
                const auto source=sources.value(row["deviceId"].toString());
                return !source.isEmpty() && source["grantId"]==row["grantId"] &&
                    source["imUserId"]==row["imUserId"] && row["expires"].toInteger()>page["now"].toInteger();
            };
            bool dirty=sources!=self->sources_;
            self->sources_=sources;
            for (auto it=self->history_.begin();it!=self->history_.end();) {
                if (!allowed(it.value())) {
                    self->historyFiles_.remove(it.key());
                    dirty=true;
                    it=self->history_.erase(it);
                }
                else ++it;
            }
            // Legacy history pages may have only the FC1 header. Bound
            // fallback reads to new arrivals at the tip of the journal.
            const auto pageRows=page["rows"].toArray();
            auto remaining=pageRows.size();
            QStringList missingFiles;
            for (const auto item:pageRows) {
                --remaining;
                auto row=item.toObject();
                if (!allowed(row) || !validId(row["session"].toString()) || row["session"]=="catalog" ||
                    !validId(row["turnId"].toString()) || !validId(row["itemId"].toString()) ||
                    (row.contains("kind")==row["turnId"].toString().startsWith("desktop-") &&
                     !(desktopTurn(row["turnId"].toString()) && (row["kind"]=="tool" || standaloneShare(row)))) ||
                    !row["text"].isString() || (row["text"].toString().isEmpty() &&
                    !(row["kind"]=="input" && row["attachment"].isObject() && validId(row["fileId"].toString())))) continue;
                const auto id=digest(row["deviceId"].toString()+"/"+row["grantId"].toString()+"/"+
                    row["session"].toString()+"/"+row["turnId"].toString()+"/"+row["itemId"].toString());
                if (self->history_.contains(id)) {
                    auto& prior=self->history_[id];
                    if (!prior.contains("detail") && prior["text"]==row["text"] && row["detail"].isObject()) {
                        prior["detail"]=row["detail"];
                        dirty=true;
                    }
                    continue;
                }
                row["id"]="public-"+id;
                if (remaining<20 && !page["more"].toBool() && row["kind"]=="tool" && !row["detail"].isObject())
                    missingFiles.append(row["id"].toString());
                self->history_.insert(id,row);
                dirty=true;
            }
            delay=page["more"].toBool() && next>self->historyCursor_ ? 0 : sources.isEmpty() ? 30000 : 5000;
            self->historyCursor_=next;
            if (!page["more"].toBool()) self->fetchHistoryFiles();
            if (dirty) {
                self->projectHistory();
                // Reuse validated cards and the same two-slot queue as
                // disclosure. The relay may finish synchronously in tests.
                if (!missingFiles.isEmpty()) QTimer::singleShot(0,self,[self,epoch,missingFiles] {
                    for (const auto& record:missingFiles) {
                        if (!self || self->generation_!=epoch) return;
                        const auto cached=self->historyTools_.value(record);
                        if (cached.room.isEmpty() || cached.withDetail) continue;
                        const auto dev=cached.source["deviceId"].toString();
                        if (self->devices_.value(dev).grant!=cached.source["grantId"].toString()) continue;
                        const auto card=QJsonDocument::fromJson(cached.entry["toolCard"].toString().toUtf8()).object();
                        if (studioFileCompleted(card)) self->loadCommand(dev,cached.room,card,[](QJsonObject,QString){});
                    }
                });
                emit self->changed();
            }
        } else if (!self->smallHistoryPage_ && status!=401 && status!=403 && status!=429) {
            self->smallHistoryPage_=true;
            delay=1000;
        }
        if (self) QTimer::singleShot(delay,self,[self,epoch]{ if (self && self->generation_==epoch) self->requestHistory(); });
    });
}

// Files remain scoped to the authorized history row. No SDK delivery,
// acknowledgement or executable task is created by an archive download.
void StudioSessions::fetchHistoryFiles() {
    int budget=4;
    for (auto it=history_.cbegin();it!=history_.cend() && budget>0;++it) {
        const auto id=it.key(), file=it->value("fileId").toString();
        const auto info=it->value("attachment").toObject();
        const auto name=info["name"].toString(), type=info["kind"].toString();
        const auto size=info["size"].toInteger();
        if (!validId(file) || !validFile(name,size,type) || historyFiles_.contains(id)) continue;
        auto dir=std::make_shared<QTemporaryDir>();
        if (!dir->isValid()) continue;
        historyFiles_[id]=dir;
        --budget;
        relay_("download",{{"file_id",file},{"history",true}},
            [self=QPointer<StudioSessions>(this),dir,id,info,name,type,size](int code,QJsonObject response) {
            if (!self || self->historyFiles_.value(id)!=dir) return;
            if (code!=200 || response["attachment"]!=info || response["read_url"].toString().isEmpty()) {
                self->historyFiles_.remove(id);
                return;
            }
            const auto path=dir->filePath(name);
            auto* watcher=new QFutureWatcher<bool>(self);
            connect(watcher,&QFutureWatcher<bool>::finished,self,[self,watcher,dir,id,path] {
                watcher->deleteLater();
                if (!self || self->historyFiles_.value(id)!=dir || !self->history_.contains(id)) return;
                if (!watcher->result()) { self->historyFiles_.remove(id); return; }
                self->history_[id]["path"]=path;
                self->projectHistory();
                emit self->changed();
            });
            watcher->setFuture(QtConcurrent::run([dir,path,size,name,type,url=response["read_url"].toString()] {
                return RemoteChatMedia::transfer(url.toUtf8(),path,size,false) && QFileInfo(path).size()==size &&
                    (type!="image" || imageMatches(path,name));
            }));
        });
    }
}

void StudioSessions::projectHistory() {
    publicRooms_.clear();
    // A newly arrived page, attachment or detail must not cause the same
    // protocol JSON to be parsed again for all the other tools on the UI thread.
    const auto previousTools = std::exchange(historyTools_, {});
    auto ordered=history_.values();
    std::sort(ordered.begin(),ordered.end(),[](const auto& a,const auto& b){
        return a["position"]==b["position"] ? a["seq"].toInteger()<b["seq"].toInteger()
                                             : a["position"].toInteger()<b["position"].toInteger();
    });
    // Keep each array uniquely owned until the end of the page. Assigning
    // it back to its QJsonObject on every append detached the entire array.
    QMap<QString,QJsonArray> roomRows;
    QMap<QString,QHash<QString,int>> inputs;
    // Published desktop steps have no originating input. Use a separate
    // index so their display rows can never authorize a reply or receipt.
    QMap<QString,QHash<QString,int>> publishedRows;
    QMap<QString,QMap<int,QJsonArray>> steps;
    for (const auto& r:ordered) {
        const auto id=r["deviceId"].toString(), im=r["imUserId"].toString(), session=r["session"].toString();
        const auto source=sources_.value(id);
        if (!devices_.contains(id)) {
            // A placeholder can only be used for display, never for a send.
            devices_.insert(id,{source["deviceName"].toString(),im,source["platform"].toString(),0,{}});
        }
        const auto device=devices_.value(id);
        if (im!=device.im || (active(id) && device.grant!=r["grantId"].toString())) continue;
        const auto roomKey = key(id,session);
        auto& room=publicRooms_[roomKey];
        room["im"]=im;
        room["device"]=id;
        room["session"]=session;
        auto& rows=roomRows[roomKey];
        const auto kind=r["kind"].toString(), turn=r["turnId"].toString(), item=r["itemId"].toString();
        QJsonObject row{{"id",r["id"]},{"text",r["text"]},{"time",r["created"]}};
        if (kind=="input") {
            inputs[roomKey].insert(turn,rows.size());
            row["id"]=turn;
            row["out"]=true;
            row["status"]="sent";
        } else if (standaloneShare(r)) {
            // Match the live attachment by ID without creating a task.
            row["id"]=item;
        } else if (!kind.isEmpty()) {
            const bool published=desktopTurn(turn) && kind=="tool";
            int index=(published ? publishedRows : inputs)[roomKey].value(turn,-1);
            if (index<0 && !published) continue;
            if (kind=="message" || kind=="tool") {
                QJsonObject entry{{"itemId",item},{"seq",r["seq"]},{"text",r["text"]}};
                if (kind=="tool") {
                    const bool withDetail = active(id) && device.grant == r["grantId"].toString() && r["detail"].isObject();
                    const auto record = r["id"].toString();
                    const auto cached = previousTools.constFind(record);
                    if (cached != previousTools.cend() && cached->room == roomKey &&
                        cached->withDetail == withDetail && cached->source == r) {
                        entry = cached->entry;
                    } else {
                        // Reuse the protocol validator and the same canonical IM tool card.
                        auto* raw=mai_studio_merge(roomKey.toUtf8(),session.toUtf8(),turn.toUtf8(),
                                                   "[]",r["text"].toString().toUtf8());
                        if (!raw) continue;
                        const auto merged=QJsonDocument::fromJson(raw).object();
                        mai_studio_merge_free(raw);
                        if (merged["completed"]!=item) continue;
                        entry=merged["entries"].toArray().first().toObject();
                        const auto summary=QJsonDocument::fromJson(entry["toolCard"].toString().toUtf8()).object();
                        if (published && !studioFileCard(summary)) continue;
                        if (withDetail) {
                            auto* card=mai_studio_command_card(entry["toolCard"].toString().toUtf8(),id.toUtf8(),
                                device.grant.toUtf8(),session.toUtf8(),turn.toUtf8(),item.toUtf8(),encode(r["detail"].toObject()));
                            if (card) { entry["toolCard"]=QString::fromUtf8(card); mai_studio_merge_free(card); }
                        }
                    }
                    historyTools_.insert(record, {roomKey, withDetail, r, entry});
                }
                entry["time"]=r["created"];
                // Allocate the read-only row only after validating the first
                // file. Later files in the same turn use the batched append.
                if (index<0) {
                    index=rows.size();
                    publishedRows[roomKey].insert(turn,index);
                    rows.append(QJsonObject{{"id",turn},{"time",r["created"]},{"published",true}});
                }
                steps[roomKey][index].append(entry);
                continue;
            }
            if (kind!="result" && kind!="error" && kind!="attachment") continue;
            row["id"]=item;
            row["replyTo"]=turn;
            // History can recover a missed final, but never starts a spinner.
            if (kind=="result" || kind=="error") {
                row["terminal"]=true;
                // A recovered final also retires any live approval.
                auto live = activities_.find(roomKey);
                if (live != activities_.end()) live->remove(turn);
            }
            if (kind=="result" && row["text"]==QString::fromUtf8(mai_studio_joined_receipt()))
                row["joined"]=true;
        }
        if (r.contains("attachment")) {
            if (r.contains("path")) {
                row["path"]=r["path"];
                row["attachment"]=r["attachment"];
            } else row["text"]=tr("[附件] ")+r["attachment"].toObject()["name"].toString();
        }
        rows.append(row);
    }
    for (auto it=steps.cbegin();it!=steps.cend();++it) {
        auto& rows=roomRows[it.key()];
        for (auto run=it.value().cbegin();run!=it.value().cend();++run) {
            auto input=rows.at(run.key()).toObject();
            input["commentary"]=run.value();
            rows[run.key()]=input;
        }
    }
    for (auto it=roomRows.cbegin();it!=roomRows.cend();++it)
        publicRooms_[it.key()]["rows"]=it.value();
    if (!rooms_.contains(selected_) && !publicRooms_.contains(selected_)) selected_.clear();
}

// Merge only at presentation time. No synthetic input or task state is
// needed even when the original workstation has no live catalog.
QMap<QString,QJsonObject> StudioSessions::displayRooms() const {
    // isSharedWith is a constant-time identity check. Every mutation of
    // either map detaches its storage, including nested JSON updates.
    if (display_.live.isSharedWith(rooms_) && display_.history.isSharedWith(publicRooms_))
        return display_.merged;
    // One incoming event detaches the outer map. Retain merged rows, summaries
    // and the open timeline only for rooms whose two inputs still match.
    // Rebuild from current keys so retired grants cannot survive in the cache.
    const auto previous = std::exchange(display_, DisplayCache{});
    display_.live = rooms_;
    display_.history = publicRooms_;
    auto& result=display_.merged;
    result=rooms_;
    const auto reuse = [&](const QString& id) {
        if (!previous.merged.contains(id) || previous.live.value(id) != rooms_.value(id)
            || previous.history.value(id) != publicRooms_.value(id)) return false;
        const auto preview = previous.previews.constFind(id);
        if (preview != previous.previews.cend()) display_.previews.insert(id, preview.value());
        if (previous.selected == id) {
            display_.selected = id;
            display_.messages = previous.messages;
        }
        return true;
    };
    for (auto it = rooms_.cbegin(); it != rooms_.cend(); ++it)
        if (!publicRooms_.contains(it.key())) reuse(it.key());
    for (auto it=publicRooms_.cbegin();it!=publicRooms_.cend();++it) {
        if (reuse(it.key())) {
            result.insert(it.key(), previous.merged.value(it.key()));
            continue;
        }
        if (!result.contains(it.key())) {
            result.insert(it.key(),it.value());
            continue;
        }
        auto& room=result[it.key()];
        auto rows=room["rows"].toArray();
        const auto savedRows = it.value()["rows"].toArray();
        // Match by direction as well as ID. Append first so inserting an
        // older history page cannot invalidate the live row offsets.
        QHash<QPair<QString,bool>,int> positions;
        for (int i=0;i<rows.size();++i) {
            const auto row=rows.at(i).toObject();
            const auto key=qMakePair(row["id"].toString(),row["out"].toBool());
            if (!positions.contains(key)) positions.insert(key,i);
        }
        QList<qint64> times;
        times.reserve(rows.size()+savedRows.size());
        for (const auto row:std::as_const(rows)) times.append(row.toObject()["time"].toInteger());
        for (const auto row:savedRows) {
            const auto saved=row.toObject();
            // An existing local input may be missing steps received during
            // logout. Fill only those gaps in the displayed copy of the row.
            const auto key=qMakePair(saved["id"].toString(),saved["out"].toBool());
            const int index=positions.value(key,-1);
            if (index>=0) {
                if (saved["out"].toBool() || saved["published"].toBool()) {
                    auto live=rows[index].toObject();
                    auto parts=live["commentary"].toArray();
                    // The saved steps are in publication order. Resume the
                    // scan unless a late, lower sequence appears.
                    int pos=0;
                    for (const auto& part:saved["commentary"].toArray()) {
                        const auto e=part.toObject();
                        if (pos && parts.at(pos-1).toObject()["seq"].toInt()>=e["seq"].toInt()) pos=0;
                        while (pos<parts.size() && parts.at(pos).toObject()["seq"].toInt()<e["seq"].toInt()) ++pos;
                        if (pos==parts.size() || parts.at(pos).toObject()["seq"]!=e["seq"]) parts.insert(pos,e);
                        else if (!parts.at(pos).toObject()["text"].isString()) parts[pos]=e;
                        else if (parts.at(pos).toObject()["itemId"]==e["itemId"]) {
                            const auto rich=QJsonDocument::fromJson(e["toolCard"].toString().toUtf8()).object();
                            if (studioFileCompleted(rich) && rich["item"].toObject()["content"].isString())
                                parts[pos]=e;
                        }
                    }
                    live["commentary"]=parts;
                    rows[index]=live;
                }
                continue;
            }
            auto time=saved["time"].toInteger();
            if (saved.contains("replyTo")) {
                const int input=positions.value({saved["replyTo"].toString(),true},-1);
                if (input>=0) time=qMax(time,rows.at(input).toObject()["time"].toInteger());
            }
            positions.insert(key,rows.size());
            times.append(time);
            rows.append(row);
        }
        if (!std::is_sorted(times.cbegin(),times.cend())) {
            QList<int> order;
            order.reserve(rows.size());
            for (int i=0;i<rows.size();++i) order.append(i);
            std::stable_sort(order.begin(),order.end(),[&](int a,int b){ return times.at(a)<times.at(b); });
            QJsonArray ordered;
            for (int i:std::as_const(order)) ordered.append(rows.at(i));
            rows=ordered;
        }
        room["rows"]=rows;
    }
    return result;
}

QPair<qint64,QString> StudioSessions::latest(const QString& room, const QJsonArray& rows) const {
    const auto cached=display_.previews.constFind(room);
    if (cached!=display_.previews.cend()) return cached.value();
    const auto last=latestLine(rows);
    const auto value=qMakePair(last.order.time,last.preview());
    display_.previews.insert(room,value);
    return value;
}

void StudioSessions::requestDirectory() {
    if (!relay_ || owner_.isEmpty() || human_.isEmpty() ||
        qEnvironmentVariable("MAICHAT_STUDIO_TRANSPORT") == "tencent") return;
    relay_("directory", {}, [self=QPointer<StudioSessions>(this), generation=generation_](int status, QJsonObject result) {
        if (!self || self->generation_ != generation || status != 200) return;
        for (const auto& item : result["studios"].toArray()) {
            if (!self || self->generation_ != generation) return;
            self->acceptDirectory(result["ownerId"].toString(), item.toObject());
        }
    });
}

void StudioSessions::acceptDirectory(const QString& owner, const QJsonObject& entry) {
    const auto id=entry["deviceId"].toString(), im=entry["imUserId"].toString();
    if (owner.isEmpty() || owner!=owner_ || human_.isEmpty() || root_.isEmpty() || im==human_ ||
        !validId(id) || !validId(im) || !entry["titles"].isObject() ||
        qEnvironmentVariable("MAICHAT_STUDIO_TRANSPORT") == "tencent" ||
        entry["revision"].toInteger() <= snapshots_.value(id)["revision"].toInteger()) return;
    for (auto it=devices_.cbegin(); it!=devices_.cend(); ++it)
        if ((it.key()==id) != (it->im==im)) return;
    QMap<QString,QString> entries;
    const auto titles=entry["titles"].toObject();
    for (auto it=titles.begin();it!=titles.end();++it) {
        if (!validId(it.key()) || it.key()=="catalog" || !it.value().isString()) return;
        entries.insert(it.key(),it.value().toString().left(120));
    }
    // A versioned server push supersedes any earlier unversioned list reply.
    pending_.remove(id);
    legacyCatalogSizes_.remove(id);
    snapshots_.insert(id, entry);
    if (!devices_.contains(id)) {
        devices_.insert(id, {entry["deviceName"].toString(),im,entry["platform"].toString(),0,{}});
        for (const auto& session : entries.keys()) load(key(id, session));
    }
    const bool saved=applyTitles(id,entries);
    if (!saved) notice_=tr("工作站目录暂时无法保存");
    else if (device_==id) notice_.clear();
    emit changed();
}

void StudioSessions::refresh() {
    // Keep an established directory visible during a lease renewal. Publishing
    // a loading state here would also relayout the open conversation twice.
    if (devices_.isEmpty()) {
        notice_ = tr("正在获取授权设备…");
        emit changed();
    }
    channel_->refresh();
    if (snapshots_.isEmpty()) requestDirectory();
}

void StudioSessions::updateRoster(const WorkstationChannel::Roster& fresh, const QString& error) {
    // The installed channel renews its roster while the user is typing.
    // A new lease alone must not reparse every historic tool or reload files.
    // Compare both sides at the same instant. A missing grant, an expired
    // lease or a re-authorized installation still takes the full path below.
    const auto at = now();
    const bool sameGrants = error.isEmpty() && !fresh.isEmpty() &&
        std::all_of(fresh.keyBegin(), fresh.keyEnd(), [&](const QString& id) {
            const auto old = devices_.constFind(id);
            const auto& next = fresh[id];
            return old != devices_.cend() && old->expires > at && next.expires > at &&
                   old->im == next.im && old->grant == next.grant && old->native == next.native;
        }) && std::all_of(devices_.keyBegin(), devices_.keyEnd(), [&](const QString& id) {
            // Read-only placeholders do not belong to the active roster.
            return devices_.value(id).expires == 0 || fresh.contains(id);
        });
    if (sameGrants) {
        bool visibleChange = !notice_.isEmpty();
        for (auto it = fresh.cbegin(); it != fresh.cend(); ++it) {
            auto& old = devices_[it.key()];
            visibleChange |= old.online != it->online || old.name != it->name || old.platform != it->platform;
            old = it.value();
        }
        notice_.clear();
        if (visibleChange) emit changed();
        return;
    }
    // A failed roster must withdraw active grants. Keep already verified
    // snapshots as read-only directories until the account changes.
    const auto retired = [&](const QString& id) {
        return !error.isEmpty() || !fresh.contains(id) || fresh.value(id).im != devices_.value(id).im ||
               fresh.value(id).grant != devices_.value(id).grant ||
               fresh.value(id).native != devices_.value(id).native || !active(id);
    };
    for (const auto& id : pending_.keys())
        if (retired(id)) pending_.remove(id);
    for (const auto& id : legacyCatalogSizes_.keys())
        if (retired(id)) legacyCatalogSizes_.remove(id);
    for (const auto& room : activities_.keys())
        if (retired(rooms_.value(room)["device"].toString())) activities_.remove(room);
    const auto previous = devices_;
    devices_ = error.isEmpty() ? fresh : WorkstationChannel::Roster{};
    for (const auto& id : snapshots_.keys()) {
        const auto entry = snapshots_.value(id);
        const auto im = entry["imUserId"].toString();
        if (std::any_of(devices_.keyBegin(), devices_.keyEnd(), [&](const QString& key) {
                return (key == id) != (devices_.value(key).im == im);
            })) {
            snapshots_.remove(id);
            continue;
        }
        if (!devices_.contains(id)) {
            // Keep the last local partition for reading; expiry zero forbids all sends.
            devices_.insert(id, {entry["deviceName"].toString(),im,entry["platform"].toString(),0,
                                  previous.value(id).im == im ? previous.value(id).grant : QString()});
        }
    }
    for (auto it = rooms_.begin(); it != rooms_.end();) {
        auto dev = it.value()["device"].toString();
        if (!listed(dev) || devices_[dev].im != it.value()["im"].toString() || it.key()!=key(dev,it.value()["session"].toString())) {
            // Finish the old authorization's snapshot before dropping its key.
            finishDraftWrite(it.key());
            if (dirtyDrafts_.remove(it.key())) persist(it.key());
            retryDrafts_.remove(it.key());
            drafts_.remove(it.key());
            it = rooms_.erase(it);
        } else
            ++it;
    }
    projectHistory();
    if (!listed(device_))
        device_.clear();
    for (const auto& path : QDir(root_).entryList({"*.json"}, QDir::Files | QDir::NoSymLinks))
        load(path.chopped(5));
    for (const auto& id : snapshots_.keys()) {
        if (previous.contains(id) && previous[id].grant == devices_[id].grant) continue;
        const auto entry = snapshots_.take(id);
        acceptDirectory(owner_,entry);
    }
    notice_ = !error.isEmpty() ? error : devices_.isEmpty() ? tr("请先用手机扫码授权 MaiStudio")
              : QString();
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
    if (!listed(dev) || !validId(session) || room["im"] != devices_[dev].im || key(dev, session) != id)
        return;
    const auto draft = room.take("draft").toObject();
    if (!draft.isEmpty()) drafts_.insert(id, draft);
    rooms_[id] = room;
}

bool StudioSessions::persist(const QString& id) {
    if (!rooms_.contains(id) || root_.isEmpty())
        return false;
    // A send/receipt must be durable before acknowledgment. An older draft
    // may never commit over it, even if its finished signal is still queued.
    finishDraftWrite(id);
    if (writeRoom(root_ + "/" + id + ".json", rooms_.value(id), drafts_.value(id))) {
        dirtyDrafts_.remove(id);
        retryDrafts_.remove(id);
        return true;
    }
    emit problem(tr("无法保存 MaiStudio 本地会话，请检查磁盘空间"));
    return false;
}

void StudioSessions::queueDraftWrites() {
    for (const auto& id : dirtyDrafts_.values()) {
        if (draftWrites_.contains(id)) {
            draftTimer_.start();
            continue;
        }
        dirtyDrafts_.remove(id);
        const bool canRetry = !retryDrafts_.remove(id);
        auto* watcher = new QFutureWatcher<bool>(this);
        draftWrites_.insert(id, watcher);
        connect(watcher, &QFutureWatcher<bool>::finished, this, [this, id, watcher, canRetry] {
            if (draftWrites_.value(id) == watcher) finishDraftWrite(id, canRetry);
        });
        // Pass implicitly shared values only. No worker reads UI state.
        watcher->setFuture(QtConcurrent::run(writeRoom, root_ + "/" + id + ".json",
                                             rooms_.value(id), drafts_.value(id)));
    }
}

void StudioSessions::finishDraftWrite(const QString& id, bool canRetry) {
    auto* watcher = draftWrites_.take(id);
    if (!watcher) return;
    watcher->waitForFinished();
    const bool saved = watcher->result();
    watcher->deleteLater();
    if (!saved && !dirtyDrafts_.contains(id)) {
        dirtyDrafts_.insert(id);
        // A Windows reader can briefly prevent atomic replacement. Use the
        // existing timer once, taking a fresh snapshot. Explicit commits and
        // shutdown already wait for pending writes and must not queue timers.
        if (canRetry) {
            retryDrafts_.insert(id);
            if (!draftTimer_.isActive()) draftTimer_.start();
        } else {
            emit problem(tr("无法保存 MaiStudio 本地会话，请检查磁盘空间"));
        }
    }
    emit draftWriteFinished(id, saved);
}

void StudioSessions::flushDrafts() {
    // An account switch or shutdown cannot rely on another event-loop turn.
    draftTimer_.stop();
    for (const auto& id : draftWrites_.keys()) finishDraftWrite(id);
    queueDraftWrites();
    for (const auto& id : draftWrites_.keys()) finishDraftWrite(id);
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

int StudioSessions::sessionCount(const QString& device) const {
    if (!listed(device)) return 0;
    // Names can collide. The authenticated map has one key per session, even
    // without local messages. Archived history and drafts cannot inflate it.
    const auto snapshot = snapshots_.constFind(device);
    if (snapshot != snapshots_.cend()) return snapshot.value()["titles"].toObject().size();
    return legacyCatalogSizes_.value(device);
}

QList<StudioSessions::Friend> StudioSessions::friends(const QString& nickname) const {
    QList<Friend> result;
    QMap<QString, int> counts;
    for (const auto& room : rooms_)
        counts[room["device"].toString()] += room["unread"].toInt();
    // Keep directory order independent of the session and unread counts.
    QMap<QString, QStringList> byPlatform;
    for (auto it = devices_.cbegin(); it != devices_.cend(); ++it) {
        if (!listed(it.key())) continue;
        auto platform = it->platform.toLower();
        if (platform == "macos") platform = "mac";
        byPlatform[platform].append(it.key());
    }
    for (auto group = byPlatform.cbegin(); group != byPlatform.cend(); ++group) {
        for (const auto& id : group.value())
            result.append({id, devices_.value(id).im, friendName(id, nickname), group.key(), counts.value(id)});
    }
    return result;
}

void StudioSessions::leave() {
    device_.clear();
    selected_.clear();
    reading_ = false;
}
void StudioSessions::list(const QString& device) {
    if (!listed(device)) {
        leave();
        emit problem(tr("授权已过期，请重新扫码"));
        emit changed();
        return;
    }
    if (device_ != device)
        selected_.clear();
    device_ = device;
    // Opening a server-backed directory only selects the local snapshot.
    // Older devices lacking a snapshot still need a correlated list request.
    if (!active(device) || snapshots_.contains(device) || legacyCatalogSizes_.contains(device)) {
        notice_.clear();
        emit changed();
        return;
    }
    if (pending_.contains(device)) {
        notice_ = tr("正在加载会话…");
        emit changed();
        return;
    }
    const auto f = frame(device, "catalog", "list", "sessions");
    const auto id = f["id"].toString();
    pending_[device] = {id, {}};
    const bool cached = std::any_of(rooms_.cbegin(), rooms_.cend(), [&](const auto& room) {
        return room["device"] == device && !room["archived"].toBool();
    });
    notice_ = cached ? QString() : tr("正在加载会话…");
    emit changed();
    const auto fail = [self = QPointer<StudioSessions>(this), device, id] {
        if (!self || self->pending_.value(device).id != id)
            return;
        self->pending_.remove(device);
        if (self->device_ == device) {
            self->notice_ = tr("未收到会话列表，请确认电脑在线后重新打开");
            emit self->changed();
        }
    };
    QTimer::singleShot(12000, this, fail);
    channel_->send(device, encode(f), {}, {}, [fail](Submission status) {
        if (status != Submission::Accepted)
            fail();
    });
}

QList<StudioSessions::Item> StudioSessions::entries() const {
    QList<Item> result;
    if (!listed(device_))
        return result;
    const auto visible = displayRooms();
    for (auto it = visible.cbegin(); it != visible.cend(); ++it) {
        const auto& r = it.value();
        const bool hasDraft = drafts_.contains(it.key());
        if (r["device"] != device_ || (r["archived"].toBool() && r["rows"].toArray().isEmpty() && !hasDraft))
            continue;
        const auto rows = r["rows"].toArray();
        const auto preview = r["archived"].toBool()             ? tr("仅本地历史")
                             : hasDraft ? tr("[草稿]")
                             : rows.isEmpty()
                                 ? QString()
                                 : latest(it.key(),rows).second.left(54);
        result.append({it.key(), r["session"].toString(), displayTitle(r), preview, r["unread"].toInt()});
    }
    std::sort(result.begin(), result.end(),
              [](const Item& a, const Item& b) { return a.title.localeAwareCompare(b.title) < 0; });
    return result;
}

QList<StudioSessions::Recent> StudioSessions::recent() const {
    QMap<QString, Friend> available;
    for (const auto& device : friends({})) available.insert(device.device, device);
    QList<Recent> result;
    const auto visible = displayRooms();
    for (auto it = visible.cbegin(); it != visible.cend(); ++it) {
        const auto& room = it.value();
        const auto id = room["device"].toString();
        const auto rows = room["rows"].toArray();
        if (!available.contains(id) || rows.isEmpty() || room["archived"].toBool()) continue;
        const auto& device = available[id];
        const auto last = latest(it.key(),rows);
        const auto name = devices_.value(id).name;
        result.append({id, it.key(), displayTitle(room) + " · " + (name.isEmpty() ? device.platform : name),
                       last.second, device.platform, room["unread"].toInt(),
                       last.first});
    }
    return result;
}

int StudioSessions::unread() const {
    int count = 0;
    for (auto r : rooms_)
        count += r["unread"].toInt();
    return count;
}
QString StudioSessions::title() const {
    return selected_.isEmpty() ? devices_.value(device_).name : displayTitle(displayRooms().value(selected_));
}
bool StudioSessions::select(const QString& k, const QString& recentDevice) {
    // A recent row already identifies a local room. Validate its installation
    // and grant before switching, without opening or fetching the directory.
    const auto device = recentDevice.isEmpty() ? device_ : recentDevice;
    const auto room = displayRooms().value(k);
    if (!listed(device) || room["device"] != device || k != key(device, room["session"].toString()))
        return false;
    if (!recentDevice.isEmpty()) {
        if (room["archived"].toBool() || room["rows"].toArray().isEmpty()) return false;
        device_ = device;
        notice_.clear();
    }
    selected_ = k;
    setReading(true);
    emit changed();
    return true;
}
void StudioSessions::setReading(bool reading) {
    reading_ = reading;
    if (reading && rooms_.value(selected_).value("unread").toInt()) {
        rooms_[selected_]["unread"] = 0;
        persist(selected_);
        emit changed();
    }
}

void StudioSessions::saveDraft(const QString& text, const QList<ComposerAttachment>& files, const QString& quote) {
    if (!rooms_.contains(selected_))
        return;
    QJsonArray attachments;
    for (const auto& file : files) {
        attachments.append(QJsonObject{{"path", file.path}, {"image", file.kind == ComposerAttachment::Kind::Image},
                                       {"video", file.kind == ComposerAttachment::Kind::Video}, {"position", file.position}});
    }
    QJsonObject draft;
    if (!text.isEmpty() || !attachments.isEmpty())
        draft = {{"text", text}, {"attachments", attachments}};
    // Quote-only drafts belong to the same account and room as the editable text.
    if (!quote.isEmpty()) draft.insert("quote", quote);
    if (draft == this->draft())
        return;
    if (draft.isEmpty()) drafts_.remove(selected_);
    else drafts_.insert(selected_, draft);
    retryDrafts_.remove(selected_);
    dirtyDrafts_.insert(selected_);
    // Bound the delay even during continuous typing or rapid room switches.
    if (!draftTimer_.isActive()) draftTimer_.start();
}
QJsonObject StudioSessions::draft() const {
    return drafts_.value(selected_);
}

bool StudioSessions::commitRows(const QString& id, QJsonArray rows, bool incoming) {
    if (!rooms_.contains(id))
        return false;
    auto& r = rooms_[id];
    r["rows"] = rows;
    if (incoming && (!reading_ || id != selected_))
        r["unread"] = r["unread"].toInt() + 1;
    const bool saved = persist(id);
    emit changed();
    return saved;
}

QString StudioSessions::send(QString text, const QString& path, bool image) {
    QList<ComposerAttachment> files;
    if (!path.isEmpty())
        files.append({image ? ComposerAttachment::Kind::Image : ComposerAttachment::Kind::File, path});
    return send(std::move(text), files);
}

QString StudioSessions::send(QString text, const QList<ComposerAttachment>& files) {
    return submit(std::move(text), files, true);
}

QString StudioSessions::sendVoice(const QString& path) {
    // The same envelope as mobile, with no pending text, quote or attachments.
    if (!voiceDuration({{"kind", "file"}, {"name", QFileInfo(path).fileName()}})) return tr("录音文件无效");
    return submit({}, {{ComposerAttachment::Kind::File, path}}, false);
}

QString StudioSessions::submit(QString text, const QList<ComposerAttachment>& files, bool consumeDraft) {
    if (!active(device_) || !rooms_.contains(selected_) || rooms_[selected_]["archived"].toBool())
        return tr("会话或授权已失效，请从通讯录重新选择");
    const auto k = selected_, session = rooms_[k]["session"].toString();
    // A verified original can be the whole input. Do not invent an instruction
    // or trim the user's actual caption when serializing it and saving the row.
    if (blankInput(text)) {
        if (files.isEmpty()) return tr("请输入消息");
        text = QStringLiteral("");
    }
    // The wire envelope carries one original. Stage the entire selection
    // before submitting anything so an invalid later file leaves the draft intact.
    QList<Outgoing> packets;
    QStringList copies;
    auto cleanup = qScopeGuard([&] {
        for (const auto& path : copies) {
            QFile::remove(path);
            QDir().rmdir(QFileInfo(path).absolutePath());
        }
    });
    const auto previous = rooms_.value(k);
    auto rows = previous["rows"].toArray();
    for (qsizetype i = 0; i == 0 || i < files.size(); ++i) {
        const auto path = files.isEmpty() ? QString() : files.at(i).path;
        const bool image = !files.isEmpty() && files.at(i).kind == ComposerAttachment::Kind::Image;
        if (!files.isEmpty() && path.isEmpty()) return tr("请重新选择附件");
        auto input = frame(device_, session, "input", text);
        const auto id = input["id"].toString();
        // One logical input owns the remote turn until the sender closes it.
        const auto event = MaiConversation::remoteHeader({"input",session.toStdString(),id.toStdString(),id.toStdString()});
        input["conversation"] = QJsonDocument::fromJson(QByteArray::fromStdString(event.dump())).object();
        auto data = encode(input);
        QJsonObject row{{"id", id}, {"text", text}, {"out", true}, {"time", now()}, {"status", "sending"}};
        QString owned, name;
        if (!path.isEmpty()) {
            const QFileInfo src(path);
            name = src.fileName();
            const auto size = src.size();
            const QString kind = image ? "image" : "file";
            if (!src.isFile() || !validFile(name, size, kind) || (image && !imageMatches(path, name)))
                return tr("请检查附件名称和格式。图片、语音上限 28 MB，文件上限 100 MB");
            const QJsonObject info{{"kind", kind}, {"name", name}, {"size", size}};
            data = encode({{"namespace", "multi-ai-code"},
                           {"version", 2},
                           {"origin", "human"},
                           {"attachment", info},
                           {"studio", input}});
            if (data.size() > 1000)
                return tr("附件信息超过 1000 字节，请缩短说明或文件名");
            owned = root_ + "/" + k + "/" + id + "/" + name;
            if (!QDir().mkpath(QFileInfo(owned).absolutePath()) || !QFile::copy(path, owned))
                return tr("无法读取附件，请重新选择");
            copies.append(owned);
            if (QFileInfo(owned).size() != size)
                return tr("无法读取附件，请重新选择");
            row["path"] = owned;
            row["attachment"] = info;
        } else if (text.toUtf8().size() > 8000 || data.size() > 10000)
            return tr("消息过长，请缩短后发送");
        rows.append(row);
        packets.append({id, owned, name, data});
        text.clear(); // Only the first packet carries the user's caption.
    }
    rooms_[k]["rows"] = rows;
    const auto previousDraft = consumeDraft ? drafts_.take(k) : QJsonObject{};
    if (!persist(k)) {
        rooms_[k] = previous;
        if (!previousDraft.isEmpty()) drafts_.insert(k, previousDraft);
        return tr("发送前无法保存会话");
    }
    cleanup.dismiss();
    const bool idle = !outgoing_.contains(k);
    outgoing_[k].append(packets);
    if (idle) dispatchNext(k);
    emit changed();
    return {};
}

void StudioSessions::dispatchNext(const QString& k) {
    // The user can navigate away or change account while uploads run.
    // Resolve against the original room and grant, never the current selection.
    const auto queue = outgoing_.constFind(k);
    if (queue == outgoing_.cend()) return;
    const auto packet = queue->first();
    const auto room = rooms_.value(k);
    const auto device = room["device"].toString();
    auto done = [self = QPointer<StudioSessions>(this), g = generation_, k, id = packet.id](Submission status) {
        if (!self || self->generation_ != g) return;
        auto it = self->outgoing_.find(k);
        if (it == self->outgoing_.end() || it->first().id != id) return;
        it->removeFirst();
        if (it->isEmpty()) {
            self->outgoing_.erase(it);
        } else {
            // Some channels complete synchronously. Bound the call stack.
            QTimer::singleShot(0, self, [self, g, k] {
                if (self && self->generation_ == g) self->dispatchNext(k);
            });
        }
        self->completed(k, id, status);
    };
    if (!active(device) || room["archived"].toBool() || key(device, room["session"].toString()) != k) {
        done(Submission::Failed);
        return;
    }
    channel_->send(device, packet.data, packet.path, packet.name, std::move(done));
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

bool StudioSessions::LiveActivity::updatePrompt(const QJsonObject& progress, const QString& room,
                                                const QString& input, const QString& grant) {
    static const QRegularExpression uuid(R"(^[a-f0-9]{8}(-[a-f0-9]{4}){3}-[a-f0-9]{12}\z)");
    const auto before = prompt.id;
    // Close first: the same progress event can advance directly to another
    // command. Keep tombstones only for the lifetime of this live input.
    const auto close = progress["approvalClosed"].toString();
    if (uuid.match(close).hasMatch()) {
        closed.insert(close);
        if (prompt.id == close) prompt = {};
    }
    const auto a = progress["approval"].toObject();
    const auto id = a["id"].toString();
    const auto expires = a["expiresAt"].toInteger();
    const auto command = a["command"].toString();
    // turnId identifies the runtime, not the original input on the wire.
    if (progress["state"] == "approval" && !progress["turnId"].toString().trimmed().isEmpty() &&
        uuid.match(id).hasMatch() && !closed.contains(id) && id != prompt.id &&
        !blankInput(command) && !command.contains(QChar::Null) && expires > now() &&
        (!a.contains("cwd") || a["cwd"].isString()) && (!a.contains("reason") || a["reason"].isString())) {
        if (!before.isEmpty()) closed.insert(before);
        prompt = {room, input, id, grant, command, a["cwd"].toString(), a["reason"].toString(), expires};
    }
    return prompt.id != before;
}

StudioSessions::Approval StudioSessions::approval() const {
    const auto room = rooms_.value(selected_);
    const auto peer = devices_.value(device_);
    if (!peer.native || !online(device_) || room["archived"].toBool() || room["device"] != device_) return {};
    const auto live = activities_.value(selected_);
    Approval pending;
    for (const auto& item : live) {
        const auto& p = item.prompt;
        if (p.id.isEmpty() || p.expires <= now() || p.grant != peer.grant) continue;
        if (!p.submitted) return p;
        pending = p;
    }
    return pending;
}

void StudioSessions::decide(const Approval& shown, bool allow) {
    const auto p = approval();
    if (p.id.isEmpty() || p.submitted || p.id != shown.id || p.input != shown.input ||
        p.room != shown.room || p.grant != shown.grant) return;
    auto decision = frame(device_, rooms_.value(p.room)["session"].toString(), "approval_decision",
                          allow ? "allow_once" : "deny");
    decision["replyTo"] = p.input;
    decision["approvalId"] = p.id;
    // Bypass submit/outgoing_: no delivery retries, draft mutation or IM row.
    activities_[p.room][p.input].prompt.submitted = true;
    channel_->send(device_, encode(decision), {}, {},
                   [self = QPointer<StudioSessions>(this), g = generation_, p](Submission result) {
        if (!self || g != self->generation_ || result == Submission::Accepted) return;
        const auto current = self->activities_.value(p.room).value(p.input).prompt;
        if (current.id != p.id || current.expires <= now()) return;
        // An uncertain send can already have been acted on by the host.
        if (result == Submission::Failed) self->activities_[p.room][p.input].prompt.submitted = false;
        if (p.room != self->selected_) return;
        emit self->activityChanged();
        emit self->problem(result == Submission::Failed ? tr("审批发送失败，请重试") : tr("送达未确认，请在电脑上核实"));
    });
    emit activityChanged();
}

RemoteIMActivitySignal StudioSessions::activity() const {
    const auto room = rooms_.value(selected_);
    if (room["archived"].toBool() || !active(room["device"].toString())) return {};
    const auto live = activities_.value(selected_);
    if (live.isEmpty()) return {};
    // Prefer the latest active input, even when another turn reports a late
    // step. An attachment or a public commentary does not finish its turn.
    QSet<QString> finished;
    for (const auto& entry : publicRooms_.value(selected_)["rows"].toArray()) {
        const auto row = entry.toObject();
        if (row["terminal"].toBool()) finished.insert(row["replyTo"].toString());
    }
    const auto rows = room["rows"].toArray();
    for (auto i = rows.size(); i > 0; --i) {
        const auto row = rows.at(i - 1).toObject();
        if (!row["out"].toBool()) continue;
        const auto it = live.constFind(row["id"].toString());
        if (it != live.cend() && !finished.contains(it.key())) return it->signal;
    }
    return {};
}

QList<RemoteIMMessage> StudioSessions::messages() const {
    QList<RemoteIMMessage> result;
    // Receipts and progress belong to the turn, never to the user's body.
    // Carry delivery state separately for the shared IM renderer.
    const auto rooms = displayRooms();
    if (display_.selected==selected_) return display_.messages;
    auto lines = timeline(rooms.value(selected_)["rows"].toArray());
    std::sort(lines.begin(), lines.end());
    result.reserve(lines.size());
    for (const auto& line : std::as_const(lines)) {
        const auto& r = line.row;
        const auto& step = line.step;
        RemoteIMMessage m;
        const bool out = step.isEmpty() && r["out"].toBool();
        m.id = "studio/" + selected_ + (out ? "/out/" : "/in/") + r["id"].toString();
        m.fromUserId = out ? human_ : selected_;
        m.toUserId = out ? selected_ : human_;
        m.direction = out ? RemoteIMMessageDirection::Outgoing : RemoteIMMessageDirection::Incoming;
        m.status = !out                      ? RemoteIMMessageStatus::Received
                   : r["status"] == "failed" ? RemoteIMMessageStatus::Failed
                   : r["status"] == "unknown" ? RemoteIMMessageStatus::Pending
                                             : RemoteIMMessageStatus::Sent;
        m.origin = out ? RemoteIMMessageOrigin::Human : RemoteIMMessageOrigin::Machine;
        m.createdAtMillis = line.order.time;
        if (!step.isEmpty()) {
            const auto itemId = step["itemId"].toString();
            m.id = "studio/" + selected_ + "/out/" + r["id"].toString() +
                   (itemId.isEmpty() ? "/pending" : "/commentary/" + itemId);
            m.text = step["text"].toString();
            m.toolCardJson = r["receivedCards"].toObject()[itemId].toString(step["toolCard"].toString());
            if (!m.toolCardJson.isEmpty()) {
                m.toolCardPresentation = prepareRemoteIMToolCardPresentation(m.toolCardJson);
                m.hasToolCard = bool(m.toolCardPresentation);
                if (m.hasToolCard) {
                    // Preserve the canonical identity of restored IM tool cards.
                    const auto card = m.toolCardPresentation->card;
                    if (card["peerId"] == selected_ && card["itemId"] == itemId &&
                        !card["cardKey"].toString().isEmpty())
                        m.id = card["cardKey"].toString();
                }
            }
            result.append(m);
            continue;
        }
        m.text = r["text"].toString();
        const auto file = r["attachment"].toObject();
        const auto path = r["path"].toString();
        if (!file.isEmpty()) {
            const int seconds = voiceDuration(file);
            const QString kind = seconds ? "audio" : file["kind"] == "image" ? "image" : "file";
            const auto mime = kind == "file" ? QMimeDatabase().mimeTypeForFile(path).name() : QString();
            ConversationAttachment{kind, file["name"].toString(), mime, file["size"].toInteger(), seconds}
                .apply(m, path);
            // Only legacy incoming recordings used this generated caption.
            if (seconds && !out && m.text == "请听这条语音并回复") m.text.clear();
        }
        result.append(m);

    }
    display_.selected=selected_;
    display_.messages=result;
    return result;
}

StudioSessions::Outcome StudioSessions::receive(const WorkstationChannel::Delivery& item) {
    const auto& bytes = item.data;
    const auto& sender = item.sender;
    const auto& name = item.name;
    const auto size = item.size;
    if (human_.isEmpty() || bytes.size() > 10000 || !bytes.isValidUtf8()) return Outcome::Retry;
    const auto payload = QJsonDocument::fromJson(bytes).object();
    const bool file = payload.contains("studio");
    const auto f = file ? payload["studio"].toObject() : payload;
    const auto from = f["from"].toObject(), to = f["to"].toObject();
    // A sibling installation's input is an outgoing timeline row. It can
    // never enter the workstation execution path or an ordinary chat.
    const bool copy=item.projection;
    const auto endpoint=copy?to:from, ownerAddress=copy?from:to;
    const auto dev=endpoint["device"].toString(), session=endpoint["session"].toString();
    const auto id=f["id"].toString(), kind=f["kind"].toString(), text=f["text"].toString();
    const auto reply=f["replyTo"].toString();
    if (from.size()!=2 || to.size()!=2 || ownerAddress["device"]!="owner" || ownerAddress["session"]!="inbox" ||
        f["ns"]!="maistudio.session" || f["v"].toInt()!=1 || !validId(id) || !validId(session) ||
        !active(dev) ||
        (copy ? (sender!=human_ || kind!="input" || session=="catalog" || f.contains("replyTo"))
              : devices_.value(dev).im!=sender) ||
        !f["text"].isString() || text.toUtf8().size()>8000 || (f.contains("replyTo") && !validId(reply))) {
        return Outcome::Retry;
    }
    // Only projected inputs can have an empty caption. Check their attachment
    // before deduplication so a malformed replay cannot be acknowledged.
    if (blankInput(text) && !(copy && file && text.isEmpty())) return Outcome::Retry;
    const auto info = payload["attachment"].toObject();
    const auto type = info["kind"].toString();
    if (file && ((!copy && kind != "attachment") || payload["origin"] != (copy?"human":"machine") ||
                 payload["namespace"] != "multi-ai-code" || payload["version"].toInt() != 2 ||
                 (copy && info.size()!=3) || info["name"] != name || info["size"].toInteger() != size ||
                 !validFile(name, size, type) || !item.download))
        return Outcome::Retry;
    // All three session carriers use the same application identity. An IM
    // delivery ID is independent from the step ID shared by all fragments.
    if (f.contains("conversation")) {
        const auto header=MaiConversation::readRemoteHeader(nlohmann::json::parse(
            encode(f["conversation"].toObject()).toStdString(),nullptr,false));
        if (!header || header->sessionId!=session.toStdString() ||
            header->turnId!=(copy?id:reply).toStdString()) return Outcome::Retry;
        if (kind=="progress") {
            const auto part=QJsonDocument::fromJson(text.toUtf8()).object();
            if (part.contains("messageVersion")) {
                if (header->id!=part["id"].toString().toStdString() || !header->seq ||
                    *header->seq!=quint64(part["seq"].toInteger()) ||
                    (header->kind!="message" && header->kind!="tool")) return Outcome::Retry;
            } else if (header->state!=part["state"].toString().toStdString()) return Outcome::Retry;
        } else if (header->kind!=kind.toStdString() || header->id!=id.toStdString()) return Outcome::Retry;
    }
    if (!file && kind == "changed" && reply.isEmpty() && session == "catalog") {
        // An inactive legacy directory will be read on its next opening.
        // Server-backed rooms are refreshed by revisioned studio.catalog pushes.
        const bool invalidated = legacyCatalogSizes_.remove(dev) > 0;
        if (dev == device_ && !snapshots_.contains(dev) && !pending_.contains(dev))
            list(dev);
        else if (invalidated)
            emit changed();
        return Outcome::Stored;
    }
    if (!file && (kind == "session" || kind == "end")) {
        if (!pending_.contains(dev) || pending_[dev].id != reply)
            return Outcome::Stored;
        if (kind == "session") {
            if (session != "catalog")
                pending_[dev].entries[session] = text.left(120);
            return Outcome::Stored;
        }
        if (session != "catalog")
            return Outcome::Stored;
        const auto entries = pending_[dev].entries;
        const bool saved = applyTitles(dev, entries);
        if (!saved) return Outcome::Retry;
        pending_.remove(dev);
        legacyCatalogSizes_.insert(dev, entries.size());
        if (dev == device_)
            notice_ = entries.isEmpty() ? tr("电脑上暂无会话") : QString();
        emit changed();
        return Outcome::Stored;
    }
    if (session == "catalog")
        return Outcome::Stored;
    const auto k = key(dev, session);
    auto rows = rooms_.value(k)["rows"].toArray();
    const bool published=!copy && !file && kind=="progress" && desktopTurn(reply);
    int index = published ? stepRow(rows,reply) : requestRow(rows, reply);
    if (published && index<0) {
        index=rows.size();
        rows.append(QJsonObject{{"id",reply},{"time",now()},{"published",true}});
    }
    // A desktop share does not require a phone input or a preceding edit.
    const bool share=file && (!f.contains("replyTo") || desktopTurn(reply));
    if (!copy && index < 0 && !share) {
        // A result can beat an input whose attachment is still downloading.
        return Outcome::Retry;
    }
    for (const auto& entry : std::as_const(rows)) {
        const auto item = entry.toObject();
        if ((item["out"].toBool()==copy && item["id"]==id) || item["lastEvent"]==id) {
            return persist(k) ? Outcome::Stored : Outcome::Retry;
        }
    }
    QJsonObject incoming{{"id", id}, {"text", text}, {"time", now()}, {"replyTo", reply}};
    if (copy) {
        incoming["out"]=true;
        incoming["status"]="sent";
        if (!file) {
            prepareRoom(dev,session);
            rows.append(incoming);
            return commitRows(k,rows,false) ? Outcome::Stored : Outcome::Retry;
        }
    }
    if (file) {
        const auto token = k + "/" + digest(id);
        if (downloading_.contains(token))
            return Outcome::Retry;
        const auto target = root_ + "/" + token + "/" + name;
        if (!QDir().mkpath(QFileInfo(target).absolutePath()))
            return Outcome::Retry;
        downloading_.insert(token);
        incoming["path"] = target;
        incoming["attachment"] = info;
        auto finished = [self = QPointer<StudioSessions>(this), g = generation_, k, token, dev, sender, session, target,
             name, type, size, incoming, settle=item.settle, copy, grant=devices_[dev].grant](bool ok) {
                if (!self || g != self->generation_)
                    return;
                self->downloading_.remove(token);
                if (!self->active(dev) || self->devices_.value(dev).grant!=grant || (!copy && self->devices_.value(dev).im != sender))
                    return;
                if (!ok || QFileInfo(target).size() != size ||
                    (type == "image" && !imageMatches(target, name))) {
                    QFile::remove(target);
                    if (settle) settle(false);
                    else emit self->problem(tr("未能接收 MaiStudio 附件，请在电脑上重发"));
                    return;
                }
                self->prepareRoom(dev,session);
                auto latest = self->rooms_.value(k)["rows"].toArray();
                latest.append(incoming);
                const bool stored = self->commitRows(k, latest, !copy);
                if (settle) settle(stored);
            };
        item.download(target, finished);
        return Outcome::Downloading;
    }
    auto request = rows.at(index).toObject();
    const auto progress = kind=="progress" ? QJsonDocument::fromJson(text.toUtf8()).object() : QJsonObject{};
    if (published && !progress.contains("messageVersion")) return Outcome::Retry;
    // A recovered final can also precede a delayed approval. Avoid scanning
    // history for the normal stream of tool and message fragments.
    if (progress.contains("approval")) {
        for (const auto& entry : publicRooms_.value(k)["rows"].toArray()) {
            const auto row = entry.toObject();
            if (row["terminal"].toBool() && row["replyTo"] == reply) return Outcome::Stored;
        }
    }
    if (progress.contains("messageVersion")) {
        const auto before=QJsonDocument(request["commentary"].toArray()).toJson(QJsonDocument::Compact);
        auto* raw=mai_studio_merge(k.toUtf8(),session.toUtf8(),reply.toUtf8(),
                                     before.constData(),text.toUtf8());
        if (!raw) return Outcome::Retry;
        const auto step=QJsonDocument::fromJson(raw).object();
        mai_studio_merge_free(raw);
        auto entries=step["entries"].toArray();
        const auto complete=step["completed"].toString();
        QJsonObject command;
        for (int n=0;n<entries.size();++n) {
            auto entry=entries.at(n).toObject();
            if (entry["itemId"]==complete) {
                entry["time"]=now();
                command=QJsonDocument::fromJson(entry.value("toolCard").toString().toUtf8()).object();
                entries[n]=entry;
                if (request["longResultId"]==complete) request["waitingForLongResult"]=false;
            }
        }
        if (published) {
            if (!complete.isEmpty() && !studioFileCard(command)) return Outcome::Retry;
            if (complete.isEmpty() && request["commentary"].toArray()!=entries) return Outcome::Retry;
            prepareRoom(dev,session);
        }
        request["commentary"]=entries;
        rows[index]=request;
        if (!commitRows(k,rows,!complete.isEmpty())) return Outcome::Retry;
        // Fetch the published snapshot on receipt, before the first tap.
        if (command["toolType"]=="commandExecution" || studioFileCompleted(command))
            loadCommand(dev,k,command,[](QJsonObject,QString){});
        return Outcome::Stored;
    }
    const auto previous = request["status"].toString();
    if (previous == "result" || previous == "error")
        return Outcome::Stored;
    const bool terminal = kind == "result" || kind == "error";
    if (terminal) {
        request["status"] = kind;
        if (auto it = activities_.find(k); it != activities_.end()) {
            it->remove(reply);
            if (it->isEmpty()) activities_.erase(it);
        }
        // Finish the request and retain replay protection without adding
        // another incoming bubble or incrementing unread for a joined input.
        if (kind=="result" && text==QString::fromUtf8(mai_studio_joined_receipt())) {
            request["lastEvent"]=id;
            rows[index]=request;
            return commitRows(k,rows,false) ? Outcome::Stored : Outcome::Retry;
        }
        static const QRegularExpression marker(R"(^end-final-[0-9a-f]{64}\z)");
        if (kind=="result" && marker.match(id).hasMatch() && text=="已完成（长答复见分段消息）") {
            const auto longId=id.mid(4);
            request["longResultId"]=longId;
            request["waitingForLongResult"]=true;
            request["resultTime"]=incoming["time"];
            for (const auto& part:request["commentary"].toArray()) {
                const auto entry=part.toObject();
                if (entry["itemId"]==longId && entry["text"].isString()) request["waitingForLongResult"]=false;
            }
            request["lastEvent"]=id;
            rows[index]=request;
            return commitRows(k,rows,false) ? Outcome::Stored : Outcome::Retry;
        }
        rows.append(incoming);
    } else if (kind == "receipt") {
        if (previous != "sending" && previous != "sent" && previous != "failed" && previous != "unknown")
            return Outcome::Stored;
        request["status"] = kind;
    } else if (kind == "progress") {
        const auto state = progress["state"].toString();
        // A redelivered approval must not restore the waiting phase either.
        if (state == "approval" && activities_.value(k).value(reply).closed.contains(
                progress["approval"].toObject()["id"].toString())) return Outcome::Stored;
        if (!QStringList{"running", "item", "approval", "question"}.contains(state))
            return Outcome::Stored;
        request["status"] = state;
    } else
        return Outcome::Stored;
    if (!terminal) {
        // The Studio protocol sends transitions, not recurring IM heartbeats.
        // Repeated hints keep both clocks. Only the phase changes on tool use.
        const auto state = request["status"].toString();
        auto phase = RemoteIMActivityKind::MachineWorking;
        if (state == "approval" || state == "question")
            phase = RemoteIMActivityKind::MachineWaiting;
        else if (state == "item" && QStringList{"command", "diff", "tool"}.contains(progress["kind"].toString()))
            phase = RemoteIMActivityKind::MachineTool;
        // The first acknowledgment changes durable delivery state. Once it
        // is stored, phase hints only affect the live clock (never replayed
        // from history). Do not rewrite a whole room or invalidate its rows.
        if (!activities_.value(k).contains(reply)) {
            const auto original = rooms_.value(k);
            request["lastEvent"] = id;
            rows[index] = request;
            rooms_[k]["rows"] = rows;
            if (!persist(k)) {
                rooms_[k] = original;
                return Outcome::Retry;
            }
        }
        auto& live = activities_[k][reply];
        if (live.event == id) return Outcome::Stored;
        live.event = id;
        const auto peer = devices_.value(dev);
        const bool promptChanged = peer.native && validId(peer.grant) &&
                                   live.updatePrompt(progress, k, reply, peer.grant);
        auto& signal = live.signal;
        if (signal.active && signal.kind == phase && live.state == state) {
            // A second prompt may have exactly the same activity phase.
            if (promptChanged && k == selected_) emit activityChanged();
            return Outcome::Stored;
        }
        live.state = state;
        signal.startedAtMs = now();
        signal.activityId = reply;
        signal.kind = phase;
        signal.active = true;
        signal.taskStartedAtMs = request["time"].toInteger();
        // A late acknowledgement can also clear an actual delivery error.
        // Otherwise neither the title nor the message list needs rebuilding.
        if (previous == "failed" || previous == "unknown") emit changed();
        else if (k == selected_) emit activityChanged();
        return Outcome::Stored;
    }
    request["lastEvent"] = id;
    rows[index] = request;
    return commitRows(k, rows, terminal) ? Outcome::Stored : Outcome::Retry;
}

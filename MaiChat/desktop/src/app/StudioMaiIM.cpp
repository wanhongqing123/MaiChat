// Qt adapter for the shared Studio SDK. The account client supplies POST
// authorization; the object store never receives it.
#include "app/StudioSessions.h"
#include "im/RemoteMessageTransport.h"
#include "MaiCurlDownload.h"
#include <QFile>
#include <QFutureWatcher>
#include <QJsonArray>
#include <QJsonDocument>
#include <QPointer>
#include <QTimer>
#include <QtConcurrent>
#include <limits>

namespace {
std::string bytes(const QJsonObject& obj) { return QJsonDocument(obj).toJson(QJsonDocument::Compact).toStdString(); }
QJsonObject parse(const std::string& value) { return QJsonDocument::fromJson(QByteArray::fromStdString(value)).object(); }
bool transfer(const QJsonObject& req,const QString& path) {
    const auto url=req["url"].toString().toUtf8(), local=path.toUtf8();
    const auto size=req["size"].toInteger();
    if (size<1 || size>20*1024*1024) return false;
    QByteArray data;
    const bool upload=req["method"]=="PUT";
    if (upload) {
        QFile file(path);
        if (!file.open(QIODevice::ReadOnly) || file.size()!=size) return false;
        data=file.read(size);
        if (data.size()!=size) return false;
    }
    MaiDownloadOptions options{};
    options.url_utf8=url.constData();
    options.target_path_utf8=local.constData();
    options.max_bytes=size;
    MaiDownloadResult result{};
    mai_studio_transfer(&options,upload?data.constData():nullptr,0,&result);
    return result.status==MAI_DOWNLOAD_OK;
}
}

void StudioSessions::installRelay() {
    QJsonObject peers, grants;
    for (auto it=devices_.cbegin();it!=devices_.cend();++it)
        if (it->native && active(it.key())) {
            peers.insert(it.key(),it->im);
            if (!it->grant.isEmpty()) grants.insert(it.key(),it->grant);
        }
    if (peers==nativePeers_ && grants==nativeGrants_ && inbox_ && inbox_->IsLoggedIn()) return;
    nativePeers_=peers;
    nativeGrants_=grants;
    inbox_.reset();
    if (!relay_ || peers.isEmpty()) return;
    inbox_=std::make_shared<MaiIM::Client>(bytes({{"self",human_},{"human",human_},{"device","owner"},
        {"peers",peers},{"grants",grants},{"sync_inputs",true},{"expires",QDateTime::currentMSecsSinceEpoch()+86400000}}));
    inbox_->AddAdvancedMsgListener([this](const MaiIM::Message& message){ acceptMail(message); });
}

void StudioSessions::drive(MaiIM::Step step,QString path,Reply done) {
    const auto out=parse(step.json);
    if (!inbox_ || !relay_ || !out["ok"].toBool()) return done(out,tr("MaiIM 消息未确认，请稍后重试"));
    if (out.contains("result")) return done(out["result"].toObject(),{});
    const auto request=out["request"].toObject();
    auto complete=[self=QPointer<StudioSessions>(this),client=inbox_,path,done,ticket=out["ticket"].toString().toStdString()]
        (int status,QJsonObject body,qint64 size=0){
        if (!self) return;
        if (client!=self->inbox_) return done({},self->tr("设备名录已更新"));
        auto result=client->Complete(ticket,status,bytes(body),size);
        if (self && client==self->inbox_) self->drive(result,path,done);
    };
    if (request["method"]=="POST")
        return relay_(request["path"].toString(),request["body"].toObject(),complete);
    auto* task=new QFutureWatcher<bool>(this);
    connect(task,&QFutureWatcher<bool>::finished,this,[task,request,complete]{
        task->deleteLater();
        complete(task->result()?200:0,{},request["size"].toInteger());
    });
    task->setFuture(QtConcurrent::run([request,path]{return transfer(request,path);}));
}

void StudioSessions::poll(quint64 generation) {
    if (!relay_ || generation!=generation_ || root_.isEmpty()) return;
    auto again=[self=QPointer<StudioSessions>(this),generation](QJsonObject page,QString error){
        if (!self || self->generation_!=generation) return;
        if (page["needs_roster"].toBool() && !self->refreshing_) self->refresh();
        const int delay=error.isEmpty() && page["more"].toBool() && !page["needs_roster"].toBool()?200:2000;
        QTimer::singleShot(delay,self,[self,generation]{if(self) self->poll(generation);});
    };
    // Refresh quietly so a newly authorized installation can receive messages
    // without disturbing a draft or clearing a working list on a network error.
    const auto at=QDateTime::currentMSecsSinceEpoch();
    if (at>=nextRoster_ && !refreshing_ && loader_) {
        nextRoster_=at+30000;
        const auto serial=++refreshID_;
        loader_([self=QPointer<StudioSessions>(this),serial](QJsonObject roster,QString error) {
            if (self && serial==self->refreshID_ && error.isEmpty()) self->updateRoster(roster,error);
        });
    }
    if (!inbox_ || !inbox_->IsLoggedIn()) {
        QTimer::singleShot(15000,this,[this,generation]{poll(generation);});
        return;
    }
    drive(inbox_->Poll(),{},again);
}

void StudioSessions::acknowledge(const QString& id) {
    if (inbox_ && !id.isEmpty()) drive(inbox_->Ack({id.toStdString()}),{},[](QJsonObject,QString){});
}

void StudioSessions::postpone(const QString& id) {
    if (inbox_ && !id.isEmpty()) drive(inbox_->Defer({id.toStdString()},3000),{},[](QJsonObject,QString){});
}

void StudioSessions::acceptMail(const MaiIM::Message& message) {
    const auto m=parse(message.json), frame=m["frame"].toObject(), a=m["attachment"].toObject();
    const auto sender=m["sender"].toString(), delivery=m["id"].toString();
    if (a.isEmpty()) {
        stored_ = true;
        receive(human_,sender,QByteArray::fromStdString(bytes(frame)),{},{},0,m);
        if (stored_) acknowledge(delivery);
        else postpone(delivery);
    } else {
        QJsonObject envelope{{"namespace","multi-ai-code"},{"version",2},{"origin",m["projection"].toBool()?"human":"machine"},
                            {"studio",frame},{"attachment",a}};
        receive(human_,sender,QByteArray::fromStdString(bytes(envelope)),m["file_id"].toString(),
                a["name"].toString(),a["size"].toInteger(),m);
    }
}

// The roster already selected one provider. Neither the transport nor a
// failed callback is allowed to re-select a different installation.
MaiIM::MessageManager::Transport StudioSessions::studioTransport(const QString& device, const Device& peer) {
    if (!peer.native) return RemoteMessageTransport::legacyStudio(client_);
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
        } else {
            message = inbox_->CreateCustomMessage(draft.data);
        }
        if (!message) return cb.OnError(MaiIM::SendError::InvalidArgument, {});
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

void StudioSessions::sendToDevice(const QString& device, const QByteArray& data, const QString& path,
                                  const QString& name, Submitted done) {
    if (!active(device)) return done(Submission::Failed);
    const auto peer = devices_.value(device);
    using Manager = MaiIM::MessageManager;
    auto draft = path.isEmpty() ? Manager::CreateCustomMessage(data.toStdString())
                                : Manager::CreateFileMessage(path.toStdString(), name.toStdString());
    if (!path.isEmpty()) draft.cloudCustomData = data.toStdString();
    Manager(studioTransport(device, peer)).SendMessage(
        std::move(draft), peer.im.toStdString(), {},
        {[done](const MaiIM::SendReceipt&) { done(Submission::Accepted); },
         [done](MaiIM::SendError error, const std::string&) {
             done(error == MaiIM::SendError::OutcomeUnknown ? Submission::Unknown : Submission::Failed);
         }});
}

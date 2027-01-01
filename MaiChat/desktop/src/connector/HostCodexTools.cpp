#include "connector/HostCodexTools.h"
#include "connector/HostCodexSource.h"
#include <QSettings>
#include <QCryptographicHash>
#include <QUuid>
#include <QJsonDocument>
namespace {
QString uuid() {
    return QUuid::createUuid().toString(QUuid::WithoutBraces);
}
QString digest(const QByteArray& value) {
    return QString::fromLatin1(QCryptographicHash::hash(value, QCryptographicHash::Sha256).toHex());
}
QByteArray json(const QJsonObject& value) {
    return QJsonDocument(value).toJson(QJsonDocument::Compact);
}
QJsonObject response(const QJsonValue& id, bool ok, const QString& output) {
    const QJsonObject content{{"type", "inputText"}, {"text", output}};
    return {{"id", id}, {"result", QJsonObject{{"success", ok}, {"contentItems", QJsonArray{content}}}}};
}
} // namespace

HostCodexTools::HostCodexTools(HostCodexConnection* host, std::shared_ptr<MaiSharedToolService> service,
                               Current current, QObject* parent)
    : ConnectorTools(host->account_,host->defaultWorkspace(),std::move(service),std::move(current),parent),
      host_(host) {
    notice = [this](const QString& message) { if (host_) emit host_->notice(message); };
    Provider provider;
    provider.ready = [this] { return host_ && host_->ready() && !host_->attached_; };
    provider.ids = [this] { return host_->sources_.keys(); };
    provider.known = [this](QString id) { return privateRoom(id); };
    provider.find = [this](QString id) {
        const auto src = host_->source(id);
        if (!src) return Target{};
        return Target{host_->session(id),src->threadName_.isEmpty() ? src->catalogTitle_ : src->threadName_,
                      src->workspace_,src->turn_,src->busy(),!src->pendingInput_.isEmpty() || src->resuming_ || src->interrupting_};
    };
    provider.create = [this](QString dir,QString title,Created done) {
        host_->createThread(dir,[self = QPointer<HostCodexTools>(this),title,done](const QString& id) {
            if (!self || !self->host_ || !self->authorized() || !self->host_->source(id)) return done({});
            if (title.isEmpty()) return done(id);
            self->host_->source(id)->runCommand("rename",title,[done,id](QJsonObject) { done(id); },
                                              HostCodexSource::Audience::Owner);
        });
    };
    provider.rename = [this](QString id,QString title,auto done) {
        auto src = host_->source(id);
        if (!src) return done(tr("会话已断开"));
        src->runCommand("rename",title,[done](QJsonObject r) { done(r["error"].toString()); },
                        HostCodexSource::Audience::Owner);
    };
    provider.history = [this](auto args,auto done) { history(args,done); };
    addProvider("host-codex",std::move(provider));
    host->toolCatalog_ = [this] { return host_ && host_->ready() && !host_->attached_ ? catalog() : QJsonArray{}; };
    host->isHostTool_ = [this](const QString& id,const QString& name) {
        if (!privateRoom(id)) return false;
        for (const auto& spec : catalog()) if (spec.toObject()["name"] == name) return true;
        return false;
    };
    host->toolThreadCreated_ = [this](const QString& thread) {
        QSettings().setValue(settingsKey_ + "threads/" + digest(thread.toUtf8()), true);
    };
    host->toolCall_ = [this](auto* source, const auto& msg) { start(msg, source); };
    host->cancelTools_ = [this](auto* source, const auto& id) { cancel(source, id); };
    connect(host,&HostCodexConnection::connectedChanged,this,[this](bool) { stateChanged("host-codex"); });
    connect(host,&HostCodexConnection::threadDeleted,this,[this](QString id) {
        QSettings().remove(settingsKey_ + "threads/" + digest(id.toUtf8()));
        forget(id);
    });
    connect(host,&HostCodexConnection::catalogPage,this,[this](const QJsonArray&,const QString& cursor,bool) {
        if (cursor.isEmpty()) QTimer::singleShot(0,this,[this] { poll(); });
    });
}

HostCodexTools::~HostCodexTools() {
    if (host_) {
        host_->toolCatalog_ = {};
        host_->isHostTool_ = {};
        host_->toolThreadCreated_ = {};
        host_->toolCall_ = {};
        host_->cancelTools_ = {};
    }
}
bool HostCodexTools::privateRoom(const QString& thread) const {
    return !thread.isEmpty() && QSettings().value(settingsKey_ + "threads/" + digest(thread.toUtf8()), false).toBool();
}
void HostCodexTools::start(const QJsonObject& request, HostCodexSource* source) {
    const auto rpcId = request["id"];
    const auto params = request["params"].toObject();
    const auto name = params["tool"].toString();
    const auto call = params["callId"].toString();
    const auto args = params["arguments"].toObject();
    const auto reject = [&](const QString& reason) { host_->transport_.send(response(rpcId, false, reason)); };
    if (!authorized() || !privateRoom(source->thread_) || (params.contains("namespace") && !params["namespace"].isNull()) ||
        call.isEmpty() || call.size() > 256 || call.contains(QChar::Null) ||
        (!rpcId.isDouble() && !rpcId.isString()) || host_->source(source->thread_).get() != source)
        return reject(tr("此会话未授权使用该工具"));
    if (source->dispatchedTools_.contains(call)) return reject(tr("重复的工具调用"));
    source->dispatchedTools_.insert(call);
    Origin origin;
    origin.owner = source;
    origin.backend = "host-codex";
    origin.thread = source->thread_;
    origin.turn = source->turn_;
    origin.workspace = source->workspace();
    origin.model = source->model_;
    origin.delegated = source->delegated_;
    origin.live = [this,source,turn = origin.turn] {
        return host_ && !host_->attached_ && host_->ready() && source->turn_ == turn &&
               !source->interrupting_ && host_->source(source->thread_).get() == source;
    };
    origin.ask = [source,rpcId](MaiConversationApproval approval, auto decide) {
        const auto key = QString::fromStdString(approval.permissionId);
        source->approvals_.insert(key,rpcId);
        source->toolDecisions_.insert(key,std::move(decide));
        source->changed();
        source->publish(std::move(approval));
    };
    origin.dismiss = [source](QString ticket) {
        if (!source->toolDecisions_.remove(ticket)) return;
        source->approvals_.remove(ticket);
        source->publish(MaiConversationApprovalRemoved{ticket.toStdString()});
        source->changed();
    };
    origin.reply = [this,rpcId](bool success,QString result) {
        if (host_) host_->transport_.send(response(rpcId,success,result));
    };
    invoke(std::move(origin),rpcId,call,name,params["arguments"]);
}

void HostCodexTools::history(QJsonObject args, std::function<void(QJsonObject,QString)> finish) {
    QPointer<HostCodexTools> self(this);
    const auto thread = args["thread"].toString();
    // Request only this native thread. Never serialize raw host events,
    // reasoning, tool arguments or tool results into another model input.
    const auto cursor = args["cursor"].toString();
    const auto filter = args["search"].toString();
    const int limit = args["max_messages"].toInt(20);
    const bool status = args["status"].toBool();
    QJsonObject params{
        {"threadId", thread}, {"limit", status ? 50 : 8}, {"itemsView", "full"}, {"sortDirection", "desc"}};
    QJsonObject position;
    if (!cursor.isEmpty()) {
        if (const auto* saved = historyPages_.object(cursor)) position = *saved;
        if (position["thread"] != thread || position["filter"] != filter)
            return finish({}, tr("历史游标无效或已过期"));
        if (!position["cursor"].toString().isEmpty()) params["cursor"] = position["cursor"];
    }
    return host_->rpc(
        "thread/turns/list", params,
        [self, thread, args, finish, params, position, limit, filter, status](const QJsonObject& r, bool ok) {
            if (!self || !self->authorized()) return;
            if (!ok || !r["data"].isArray()) return finish({}, tr("读取会话历史失败"));
            QJsonArray messages;
            QString next;
            int budget = 192 * 1024;
            bool seeking = position.contains("resume");
            for (const auto& value : r["data"].toArray()) {
                auto turn = value.toObject();
                if (status) {
                    if (turn["id"] == args["turn_id"])
                        return finish( {{"turn_id", turn["id"]}, {"status", turn["status"]}},{});
                    continue;
                }
                const auto items = turn["items"].toArray();
                for (auto it = items.constEnd(); it != items.constBegin();) {
                    auto item = (*--it).toObject();
                    const auto type = item["type"].toString();
                    QString role, body;
                    if (type == "userMessage") {
                        role = "user";
                        for (auto part : item["content"].toArray()) {
                            const auto c = part.toObject();
                            body += c["type"] == "text" ? c["text"].toString() : QStringLiteral("[attachment]");
                        }
                    } else if (type == "agentMessage" && turn["status"] == "completed") {
                        role = "assistant";
                        body = item["text"].toString();
                    } else if (type == "commandExecution" || type == "fileChange" || type == "webSearch" ||
                               type == "mcpToolCall" || type == "dynamicToolCall") {
                        role = "tool";
                        body = item["tool"].toString(type) + " " + item["status"].toString();
                    } else
                        continue;
                    if (body.isEmpty() || !body.contains(filter, Qt::CaseInsensitive)) continue;
                    const auto id = item["id"].toString();
                    if (seeking && (position["turn"] != turn["id"] || position["resume"] != id)) continue;
                    seeking = false;
                    QJsonObject row{{"role", role},
                                    {"message_id", id},
                                    {"turn_id", turn["id"]},
                                    {"text", body.left(12000)},
                                    {"truncated", body.size() > 12000}};
                    budget -= json(row).size();
                    if (messages.size() >= limit || budget < 0) {
                        next = uuid();
                        self->historyPages_.insert(next, new QJsonObject{{"thread", thread},
                                                                         {"filter", filter},
                                                                         {"cursor", params.value("cursor")},
                                                                         {"turn", turn["id"]},
                                                                         {"resume", id}});
                        break;
                    }
                    messages.append(row);
                }
                if (!next.isEmpty()) break;
            }
            if (status) return finish( {{"turn_id", args["turn_id"]}, {"status", "unknown"}},{});
            if (seeking) return finish({}, tr("历史已变更，请重新查询"));
            if (next.isEmpty() && !r["nextCursor"].toString().isEmpty()) {
                next = uuid();
                self->historyPages_.insert(
                    next,
                    new QJsonObject{{"thread", thread}, {"filter", filter}, {"cursor", r["nextCursor"]}});
            }
            finish( {{"messages", messages}, {"next_cursor", next}},{});
        });
}

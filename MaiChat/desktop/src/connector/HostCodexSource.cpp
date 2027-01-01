#include "agent/DesktopTextCapsule.h"
#include "connector/HostCodexSource.h"
#include "MaiConversationStep.h"
#include <limits>
#include <QDateTime>
#include <QCryptographicHash>
#include <QDir>
#include <QTimer>
#include <QRegularExpression>
#include <QJsonDocument>
#include <QUuid>
#include <QUrl>
#include <algorithm>
#include <utility>

namespace {
// Codex records clientInfo.name at creation. Keep this stable across releases.
const auto kConnectorName = QStringLiteral("maichat_connector");
std::string bytes(const QString& s) { return s.toStdString(); }
QString text(const std::string& s) { return QString::fromStdString(s); }
QString uuid() { return QUuid::createUuid().toString(QUuid::WithoutBraces); }
QString value(const QJsonObject& o, const QString& k) { return o.value(k).toString(); }
QString title(const QJsonObject& row) {
    const auto name = value(row, "name").trimmed();
    return (name.isEmpty() ? value(row, "preview") : name).simplified().left(96);
}
// The host protocol exposes a query or a structured search action. Do not
// copy opaque results, URL credentials or query strings into tool previews.
QString searchPreview(const QJsonObject& item) {
    const auto action = item["action"].toObject();
    const auto type = value(action, "type");
    if (type == "openPage" || type == "findInPage") {
        const QUrl url(value(action, "url"));
        const auto site = url.host().left(256);
        const auto pattern = value(action, "pattern").simplified().left(256);
        if (type == "findInPage" && !pattern.isEmpty())
            return QObject::tr("页内查找 %1").arg(pattern) + (site.isEmpty() ? QString() : " · " + site);
        if (!site.isEmpty()) return QObject::tr("打开网页 %1").arg(site);
        return {};
    }
    QStringList queries;
    for (auto query : action["queries"].toArray()) {
        const auto line = query.toString().simplified();
        if (!line.isEmpty()) queries << line.left(512);
        if (queries.size() == 5) break;
    }
    if (!queries.isEmpty()) return queries.join('\n');
    const auto single = value(action, "query").simplified();
    return (single.isEmpty() ? value(item, "query").simplified() : single).left(512);
}

bool inlineImage(const std::string& url) {
    return url.rfind("data:image/png;base64,", 0) == 0 || url.rfind("data:image/jpeg;base64,", 0) == 0 ||
           url.rfind("data:image/webp;base64,", 0) == 0 || url.rfind("data:image/gif;base64,", 0) == 0;
}
} // namespace

QString HostCodexSource::preparedImagePath(const std::string& id) const {
    const auto* file = images_.object(text(id));
    return file ? file->fileName() : QString();
}

QString HostCodexSource::prepareImage(const QString& url) {
    // Only inline pixels are eligible. A host path or network URL is never
    // opened. Repeated events and history resolve to the same opaque ID.
    if (url.size() > 48 * 1024 * 1024 || !inlineImage(bytes(url.left(32)))) return {};
    const auto data = QByteArray::fromBase64Encoding(url.mid(url.indexOf(',') + 1).toLatin1(),
                                                     QByteArray::AbortOnBase64DecodingErrors);
    if (!data || data.decoded.isEmpty()) return {};
    const auto id = "connector-image-" + QString::fromLatin1(
        QCryptographicHash::hash(data.decoded, QCryptographicHash::Sha256).toHex());
    if (images_.contains(id)) return id;
    auto file = std::make_unique<QTemporaryFile>(QDir::tempPath() + "/maichat-XXXXXX." +
                                                url.section('/', 1, 1).section(';', 0, 0));
    if (!file->open() || file->write(data.decoded) != data.decoded.size() || !file->flush()) return {};
    file->close();
    images_.insert(id, file.release(), qMax<qsizetype>(4096, data.decoded.size()));
    return id;
}

// Display only. Raw RPC payloads, reasoning, tool arguments, file contents
// and provider error bodies are not conversation messages.
std::optional<MaiConversationMessage> HostCodexSource::project(const QJsonObject& item, const QString& turn, qint64 when, bool done,
                                              qint64 end) {
    const auto id = value(item, "id"), kind = value(item, "type");
    if (id.isEmpty() || turn.isEmpty()) return {};
    MaiConversationMessage m;
    m.id = bytes(turn + "/" + id);
    m.turnId = bytes(turn);
    m.createdMillis = when;
    m.completedMillis = done ? (end ? end : when) : 0;
    MaiConversationPart part;
    part.id = bytes(id);
    part.createdMillis = when;
    if (kind == "userMessage") {
        m.role = MaiConversationRole::User;
        m.direction = MaiConversationDirection::Outgoing;
        m.delivery = MaiConversationDelivery::Sent;
        for (const auto& v : item["content"].toArray()) {
            auto p = v.toObject();
            if (p["type"] == "text") part.text += bytes(value(p, "text"));
            else if (p["type"] == "image" || p["type"] == "localImage") {
                const auto key = prepareImage(value(p, "url"));
                if (key.isEmpty()) {
                    part.text += bytes(tr("图片不可用"));
                    continue;
                }
                MaiConversationPart image;
                image.id = part.id + "_image_" + std::to_string(m.parts.size());
                image.kind = MaiConversationPartKind::Image;
                image.attachmentId = bytes(key);
                image.createdMillis = when;
                m.parts.push_back(std::move(image));
            }
            // Local transcripts never persist or display inline audio bytes.
            else if (p["type"] == "audio" || p["type"] == "localAudio")
                part.text += bytes(tr("[语音]"));
            else part.text += "[attachment]";
        }
    } else if (kind == "agentMessage") {
        part.text = bytes(value(item, "text"));
    } else if (kind == "commandExecution" || kind == "fileChange" || kind == "mcpToolCall" ||
               kind == "dynamicToolCall" || kind == "webSearch" || kind == "collabAgentToolCall") {
        auto name = bytes(item["tool"].toString(kind));
        // Only a short label travels with the row. The complete fields stay
        // in the per-thread cache and are read when a disclosure opens.
        if (kind == "commandExecution") {
            name = "commandExecution";
            part.text = bytes(value(item,"command").simplified().left(180));
        }
        if (kind == "webSearch") part.text = bytes(searchPreview(item));
        auto status = value(item, "status");
        // A search has no native status. Only its completion proves success.
        if (status.isEmpty() && !done) status = "running";
        if (status.isEmpty() && done && kind == "webSearch") status = "completed";
        const auto code = item["exitCode"].toInteger(std::numeric_limits<qint64>::max());
        std::optional<int> exit;
        if (code >= std::numeric_limits<int>::min() && code <= std::numeric_limits<int>::max()) exit = int(code);
        std::optional<double> duration;
        if (item["durationMs"].isDouble()) duration = item["durationMs"].toDouble();
        maiConversationSetTool(part, name, bytes(status), exit, duration);
    } else
        return {};
    if (m.parts.empty() || !part.text.empty()) m.parts.insert(m.parts.begin(), std::move(part));
    return m;
}
namespace {
// An assistant item, not a turn, is the boundary between two runs of tools.
// Never promote an unfinished text snapshot to a committed answer. Completed
// commentary can survive a later cancellation or an in-progress history read.
bool isStepText(const QJsonObject& item) {
    return item["phase"] == "commentary" || item["phase"] == "partial_answer";
}

bool committedText(const QJsonObject& item, bool completedTurn, bool completedItem) {
    const auto status = value(item, "status");
    if (!status.isEmpty() && status != "completed") return false;
    const auto display = item["moderation"].toObject()["display"].toObject();
    const bool committed = completedTurn || (isStepText(item) &&
        (completedItem || status == "completed" || item["completedAtMs"].toInteger() > 0));
    return maiConversationTextVisible(bytes(value(item, "text").trimmed()), committed,
                                      display.isEmpty() || display["mode"] == "show");
}
} // namespace

HostCodexConnection::HostCodexConnection(QString account, QObject* parent)
    : QObject(parent), account_(std::move(account)) {
    connect(&transport_, &HostCodexTransport::closed, this, &HostCodexConnection::reset);
    connect(&transport_, &HostCodexTransport::message, this, &HostCodexConnection::receive);
    connect(&transport_, &HostCodexTransport::connected, this, [this] {
        rpc("initialize", {{"clientInfo", QJsonObject{{"name", kConnectorName}, {"version", "1.0.0"}}},
                           {"capabilities", QJsonObject{{"experimentalApi",true}}}},
            [this](const QJsonObject& hello, bool ok) {
                if (ok && !transport_.matchesProfile(hello["codexHome"].toString()))
                    return reset(tr("Codex 工作目录与当前账号不符，请重新连接"));
                if (!ok || !transport_.send({{"method", "initialized"}}))
                    return reset(tr("Codex 初始化失败，请检查版本"));
                // The handshake reports the running CLI. thread.cliVersion
                // only identifies the version that originally created a thread.
                static const QRegularExpression version(
                    QStringLiteral(R"(^maichat_connector/([0-9]+\.[0-9]+\.[0-9]+[a-zA-Z0-9.+-]{0,64})(?: |$))"));
                cliVersion_ = version.match(hello["userAgent"].toString()).captured(1);
                checkAccount(true);
            });
    });
}

// An initialized transport may still have no usable account. Ask the
// external CLI itself, including for providers that do not require OpenAI.
void HostCodexConnection::checkAccount(bool canStartLogin) {
    rpc("account/read", {{"refreshToken", false}}, [this, canStartLogin](const QJsonObject& result, bool ok) {
        if (!ok) return reset(tr("无法读取本机 Codex 登录状态，请重试"));
        const auto account = result.value("account");
        if ((account.isObject() && !value(account.toObject(), "type").isEmpty()) || result["requiresOpenaiAuth"] == false)
            return finishConnection();
        if (!account.isNull() || result["requiresOpenaiAuth"] != true || !canStartLogin)
            return reset(tr("未能确认 Codex 登录，请重新连接"));
        rpc("account/login/start", {{"type", "chatgpt"}}, [this](const QJsonObject& login, bool started) {
            if (!started || login["type"] != "chatgpt" || login["loginId"].toString().isEmpty())
                return reset(tr("无法启动 Codex 登录，请检查本机 Codex 版本"));
            loginId_ = login["loginId"].toString();
            const QUrl url(login["authUrl"].toString(), QUrl::StrictMode);
            // Never forward auth URLs to peers or open an arbitrary scheme.
            if (!url.isValid() || url.scheme() != "https" || !url.userInfo().isEmpty() ||
                url.port(443) != 443 || (url.host() != "auth.openai.com" && url.host() != "chatgpt.com") ||
                !openLoginUrl || !openLoginUrl(url)) {
                cancelLogin();
                return reset(tr("无法打开 Codex 登录页，请检查默认浏览器后重试"));
            }
            QTimer::singleShot(5 * 60 * 1000, this, [this, generation = generation_] {
                if (generation != generation_ || !awaitingLogin()) return;
                cancelLogin();
                reset(tr("Codex 登录超时，请重新连接"));
            });
            emit loginPending();
        });
    });
}

void HostCodexConnection::cancelLogin() {
    if (loginId_.isEmpty()) return;
    transport_.send({{"id", QString::number(++serial_)}, {"method","account/login/cancel"},
                     {"params",QJsonObject{{"loginId",loginId_}}}});
    loginId_.clear();
}

void HostCodexConnection::finishConnection() {
    connecting_ = false;
    ready_ = true;
    emit connectedChanged(true, tr("已连接"));
    refresh();
    rpc("model/list", {{"limit", 100}}, [this](const QJsonObject& r, bool success) {
        if (!success) return;
        for (auto entry : r["data"].toArray()) {
            auto o = entry.toObject();
            if (o["hidden"].toBool()) continue;
            MaiConversationModelOption choice;
            choice.id = bytes(o["model"].toString(value(o, "id")));
            choice.title = bytes(value(o, "displayName"));
            for (auto level : o["supportedReasoningEfforts"].toArray())
                choice.efforts.push_back(bytes(value(level.toObject(), "reasoningEffort")));
            if (!choice.id.empty()) models_.push_back(std::move(choice));
        }
        const auto open = sources_.values();
        for (const auto& src : open) {
            src->publish(src->capabilities());
            src->publishModels();
        }
    });
}

void HostCodexConnection::connectHost(const QString& program, bool attach, const QString& socket) {
    if (ready_ || connecting_ || account_.isEmpty()) return;
    connecting_ = true;
    attached_ = attach;
    const auto token = ++generation_;
    transport_.start(program, attach, socket, account_);
    QTimer::singleShot(15000, this, [this, token] {
        if (connecting_ && !awaitingLogin() && generation_ == token) reset(tr("连接 Codex 超时，请重试"));
    });
}
void HostCodexConnection::disconnectHost() {
    cancelLogin();
    reset(tr("未连接"));
}
void HostCodexConnection::reset(const QString& reason) {
    transport_.stop();
    connecting_ = false;
    loginId_.clear();
    ++generation_;
    for (const auto& session : std::as_const(sessions_)) session->shutdown();
    sessions_.clear();
    catalogIds_.clear();
    deletedIds_.clear();
    for (const auto& src : std::as_const(sources_)) {
        src->close();
        src->connection_.clear();
    }
    sources_.clear();
    requests_.clear();
    models_.clear();
    cliVersion_.clear();
    selecting_ = ready_ = false;
    emit connectedChanged(false, reason);
}

void HostCodexConnection::rpc(const QString& method, QJsonObject params, Reply reply) {
    // Both UI and remote creation/resume use the same per-thread option.
    // Keep steering in Core's pending queue until the current response finishes.
    if (method == "thread/start" || method == "thread/resume") {
        auto config = params.value("config").toObject();
        config.insert("features.instant_interrupt", false);
        params.insert("config", config);
    }
    const auto id = QString::number(++serial_);
    if (requests_.size() >= 64 || !transport_.send({{"id", id}, {"method", method}, {"params", params}}))
        return reply({}, false);
    requests_.insert(id, std::move(reply));
    QTimer::singleShot(30000, this, [this, id] {
        if (auto reply = requests_.take(id)) reply({}, false);
    });
}

void HostCodexConnection::refresh(const QString& cursor) {
    if (!ready_) return;
    QJsonObject params{{"limit", 50}, {"modelProviders", QJsonArray{}}};
    if (!cursor.isEmpty()) params.insert("cursor", cursor);
    const auto token = ++catalog_;
    rpc("thread/list", params, [this, token, cursor](const QJsonObject& r, bool ok) {
        if (token != catalog_) return;
        if (!ok || !r["data"].isArray()) return emit catalogFailed();
        // The local app-server rejects thread/list.originators. Filter each
        // page before the UI or Session Sync sees any third-party metadata.
        if (cursor.isEmpty()) catalogIds_.clear();
        QJsonArray rows;
        for (const auto& item : r["data"].toArray()) {
            const auto row = item.toObject();
            const auto id = value(row, "id");
            // After thread/revert the server can list both rollouts with
            // one thread ID. Keep only its newest entry across all pages.
            if (id.isEmpty() || deletedIds_.contains(id) || row["originator"] != kConnectorName || catalogIds_.contains(id)) continue;
            catalogIds_.insert(id);
            rows.append(row);
        }
        emit catalogPage(rows, value(r, "nextCursor"), !cursor.isEmpty());
    });
}

void HostCodexConnection::registerThread(const QJsonObject& entry) {
    const auto id = value(entry, "id");
    if (!ready_ || !catalogIds_.contains(id)) return;
    if (auto existing = source(id)) {
        existing->catalogTitle_ = title(entry);
        return;
    }
    auto src = std::shared_ptr<HostCodexSource>(new HostCodexSource(this, id, entry, false));
    src->catalogTitle_ = title(entry);
    sources_.insert(id, src);
    MaiConversationIdentity identity{"host-codex", bytes(account_), bytes(id)};
    sessions_.insert(id, std::make_shared<MaiConversationSession>(identity, src));
}

void HostCodexConnection::selectThread(const QString& id) {
    if (!ready_ || selecting_ || (!catalogIds_.contains(id) && !sessions_.contains(id))) return;
    if (auto src = source(id)) {
        if (src->deleting_) return emit notice(tr("此对话正在删除"));
        if (src->resumed_) return emit selected(id, {});
        if (src->resuming_) return emit notice(tr("会话正在打开，请稍后再试"));
        src->resuming_ = true;
    }
    begin("thread/resume", {{"threadId", id}, {"excludeTurns", true}});
}
void HostCodexConnection::createThread(const QString& dir, Created remote) {
    if (!QDir::isAbsolutePath(dir) || !QDir(dir).exists()) {
        if (remote) remote({});
        return;
    }
    QJsonObject params{{"cwd", dir}};
    if (!attached_ && toolCatalog_) {
        const auto catalog = toolCatalog_();
        if (!catalog.isEmpty()) params["dynamicTools"] = catalog;
    }
    begin("thread/start", params, std::move(remote));
}

void HostCodexConnection::begin(QString method, const QJsonObject& params, Created remote) {
    if (!ready_ || selecting_) {
        if (remote) remote({});
        return;
    }
    selecting_ = true;
    emit openingChanged(true);
    rpc(method, params, [this, params, remote = std::move(remote)](const QJsonObject& r, bool ok) {
        selecting_ = false;
        if (auto src = source(value(params, "threadId"))) src->resuming_ = false;
        emit openingChanged(false);
        const auto row = r["thread"].toObject();
        const auto id = value(row, "id");
        if (!ok || id.isEmpty() || (params.contains("threadId") && params["threadId"] != id)) {
            if (remote) return remote({});
            return emit notice(tr("未能打开该会话，请稍后重试。"));
        }
        // A successful local start is authoritative even before its first
        // turn persists. An arbitrary resume must never confer ownership.
        if (!params.contains("threadId")) {
            catalogIds_.insert(id);
            if (params.contains("dynamicTools") && toolThreadCreated_) toolThreadCreated_(id);
        }
        registerThread(row);
        auto src = source(id);
        if (!src) { if (remote) remote({}); return; }
        src->fresh_ = !params.contains("threadId");
        if (src->fresh_) src->createdHere_ = true;
        src->needsTitle_ = src->fresh_ && title(row).isEmpty();
        src->resumed_ = true;
        src->settings(r);
        src->publishSettings();
        // A phone opening a new room must not steal the desktop draft.
        if (remote) {
            emit remoteThreadCreated(row);
            return remote(id);
        }
        emit selected(id, title(row));
    });
}

bool HostCodexConnection::hasActiveThreads() const {
    for (const auto& src : sources_)
        if (src->busy()) return true;
    return false;
}

void HostCodexConnection::deleteThread(const QString& id) {
    const auto src = source(id);
    if (!ready_ || attached_ || !src || !session(id)) return emit notice(tr("对话已不可用"));
    if (selecting_ || src->busy()) return emit notice(tr("请等待对话空闲后再删除"));
    src->deleting_ = true;
    src->changed();
    rpc("thread/delete", {{"threadId", id}}, [this, id, src](const QJsonObject&, bool ok) {
        if (source(id) != src) return; // A matching notification may arrive before the RPC result.
        if (ok) return retireDeletedThread(id);
        src->deleting_ = false;
        src->changed();
        emit notice(tr("Codex 未确认删除，请刷新后重试"));
    });
}

void HostCodexConnection::retireDeletedThread(const QString& id) {
    auto src = sources_.take(id);
    if (!src) return;
    // A late list page must not re-share an already deleted conversation.
    deletedIds_.insert(id);
    catalogIds_.remove(id);
    auto routed = sessions_.take(id);
    DesktopTextCapsule::erase({"host-codex", bytes(account_), bytes(id)});
    emit threadDeleted(id);
    if (routed) routed->shutdown();
    src->close();
    src->connection_.clear();
}

bool HostCodexConnection::releaseIdleThread(const QString& id) {
    const auto src = source(id);
    if (!src || src->busy() || src->fresh_ || (session(id) && session(id)->hasRemotePorts())) return false;
    if (auto routed = sessions_.take(id)) routed->shutdown();
    src->close();
    src->connection_.clear();
    sources_.remove(id);
    rpc("thread/unsubscribe", {{"threadId", id}}, [](auto, bool) {});
    return true;
}

void HostCodexConnection::receive(const QJsonObject& msg) {
    if (msg.contains("id") && !msg.contains("method")) {
        if (auto reply = requests_.take(value(msg, "id"))) reply(msg["result"].toObject(), msg.contains("result"));
        return;
    }
    const auto params = msg["params"].toObject();
    const auto id = value(params, "threadId");
    const auto method = value(msg, "method");
    if (!msg.contains("id") && method == "account/login/completed") {
        // Attached servers can have a second client logging in concurrently.
        if (loginId_.isEmpty() || value(params,"loginId") != loginId_) return;
        loginId_.clear();
        if (!params["success"].toBool()) return reset(tr("Codex 登录未完成，请重新连接"));
        return checkAccount(false);
    }
    if (!msg.contains("id") && method == "thread/deleted" && !attached_ && source(id))
        return retireDeletedThread(id);
    // A shared background CLI can change its catalog while this page is open.
    // Coalesce notifications and reapply the same originator filter as on login.
    if (!msg.contains("id") && !refreshScheduled_ &&
        ((method == "thread/started" && params["thread"].toObject()["originator"] == kConnectorName) ||
         method == "thread/unarchived" || (method == "thread/archived" && catalogIds_.contains(id)))) {
        refreshScheduled_ = true;
        QTimer::singleShot(200, this, [this, generation = generation_] {
            refreshScheduled_ = false;
            if (generation == generation_) refresh();
        });
    }
    if (auto src = source(id)) {
        if (msg.contains("id"))
            src->approval(msg);
        else
            src->receive(msg);
    } else if (msg.contains("id")) {
        // Do not offer an unrelated request to the currently selected thread.
        transport_.send(
            {{"id", msg["id"]}, {"error", QJsonObject{{"code", -32601}, {"message", "Unsupported host request"}}}});
    }
}

HostCodexSource::HostCodexSource(HostCodexConnection* connection, QString thread, const QJsonObject& settings,
                                 bool fresh)
    : connection_(connection), thread_(std::move(thread)), workspace_(value(settings, "cwd")),
      provider_(value(settings, "modelProvider")), threadName_(value(settings, "name")),
      model_(value(settings, "model")),
      effort_(value(settings, "reasoningEffort")), fresh_(fresh),
      needsTitle_(fresh && title(settings["thread"].toObject()).isEmpty()) {}

void HostCodexSource::rpc(const QString& method, QJsonObject params, HostCodexConnection::Reply reply) {
    // A catalog eviction or disconnect invalidates any in-flight history reply.
    connection_->rpc(method, std::move(params),
                     [self = QPointer<HostCodexSource>(this), token = generation_,
                      reply = std::move(reply)](const QJsonObject& r, bool ok) {
                         if (self && self->connection_ && self->generation_ == token) reply(r, ok);
                     });
}
bool HostCodexSource::busy() const {
    return deleting_ || clearing_ || renaming_ || resuming_ || deferred_ || !policyRequest_.empty() ||
           !turn_.isEmpty() || !pendingInput_.isEmpty() || !approvals_.isEmpty() || !questions_.isEmpty();
}
HostCodexSource::Status HostCodexSource::status() const {
    if (deleting_) return Status::Deleting;
    if (!questions_.isEmpty()) return Status::Question;
    if (!approvals_.isEmpty()) return Status::Approval;
    if (!turn_.isEmpty()) return Status::Running;
    return pendingInput_.isEmpty() ? outcome_ : Status::Idle;
}
void HostCodexSource::changed() {
    if (connection_) emit connection_->statusChanged(thread_);
}

MaiConversationCapabilities HostCodexSource::capabilities() const {
    MaiConversationCapabilities caps;
    caps.send = caps.interrupt = caps.history = caps.approvals = connection_ && connection_->ready_;
    caps.questions = connection_ && connection_->ready_;
    caps.toolDetails = caps.send;
    caps.permissionSettings = caps.send && resumed_;
    caps.modelSelection = connection_ && !connection_->models_.empty();
    return caps;
}
void HostCodexSource::publish(MaiConversationEventBody body) {
    // A successful /clear resets Codex, never the independent owner archive.
    if (connection_) DesktopTextCapsule::record({"host-codex", bytes(connection_->account_), bytes(thread_)}, body);
    // A subscriber may close its session in response to a delivery.
    auto callback = handler_;
    if (callback) callback({scope_, ++sequence_, std::move(body)});
}
bool HostCodexSource::selectModel(const std::string& model, const std::string& effort, const std::string& request) {
    const auto& models = connection_->models_;
    const auto found = std::find_if(models.begin(), models.end(), [&](const auto& m) { return m.id == model; });
    if (found == models.end() || busy() ||
        (!effort.empty() && std::find(found->efforts.begin(), found->efforts.end(), effort) == found->efforts.end()))
        return false;
    // Both the picker and slash command apply only to future turns here.
    if (model_ != text(model)) {
        usage_.reset();
        summaries_.clear();
    }
    model_ = text(model);
    effort_ = text(effort);
    publishModels(request);
    return true;
}
void HostCodexSource::publishModels(const std::string& request) {
    if (connection_ && !connection_->models_.empty())
        publish(MaiConversationModelState{request, bytes(model_), bytes(effort_), connection_->models_});
}
void HostCodexSource::open(const MaiConversationScope& scope, EventHandler handler) {
    if (!connection_ || !connection_->ready_ || scope.identity.backendId != "host-codex" ||
        scope.identity.accountId != bytes(connection_->account_) || thread_.isEmpty() ||
        scope.identity.conversationId != bytes(thread_))
        return;
    scope_ = scope;
    sequence_ = 0;
    handler_ = std::move(handler);
    publishSettings();
}
void HostCodexSource::cancelHostTools(const QJsonValue& request) {
    if (connection_ && connection_->cancelTools_) connection_->cancelTools_(this, request);
}
void HostCodexSource::close() {
    cancelHostTools();
    ++generation_;
    handler_ = {};
    toolDecisions_.clear();
    approvals_.clear();
    questions_.clear();
    closedItems_.clear();
    pendingAnswers_.clear();
    shells_.clear();
    policyRequest_.clear();
    requestedPolicy_.reset();
    turn_.clear();
    pendingInput_.clear();
    deferred_.reset();
}
void HostCodexSource::cancelDeferredInput() {
    if (auto input = std::exchange(deferred_, std::nullopt))
        failure(input->command.requestId, tr("任务已停止或变更，补充消息未提交"));
}
void HostCodexSource::failure(const std::string& request, const QString& message) {
    publish(MaiConversationFailure{request, "host_codex_failed", bytes(message)});
    notice_ = message;
    changed();
}
void HostCodexSource::updateTurn(const QString& id, qint64 started) {
    if (turn_ == id) return; // Reattachment may repeat the start notification.
    if (deferred_ && deferred_->turn != id) cancelDeferredInput();
    cancelHostTools();
    dispatchedTools_.clear();
    interrupting_ = false;
    ++turnRevision_;
    closedItems_.clear();
    pendingAnswers_.clear();
    outcome_ = Status::Idle;
    fresh_ = false;
    turn_ = id;
    turnStarted_ = started > 0 ? started : QDateTime::currentMSecsSinceEpoch();
    itemOrder_.clear();
    publish(MaiConversationActivity{bytes(id), true, started});
    notice_.clear();
    changed();
}
void HostCodexSource::settings(const QJsonObject& v) {
    const auto thread = v["thread"].toObject();
    // Only use the explicit name, never a first-message preview or a different thread.
    if (thread["id"] == thread_ && thread.contains("name")) threadName_ = value(thread, "name");
    // Only display the names of instruction files the host actually loaded.
    // Do not probe the filesystem or reveal parent directories.
    if (v.contains("instructionSources") || thread["id"] == thread_) {
        QStringList files;
        for (const auto& source : v["instructionSources"].toArray()) {
            const auto file = source.toString().replace('\\', '/').section('/', -1);
            if ((file == "AGENTS.md" || file == "AGENTS.override.md") && !files.contains(file)) files << file;
        }
        instructions_ = files.join(", ");
    }
    if (v.contains("reasoningSummary") || v.contains("model")) summaries_ = v["reasoningSummary"].toString();
    provider_ = v["modelProvider"].toString(thread["modelProvider"].toString(provider_));
    const auto cwd = v["cwd"].toString(thread["cwd"].toString());
    if (!cwd.isEmpty()) workspace_ = cwd;
    const auto mode = v["collaborationMode"].toObject()["mode"].toString();
    if (!mode.isEmpty()) collaborationMode_ = mode;
    if (v["model"].isString()) model_ = value(v, "model");
    if (v["reasoningEffort"].isString()) effort_ = value(v, "reasoningEffort");
    if (v["effort"].isString()) effort_ = value(v, "effort");
    const auto approval = value(v, "approvalPolicy");
    const auto sandbox = (v.contains("sandboxPolicy") ? v["sandboxPolicy"] : v["sandbox"]).toObject();
    const auto type = value(sandbox, "type");
    policy_.reset();
    // Never turn an unknown or constrained profile into a Full Access checkmark.
    if (type == "dangerFullAccess" && approval == "never") policy_ = Policy::FullAccess;
    if (type == "readOnly" && approval == "untrusted") policy_ = Policy::Ask;
    if ((type == "readOnly" || type == "workspaceWrite") && approval == "on-request")
        policy_ = Policy::Assisted;
}

void HostCodexSource::publishSettings() {
    publish(capabilities());
    publishModels();
    if (resumed_) publish(MaiConversationPermissionState{{}, policy_});
    if (usage_) publish(*usage_);
}

// All three transmitted fields and the execution phase form one revision.
std::string HostCodexSource::Shell::revision() const {
    QCryptographicHash hash(QCryptographicHash::Sha256);
    hash.addData(QByteArray::number(int(state)));
    for (const auto* field : {&command, &directory, &output}) {
        hash.addData(":" + QByteArray::number(field->size()) + ":");
        hash.addData(*field);
    }
    return hash.result().toHex().toStdString();
}

// Shared history may be read before the local user selects this thread.
// Cache command records without resuming or changing the active turn.
void HostCodexSource::rememberShell(const QJsonObject& item, MaiConversationMessage& message, bool history) {
    if (item["type"] == "dynamicToolCall" && connection_->isHostTool_ &&
        connection_->isHostTool_(thread_, item["tool"].toString())) {
        // Label only the registered tools in this managed account. Do not
        // expose arguments, local paths or the tool's result in the timeline.
        message.parts.front().text = bytes(tr("MaiChat 工具"));
        return;
    }
    const bool patch = item["type"] == "fileChange";
    if (!patch && item["type"] != "commandExecution") return;
    auto& part = message.parts.front();
    const auto key = text(message.id);
    const auto* prior = shells_.object(key);
    if (prior && history && (prior->state != MaiConversationToolState::Running ||
                             part.toolState == MaiConversationToolState::Running)) {
        part.detailRevision = prior->revision();
        part.toolState = prior->state;
        if (!patch) part.text = bytes(QString::fromUtf8(prior->command).simplified().left(180));
        return;
    }
    auto* data = new Shell;
    data->patch = patch;
    data->command = item["command"].isString() ? value(item,"command").toUtf8() : prior ? prior->command : QByteArray{};
    data->directory = item["cwd"].isString() ? value(item,"cwd").toUtf8() : prior ? prior->directory : QByteArray{};
    data->output = value(item,"aggregatedOutput").toUtf8();
    if (data->output.isEmpty() && prior) data->output = prior->output;
    // Keep file paths and hunks out of the room label and read patches only
    // through the same bounded, revision-checked field cache as commands.
    if (patch && (item["changes"].isArray() || item["changes"].isObject()))
        data->command = QJsonDocument::fromVariant(item["changes"].toVariant()).toJson(QJsonDocument::Compact);
    if (!patch && part.text.empty()) part.text = bytes(QString::fromUtf8(data->command).simplified().left(180));
    data->state = part.toolState;
    // Bound each display field independently and never cut a UTF-8 scalar.
    for (auto* field : {&data->command, &data->directory, &data->output}) {
        if (field->size() <= 256 * 1024) continue;
        int n = 256 * 1024 - 64;
        while ((field->at(n) & 0xc0) == 0x80) --n;
        field->truncate(n);
        field->append(tr("\n…（内容过长，已截断）").toUtf8());
    }
    const int cost = int(data->command.size() + data->directory.size() + data->output.size()) + 256;
    part.detailRevision = data->revision();
    shells_.insert(key, data, cost);
}

void HostCodexSource::readShell(const std::string& request, const MaiConversationToolRead& read) {
    const auto* data = shells_.object(text(read.messageId));
    using Field = MaiConversationToolField;
    if (!data || read.turnId.empty() || read.partId.empty() || read.messageId != read.turnId + "/" + read.partId)
        return publish(MaiConversationFailure{request, "tool_unavailable", bytes(tr("此命令的详情不可用"))});
    QByteArray content;
    if (read.field == Field::Input) {
        content = read.structuredInput && !data->patch
            ? QJsonDocument(QJsonObject{{"cmd", QString::fromUtf8(data->command)},
                                        {"workdir", QString::fromUtf8(data->directory)}}).toJson(QJsonDocument::Compact)
            : data->command;
    } else if (read.field == Field::WorkingDirectory) content = data->directory;
    else if (read.field == Field::Output) content = data->output;
    // Codex aggregates stderr into output. Do not manufacture a separate error.
    bool ok = true;
    const auto offset = read.cursor.empty() ? 0 : text(read.cursor).toInt(&ok);
    if (!ok || offset < 0 || offset > content.size() ||
        (offset < content.size() && (content.at(offset) & 0xc0) == 0x80))
        return publish(MaiConversationFailure{request, "invalid_cursor", {}});
    auto end = qMin(int(content.size()), offset + int(std::clamp(read.maxBytes, 1u, 65536u)));
    while (end < content.size() && (content.at(end) & 0xc0) == 0x80) --end;
    const bool more = end < content.size();
    if (more && offset == end) return publish(MaiConversationFailure{request, "invalid_cursor", {}});
    MaiConversationToolPage page{request, read.messageId, read.partId, read.field,
        content.mid(offset,end-offset).toStdString(),more ? std::to_string(end) : std::string{},more};
    page.totalBytes = content.size();
    if (read.structuredInput) page.revision = data->revision();
    publish(std::move(page));
}

void HostCodexSource::history(const MaiConversationCommand& command, const MaiConversationHistoryRead& read) {
    // Codex materializes the turn store on first input. Querying an empty
    // new thread before then produces a missing-history error.
    if (fresh_ && read.cursor.empty()) return publish(MaiConversationHistoryResult{command.requestId, {}, {}, false});
    QJsonObject params{{"threadId", thread_}, {"limit", 20}, {"itemsView", "full"}, {"sortDirection", "desc"}};
    if (!read.cursor.empty()) params.insert("cursor", text(read.cursor));
    rpc("thread/turns/list", params,
        [this, request = command.requestId, first = read.cursor.empty(), revision = turnRevision_](const QJsonObject& r,
                                                                                                   bool ok) {
            if (!ok) return failure(request, tr("读取历史失败，请确认 Codex 支持会话分页"));
            MaiConversationHistoryResult page;
            page.requestId = request;
            page.nextCursor = bytes(value(r, "nextCursor"));
            page.hasMore = !page.nextCursor.empty();
            const auto turns = r["data"].toArray();
            for (auto it = turns.constEnd(); it != turns.constBegin();) {
                const auto t = (*--it).toObject();
                const auto turn = value(t, "id");
                const auto start = t["startedAt"].toInteger() * 1000;
                const bool running = t["status"] == "inProgress";
                // A slow snapshot must not restart an already completed turn.
                if (first && running && turn_.isEmpty() && revision == turnRevision_) updateTurn(turn, start);
                const auto end = t["completedAt"].toInteger() * 1000;
                QHash<QString, int> order;
                for (auto item : t["items"].toArray()) {
                    const auto itemId = value(item.toObject(), "id");
                    if (itemId.isEmpty()) continue;
                    if (order.contains(itemId)) continue;
                    const auto offset = int(order.size());
                    order.insert(itemId, offset);
                    if (running && turn_ == turn && !itemOrder_.contains(itemId)) itemOrder_.insert(itemId, offset);
                    auto object = item.toObject();
                    const bool assistant = object["type"] == "agentMessage";
                    // A later item in the ordered snapshot closes earlier commentary.
                    if (assistant && !committedText(object, t["status"] == "completed",
                            offset + 1 < t["items"].toArray().size() ||
                            (turn_ == turn && closedItems_.contains(itemId)))) continue;
                    // An interrupted history page is not proof of search completion.
                    if (object["type"] == "webSearch" && !object.contains("status") && !running &&
                        t["status"] != "completed")
                        object.insert("status", "unknown");
                    auto m = project(object, turn, start + offset, assistant || !running, end);
                    if (m) {
                        rememberShell(item.toObject(), *m, true);
                        page.messages.push_back(std::move(*m));
                    }
                }
            }
            publish(std::move(page));
        });
}

void HostCodexSource::dispatch(MaiConversationCommand cmd) {
    const auto& incoming = cmd.scope.identity;
    if (!connection_ || !handler_ || cmd.scope.generation != scope_.generation ||
        incoming.backendId != scope_.identity.backendId || incoming.accountId != scope_.identity.accountId ||
        incoming.conversationId != scope_.identity.conversationId)
        return;
    const auto request = cmd.requestId;
    if (deleting_) return failure(request, tr("此对话正在删除"));
    if (clearing_) return failure(request, tr("正在清空上下文，请稍后重试"));
    if (auto* read = std::get_if<MaiConversationHistoryRead>(&cmd.body)) return history(cmd, *read);
    if (auto* read = std::get_if<MaiConversationToolRead>(&cmd.body)) return readShell(request, *read);
    if (!resumed_ && (std::holds_alternative<MaiConversationSend>(cmd.body) ||
                      std::holds_alternative<MaiConversationPermissionSelect>(cmd.body) ||
                      std::holds_alternative<MaiConversationModelSelect>(cmd.body))) {
        if (resuming_) return failure(request, tr("正在打开该会话"));
        resuming_ = true;
        rpc("thread/resume", {{"threadId",thread_},{"excludeTurns",true}},
            [this,request,cmd](const QJsonObject& result, bool ok) {
                resuming_ = false;
                if (!ok || result["thread"].toObject()["id"] != thread_)
                    return failure(request,tr("宿主未能打开会话，请检查占用状态"));
                resumed_ = true;
                settings(result);
                publishSettings();
                if (!turn_.isEmpty()) return failure(request,tr("目标会话正在运行"));
                dispatch(cmd);
            });
        return;
    }
    if (auto* choice = std::get_if<MaiConversationPermissionSelect>(&cmd.body)) {
        if (!resumed_ || busy()) return failure(request, tr("请先等待当前任务完成"));
        const bool full = choice->policy == Policy::FullAccess;
        const auto approval = full ? "never" : choice->policy == Policy::Ask ? "untrusted" : "on-request";
        const QJsonObject sandbox = full ? QJsonObject{{"type","dangerFullAccess"}}
            : QJsonObject{{"type","readOnly"},{"networkAccess",false}};
        policyRequest_ = request;
        requestedPolicy_ = choice->policy;
        // A successful RPC is empty. Confirm the effective policy from the
        // thread-specific notification, not from the user's requested value.
        const auto reject = [this, request] {
            if (policyRequest_ != request) return;
            policyRequest_.clear();
            requestedPolicy_.reset();
            failure(request, tr("宿主未确认权限设置，请检查 Codex 版本或策略限制"));
        };
        rpc("thread/settings/update", {{"threadId", thread_},{"approvalPolicy",approval},
            {"approvalsReviewer","user"},{"sandboxPolicy",sandbox}},
            [reject](const auto&,bool ok) { if (!ok) reject(); });
        QTimer::singleShot(10000,this,reject);
        return;
    }
    if (auto* send = std::get_if<MaiConversationSend>(&cmd.body)) {
        if (!policyRequest_.empty()) return failure(request, tr("正在切换权限"));
        if (deferred_ || !pendingInput_.isEmpty() || (send->text.empty() && send->attachmentIds.empty()) ||
            !send->quotedMessageId.empty())
            return failure(request, tr("当前会话暂时无法发送"));
        // Use the same typed input for start and steer. Never forward a
        // clipboard filename or allow an attachment to select a host file.
        QJsonArray input;
        for (const auto& url : send->attachmentIds) {
            const bool audio = url.rfind("data:audio/mp4;base64,", 0) == 0;
            if (!audio && !inlineImage(url))
                return failure(request, tr("媒体格式无效"));
            input.append(QJsonObject{{"type", audio ? "audio" : "image"}, {"url", text(url)}});
        }
        if (!send->text.empty()) input.append(QJsonObject{{"type", "text"}, {"text", text(send->text)}});
        const bool steer = !turn_.isEmpty();
        if (steer && connection_->attached_ && !createdHere_) {
            // We cannot change a live external server's sampling policy. Hold
            // this exact input until a successful, matching turn completion.
            deferred_ = DeferredInput{turn_, std::move(cmd)};
            return;
        }
        if (!steer) delegated_ = request.rfind("mct-",0) == 0;
        pendingInput_ = text(request);
        notice_.clear();
        changed();
        QJsonObject p{{"threadId", thread_},
                      {"clientUserMessageId", pendingInput_},
                      {"input", input}};
        if (steer)
            p["expectedTurnId"] = turn_;
        else {
            if (!model_.isEmpty()) p["model"] = model_;
            if (!effort_.isEmpty()) p["effort"] = effort_;
        }
        rpc(steer ? "turn/steer" : "turn/start", p, [this, request, steer](const QJsonObject& r, bool ok) {
            if (pendingInput_ != text(request)) return;
            const auto id = steer ? value(r, "turnId") : value(r["turn"].toObject(), "id");
            if (!ok || id.isEmpty()) {
                pendingInput_.clear();
                outcome_ = Status::SendFailed;
                return failure(request, tr("未收到 Codex 输入确认，请检查宿主机登录和会话状态"));
            }
            publish(MaiConversationInputTurn{request, bytes(id)});
        });
        return;
    }
    if (auto* stop = std::get_if<MaiConversationInterrupt>(&cmd.body)) {
        if (turn_.isEmpty() || (!stop->turnId.empty() && text(stop->turnId) != turn_))
            return failure(request, tr("当前任务已变化"));
        cancelDeferredInput();
        interrupting_ = true;
        cancelHostTools();
        rpc("turn/interrupt", {{"threadId", thread_}, {"turnId", turn_}}, [this, request](auto, bool ok) {
            if (!ok) {
                interrupting_ = false;
                failure(request, tr("无法停止该任务"));
            }
        });
        return;
    }
    if (auto* select = std::get_if<MaiConversationModelSelect>(&cmd.body)) {
        if (!selectModel(select->modelId, select->effort.value_or(""), request))
            return failure(request, tr("所选模型或思考强度不可用"));
        return;
    }
    if (auto* answer = std::get_if<MaiConversationQuestionAnswer>(&cmd.body)) {
        const auto ticket = text(answer->questionId);
        const auto ids = questions_.value(ticket);
        if (ids.empty() || size_t(ids.size()) != answer->answers.size()) return failure(request, tr("问题已过期"));
        QJsonObject answers;
        for (qsizetype i = 0; i < ids.size(); ++i) {
            QJsonArray fields;
            for (const auto& a : answer->answers[i])
                fields.append(text(a));
            answers.insert(ids[i], QJsonObject{{"answers", fields}});
        }
        if (!connection_->transport_.send(
                {{"id", approvals_.value(ticket)}, {"result", QJsonObject{{"answers", answers}}}}))
            return failure(request, tr("回答发送失败"));
        approvals_.remove(ticket);
        questions_.remove(ticket);
        changed();
        publish(MaiConversationQuestionRemoved{answer->questionId});
        return;
    }
    if (auto* answer = std::get_if<MaiConversationPermissionDecision>(&cmd.body)) {
        const auto ticket = text(answer->permissionId);
        if (questions_.contains(ticket) || !approvals_.contains(ticket) ||
            (answer->choiceKey != "accept" && answer->choiceKey != "decline"))
            return failure(request, tr("审批已过期"));
        if (auto decision = toolDecisions_.take(ticket)) {
            approvals_.remove(ticket);
            publish(MaiConversationApprovalRemoved{answer->permissionId});
            changed();
            decision(answer->choiceKey == "accept");
            return;
        }
        if (!connection_->transport_.send(
                {{"id", approvals_[ticket]}, {"result", QJsonObject{{"decision", text(answer->choiceKey)}}}}))
            return failure(request, tr("审批发送失败"));
        approvals_.remove(ticket);
        changed();
        publish(MaiConversationApprovalRemoved{answer->permissionId});
        return;
    }
    failure(request, tr("宿主机不支持此操作"));
}

void HostCodexSource::approval(const QJsonObject& msg) {
    const auto p = msg["params"].toObject();
    const auto method = value(msg, "method");
    if (method == "item/tool/call") {
        // Only a live server request on the bound turn may run business code.
        // Transcript items, including replayed dynamicToolCall rows, are inert.
        if (handler_ && !connection_->attached_ && connection_->toolCall_ && !interrupting_ &&
            !turn_.isEmpty() && value(p,"threadId") == thread_ && value(p,"turnId") == turn_)
            return connection_->toolCall_(this, msg);
        connection_->transport_.send({{"id", msg["id"]},
            {"error", QJsonObject{{"code",-32600},{"message","No active MaiChat tool host"}}}});
        return;
    }
    const bool command = method == "item/commandExecution/requestApproval";
    const bool file = method == "item/fileChange/requestApproval";
    const auto fields = p["questions"].toArray();
    const bool ask = method == "item/tool/requestUserInput" && !fields.empty() && fields.size() <= 32;
    // Only live server requests on this exact turn can grant a single
    // operation. Unsupported requests get a terminal error, never consent.
    if (!handler_ || (!command && !file && !ask) || thread_.isEmpty() || value(p, "threadId") != thread_ ||
        turn_.isEmpty() || value(p, "turnId") != turn_ || approvals_.size() >= 32) {
        connection_->transport_.send(
            {{"id", msg["id"]}, {"error", QJsonObject{{"code", -32601}, {"message", "Unsupported host request"}}}});
        if (thread_ == value(p, "threadId")) {
            notice_ = tr("当前请求类型暂不支持，请在宿主机检查");
            changed();
        }
        return;
    }
    const auto ticket = uuid();
    approvals_.insert(ticket, msg["id"]);
    if (ask) {
        MaiConversationQuestion q;
        q.questionId = bytes(ticket);
        q.turnId = bytes(turn_);
        q.partId = bytes(value(p, "itemId"));
        q.messageId = q.turnId + "/" + q.partId;
        for (auto f : fields) {
            const auto field = f.toObject();
            MaiConversationQuestionField input;
            input.id = bytes(value(field, "id"));
            input.header = bytes(value(field, "header"));
            input.prompt = bytes(value(field, "question"));
            input.allowOther = field["isOther"].toBool();
            input.secret = field["isSecret"].toBool();
            for (auto option : field["options"].toArray()) {
                auto o = option.toObject();
                input.options.push_back({bytes(value(o, "label")), bytes(value(o, "description"))});
            }
            questions_[ticket].push_back(text(input.id));
            q.fields.push_back(std::move(input));
        }
        changed();
        publish(std::move(q));
        return;
    }
    MaiConversationApproval a;
    a.permissionId = bytes(ticket);
    a.turnId = bytes(turn_);
    a.partId = bytes(value(p, "itemId"));
    a.messageId = bytes(turn_ + "/") + a.partId;
    a.title = bytes(command ? tr("执行命令") : tr("修改文件"));
    a.summary = bytes(value(p, "cwd") + "\n" + value(p, "command") + "\n" + value(p, "reason"));
    a.choices = {{"accept", bytes(tr("允许一次")), MaiConversationPermissionChoiceKind::Approve},
                 {"decline", bytes(tr("拒绝")), MaiConversationPermissionChoiceKind::Reject}};
    changed();
    publish(std::move(a));
}

void HostCodexSource::applyThreadName(const QString& title) {
    // The CLI can notify before or after acknowledging thread/name/set.
    if (threadName_ == title && !needsTitle_) return;
    threadName_ = title;
    if (title.isEmpty()) return;
    needsTitle_ = false;
    emit connection_->titleChanged(thread_, title);
}

void HostCodexSource::receive(const QJsonObject& msg) {
    const auto p = msg["params"].toObject();
    if (value(p, "threadId") != thread_ || thread_.isEmpty()) return;
    const auto method = value(msg, "method");
    if (method == "thread/tokenUsage/updated") {
        const auto usage = p["tokenUsage"].toObject();
        const auto last = usage["last"].toObject();
        MaiConversationUsage data;
        data.total = last["totalTokens"].toInteger(-1);
        if (data.total < 0) return;
        data.window = usage["modelContextWindow"].toInteger();
        data.input = last["inputTokens"].toInteger(-1);
        data.cached = last["cachedInputTokens"].toInteger(-1);
        data.output = last["outputTokens"].toInteger(-1);
        data.reasoning = last["reasoningOutputTokens"].toInteger(-1);
        data.cumulative = usage["total"].toObject()["totalTokens"].toInteger(-1);
        if (connection_->formatUsage) connection_->formatUsage(data);
        usage_ = data;
        return publish(data);
    }
    if (!handler_) return;
    if (method == "thread/settings/updated") {
        const auto effective = p["threadSettings"].toObject();
        if (effective.contains("collaborationMode"))
            collaborationMode_ = effective["collaborationMode"].toObject()["mode"].toString(collaborationMode_);
        if (!effective.contains("approvalPolicy")) return;
        settings(effective);
        const auto request = std::exchange(policyRequest_, {});
        if (requestedPolicy_ && policy_ != requestedPolicy_)
            failure(request,tr("宿主策略与请求的权限不同"));
        requestedPolicy_.reset();
        publish(MaiConversationPermissionState{request,policy_});
        return;
    }
    if (method == "item/commandExecution/outputDelta" && !turn_.isEmpty() && p["turnId"] == turn_) {
        const auto key = turn_ + "/" + value(p, "itemId");
        if (const auto* prior = shells_.object(key); prior && prior->state == MaiConversationToolState::Running && prior->output.size() < 256 * 1024) {
            // Take ownership before appending so repeated deltas do not
            // copy the entire output buffer. Account for the new cache cost.
            auto* next = shells_.take(key);
            auto chunk = value(p,"delta").toUtf8();
            int budget = 256 * 1024 - int(next->output.size());
            if (chunk.size() > budget) {
                while (budget > 0 && (chunk.at(budget) & 0xc0) == 0x80) --budget;
                chunk.truncate(budget);
                chunk.append(tr("\n…（内容过长，已截断）").toUtf8());
            }
            next->output += chunk;
            shells_.insert(key, next, int(next->command.size()+next->directory.size()+next->output.size())+256);
        }
        return;
    }
    const auto t = p["turn"].toObject();
    if (method == "turn/started" && !value(t, "id").isEmpty()) {
        updateTurn(value(t, "id"), t["startedAt"].toInteger() * 1000);
    } else if (method == "turn/completed" && !turn_.isEmpty() && t["id"] == turn_) {
        ++turnRevision_;
        cancelHostTools();
        const auto finished = std::exchange(turn_, {});
        auto order = std::exchange(itemOrder_, {});
        auto closed = std::exchange(closedItems_, {});
        const auto pending = std::exchange(pendingAnswers_, {});
        const auto items = t["items"].toArray();
        QHash<QString,int> positions;
        for (const auto& entry : items) {
            const auto id = value(entry.toObject(), "id");
            if (id.isEmpty() || positions.contains(id)) continue;
            positions.insert(id, int(positions.size()));
            if (!order.contains(id)) order.insert(id, int(order.size()));
        }
        // Only a complete snapshot can supersede observed live ordering.
        if (positions.size() == order.size()) order = positions;
        // A host may provide only the final snapshot. Fill missing items in
        // transcript order, without replaying live completions or a user input.
        std::vector<MaiConversationMessage> missing;
        const auto ended = QDateTime::currentMSecsSinceEpoch();
        for (const auto& entry : items) {
            auto item = entry.toObject();
            const auto id = value(item, "id");
            if (id.isEmpty()) continue;
            if (!order.contains(id)) order.insert(id, int(order.size()));
            if (closed.contains(id) || item["type"] == "userMessage") continue;
            if (item["type"] == "agentMessage" && !committedText(item, t["status"] == "completed",
                    positions.value(id)+1 < positions.size())) continue;
            if (item["type"] == "webSearch" && !item.contains("status") && t["status"] != "completed")
                item["status"] = "unknown";
            if (auto row = project(item, finished, turnStarted_ + order.value(id), true, ended)) {
                closed.insert(id);
                rememberShell(item, *row, false);
                missing.push_back(std::move(*row));
            }
        }
        if (t["status"] == "completed") {
            for (auto it=pending.cbegin();it!=pending.cend();++it) {
                if (positions.contains(it.key()) || closed.contains(it.key())) continue;
                auto row=project({{"type","agentMessage"},{"id",it.key()},{"text",it.value()}},
                                 finished,turnStarted_+order.value(it.key()),true,ended);
                if (row) missing.push_back(std::move(*row));
            }
        }
        std::stable_sort(missing.begin(),missing.end(),[](const auto& a,const auto& b){
            return a.createdMillis<b.createdMillis;
        });
        for (const auto& key : approvals_.keys()) {
            if (questions_.remove(key))
                publish(MaiConversationQuestionRemoved{bytes(key)});
            else
                publish(MaiConversationApprovalRemoved{bytes(key)});
        }
        approvals_.clear();
        if (!pendingInput_.isEmpty())
            failure(bytes(std::exchange(pendingInput_, {})), tr("未收到输入回执，已保留草稿"));
        // Preserve the last boundary before the idle event clears the turn.
        for (auto& row : missing) publish(std::move(row));
        publish(MaiConversationActivity{bytes(finished), false});
        const auto state = t["status"] == "completed"     ? MaiConversationTurnState::Completed
                           : t["status"] == "interrupted" ? MaiConversationTurnState::Canceled
                                                          : MaiConversationTurnState::Failed;
        publish(MaiConversationTurnOutcome{bytes(finished), state,
                                           state == MaiConversationTurnState::Failed ? "model_request_failed" : ""});
        outcome_ = state == MaiConversationTurnState::Completed ? Status::Completed
                   : state == MaiConversationTurnState::Canceled ? Status::Stopped : Status::Failed;
        changed();
        if (deferred_) {
            if (state == MaiConversationTurnState::Completed && deferred_->turn == finished && turn_.isEmpty()) {
                auto input = std::exchange(deferred_, std::nullopt);
                dispatch(std::move(input->command));
            } else {
                cancelDeferredInput();
            }
        }
        // Do not reset the foreground catalog or its pagination when a
        // background turn ends. Name changes arrive on this same subscription.
    } else if (method == "thread/name/updated") {
        applyThreadName(value(p, "threadName").simplified().left(120));
    } else if (method == "serverRequest/resolved") {
        if (!p["requestId"].isUndefined() && !p["requestId"].isNull()) cancelHostTools(p["requestId"]);
        const auto ticket = approvals_.key(p["requestId"]);
        if (!ticket.isEmpty()) {
            approvals_.remove(ticket);
            if (questions_.remove(ticket))
                publish(MaiConversationQuestionRemoved{bytes(ticket)});
            else
                publish(MaiConversationApprovalRemoved{bytes(ticket)});
            changed();
        }
    } else if (method == "item/started" || method == "item/completed") {
        const auto item = p["item"].toObject();
        const auto turn = value(p, "turnId");
        if (!turn_.isEmpty() && turn != turn_) return;
        // Reserve the item position on start; only a complete public text
        // item creates a row. Raw token deltas never enter a second bubble.
        const auto itemId = value(item, "id");
        if (itemId.isEmpty() || turn.isEmpty()) return;
        if (item["type"] == "agentMessage" && turn != turn_) return;
        if (!itemOrder_.contains(itemId)) itemOrder_.insert(itemId, int(itemOrder_.size()));
        if (closedItems_.contains(itemId)) return;
        if (item["type"] == "agentMessage") {
            if (method != "item/completed") return;
            if (!isStepText(item)) {
                if (committedText(item, true, true)) pendingAnswers_.insert(itemId,value(item,"text"));
                else pendingAnswers_.remove(itemId);
                return;
            }
            if (!committedText(item, false, true)) return;
        }
        const auto now = QDateTime::currentMSecsSinceEpoch();
        auto row = project(item, turn, turnStarted_ ? turnStarted_ + itemOrder_.value(itemId) : now,
                           method == "item/completed", now);
        if (!row) return;
        if (method == "item/completed") closedItems_.insert(itemId);
        rememberShell(item, *row, false);
        if (row->role == MaiConversationRole::User && !pendingInput_.isEmpty() && item["clientId"] == pendingInput_) {
            if (needsTitle_ && !row->parts.empty()) {
                // Give simultaneous new threads distinct labels as soon as
                // their first user items are confirmed by the host.
                const auto preview = text(row->parts.front().text).simplified().left(96);
                if (!preview.isEmpty()) {
                    catalogTitle_ = preview;
                    emit connection_->titleChanged(thread_, preview);
                }
                needsTitle_ = false;
            }
            auto receipt = MaiConversationInputReceipt{bytes(std::exchange(pendingInput_, {})), row->id};
            publish(std::move(*row));
            publish(std::move(receipt));
            return;
        }
        publish(std::move(*row));
    }
}

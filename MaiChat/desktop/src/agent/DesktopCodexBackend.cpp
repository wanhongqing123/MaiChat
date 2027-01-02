#include "agent/DesktopTextCapsule.h"
#include "agent/DesktopCodexBackend.h"
#include "agent/AgentContextUsagePresentation.h"
#include "ui/CodexStatus.h"
#include "MaiCloudModelCatalog.h"
#include "agent/DesktopCodexConversationSource.h"
#include "agent/DesktopCodexSyncHost.h"
#include <QFutureWatcher>
#include <QDir>
#include <QDateTime>
#include <QJsonArray>
#include <QJsonDocument>
#include <QUuid>
#include <QtConcurrent>
#include <QTimer>
#include "MaiThread.h"
#include "MaiSession.h"
#include "MaiCodexConversationProjection.h"

namespace {
constexpr auto kConnectorCreate = "maichat_codex_connector_create";
// Codex's DynamicToolFunctionSpec keeps types, enums and oneOf but its
// Responses schema omits numeric and length bounds. Keep these constraints
// visible to the model without changing the shared spec or host validation.
QJsonObject dynamicInputSchema(QJsonObject schema) {
    QStringList limits;
    for (const auto* key : {"minimum", "maximum", "minLength", "maxLength"}) {
        const auto value = schema.value(key);
        if (value.isDouble()) limits.append(QString::fromLatin1(key) + "=" + QString::number(value.toDouble(), 'g', 16));
    }
    if (!limits.isEmpty()) {
        auto description = schema.value("description").toString();
        if (!description.isEmpty()) description += " ";
        schema.insert("description", description + limits.join(", "));
    }
    auto properties = schema.value("properties").toObject();
    for (auto it = properties.begin(); it != properties.end(); ++it)
        if (it.value().isObject()) it.value() = dynamicInputSchema(it.value().toObject());
    if (!properties.isEmpty()) schema.insert("properties", properties);
    auto variants = schema.value("oneOf").toArray();
    for (int i = 0; i < variants.size(); ++i)
        if (variants.at(i).isObject()) variants[i] = dynamicInputSchema(variants.at(i).toObject());
    if (!variants.isEmpty()) schema.insert("oneOf", variants);
    return schema;
}

QString requestId() {
    return QUuid::createUuid().toString(QUuid::WithoutBraces);
}
}  // namespace
DesktopCodexBackend::DesktopCodexBackend(Configuration configuration, QObject* parent)
    : QObject(parent), configuration_(std::move(configuration)) {}
DesktopCodexBackend::~DesktopCodexBackend() {
    cancelHostTools();
}
bool DesktopCodexBackend::isReady() const {
    return ready_ && !failed_;
}
bool DesktopCodexBackend::hasFailed() const {
    return failed_;
}
bool DesktopCodexBackend::canRetryStart() const {
    return failed_ && !everReady_;
}
QString DesktopCodexBackend::account() const {
    return configuration_.account;
}
QString DesktopCodexBackend::configuredModel() const {
    return configuration_.options.value("model").toObject().value("id").toString();
}
const std::vector<MaiConversationSessionInfo>& DesktopCodexBackend::sessions() const {
    return sessions_;
}
void DesktopCodexBackend::fail(const QString& code) {
    if (failed_) return;
    qWarning("[codex] backend unavailable code=%s queued=%zu bytes=%zu",
             qPrintable(code), pending_.size(), pendingBytes_);
    cancelHostTools();
    failed_ = true;
    ready_ = false;
    pending_.clear();
    pendingBytes_ = 0;
    QPointer<DesktopCodexBackend> guard(this);
    emit readyChanged(false);
    if (guard) emit failed(code);
}
void DesktopCodexBackend::start() {
    if (loading_ || runtime_ || failed_) return;
    if ((!configuration_.credentials && configuration_.credentialRoutes.empty()) || configuration_.account.isEmpty()) {
        fail(QStringLiteral("codex_host_account_unavailable"));
        return;
    }
    if (configuration_.sharedTools) {
        if (!configuration_.hostToolsOwnerValid || !configuration_.hostToolsOwnerValid()) {
            fail(QStringLiteral("codex_host_tool_owner_unavailable"));
            return;
        }
        QJsonArray definitions;
        auto functions = configuration_.sharedTools->codexSpecs();
        appendSessionTools(functions);
        if (configuration_.createConnector) {
            functions.push_back({{kConnectorCreate,
                "Codex connector tool. Only when the user asks, create an empty official Codex conversation "
                "on this computer, in an existing absolute workspace_path. Resolve a project name locally first "
                "and ask if ambiguous. Never guess or fall back to a default directory. The workspace is fixed "
                "at creation. Return the connector room ID; do not send a prompt or switch this Agent session.",
                R"({"type":"object","properties":{"workspace_path":{"type":"string","minLength":1,"maxLength":4096}},"required":["workspace_path"],"additionalProperties":false})",
                {}}, false});
        }
        for (const auto& spec : functions) {
            const auto schema = QJsonDocument::fromJson(QByteArray::fromStdString(spec.tool.parametersJson));
            if (!schema.isObject()) {
                fail(QStringLiteral("codex_host_tool_schema_invalid"));
                return;
            }
            definitions.append(QJsonObject{{"name", QString::fromStdString(spec.tool.name)},
                                           {"description", QString::fromStdString(spec.tool.description)},
                                           {"input_schema", dynamicInputSchema(schema.object())},
                                           {"requires_approval", spec.requiresApproval}});
        }
        configuration_.options.insert("host_tools", definitions);
    }
    loading_ = true;
    auto* watcher = new QFutureWatcher<std::pair<std::shared_ptr<DesktopCodexModule>, QString>>(this);
    connect(watcher, &QFutureWatcherBase::finished, this, [this, watcher] {
        auto loaded = watcher->result();
        watcher->deleteLater();
        loading_ = false;
        if (failed_) return;
        if (!loaded.first) {
            fail(loaded.second);
            return;
        }
        if (configuration_.sharedTools && !(loaded.first->capabilities() & 256)) {
            fail(QStringLiteral("codex_host_tools_not_supported"));
            return;
        }
        runtime_ = std::make_unique<DesktopCodexRuntime>(std::move(loaded.first));
        connect(runtime_.get(), &DesktopCodexRuntime::aboutToInterrupt, this, &DesktopCodexBackend::cancelHostTools);
        connect(runtime_.get(), &DesktopCodexRuntime::conversationFrame, this, &DesktopCodexBackend::enqueue);
        connect(runtime_.get(), &DesktopCodexRuntime::errorCode, this, &DesktopCodexBackend::fail);
        // The timeline follows turn activity and completed messages, as IM
        // does. Avoid serializing and reparsing a Markdown table per token.
        configuration_.options.insert("completed_agent_messages_only", true);
        const bool started = configuration_.credentialRoutes.empty()
                                 ? runtime_->start(configuration_.options, configuration_.credentials)
                                 : runtime_->startRouted(configuration_.options, configuration_.credentialRoutes);
        if (!started) fail(QStringLiteral("codex_start_not_queued"));
    });
    const auto path = configuration_.libraryPath;
    const auto storage = configuration_.options.value("storage_directory").toString();
    const auto workspace = configuration_.options.value("workspace").toString();
    watcher->setFuture(QtConcurrent::run([path, storage, workspace] {
        if (!QDir::isAbsolutePath(storage) || !QDir::isAbsolutePath(workspace) || !QDir().mkpath(storage) ||
            !QDir().mkpath(workspace))
            return std::make_pair(std::shared_ptr<DesktopCodexModule>{}, QStringLiteral("codex_storage_unavailable"));
        QString error;
        auto module = DesktopCodexModule::load(path, &error);
        return std::make_pair(std::move(module), std::move(error));
    }));
}
bool DesktopCodexBackend::manageSession(const QString& thread, const QString& action, const QString& title) {
    if (!isReady() || !managementRequest_.isEmpty() || thread.isEmpty() ||
        (action != "delete" && action != "rename" && action != "clear") || (action == "rename" && title.trimmed().isEmpty()))
        return false;
    if (std::none_of(sessions_.begin(), sessions_.end(), [&](const auto& item) {
            return item.id == thread.toStdString();
        })) return false;
    // Clear is restricted to an already open, explicitly confirmed thread.
    if (action == "clear") {
        if (openingSession()) return false;
        managementRequest_ = requestId();
        managementThread_ = thread;
        managementAction_ = action;
        if (runtime_->dispatch({{"command","manage_session"},{"request_id",managementRequest_},
                                {"thread_id",thread},{"action",action}})) return true;
        managementRequest_.clear();
        return false;
    }
    // A cold row must acquire its original writer, without selecting it in the UI.
    managementRequest_ = requestId();
    managementThread_ = thread;
    managementAction_ = action;
    managementTitle_ = title;
    if (runtime_->dispatch({{"command","resume"},{"request_id",managementRequest_},{"thread_id",thread}}))
        return true;
    managementRequest_.clear();
    return false;
}

bool DesktopCodexBackend::dispatchSessionAction() {
    managementRequest_ = requestId();
    QJsonObject command{{"command", "manage_session"}, {"request_id", managementRequest_},
                        {"thread_id", managementThread_}, {"action", managementAction_}};
    if (managementAction_ == "rename") command.insert("value", managementTitle_);
    if (runtime_->dispatch(command)) return true;
    managementRequest_.clear();
    return false;
}

QString DesktopCodexBackend::workspaceFor(const QString& thread) const {
    return workspaces_.value(thread, configuration_.options.value("workspace").toString());
}
// Only typed Core operations are allowed here. A command is never sent
// as a user prompt, including when its target has gone away.
void DesktopCodexBackend::runSessionCommand(const QString& thread, const QString& name,
                                             const QString& argument, CommandReply reply) {
    if (!isReady() || thread.isEmpty() || controls_.size() >= 8 ||
        !configuration_.hostToolsOwnerValid || !configuration_.hostToolsOwnerValid())
        return reply({{"error",tr("会话暂不可用")}});
    // The header reads and changes the same session_control state as the CLI.
    if (name == "mode") {
        if (!argument.isEmpty() && argument != "plan" && argument != "default")
            return reply({{"error",tr("未知工作模式")}});
        const auto action = argument.isEmpty() ? "status" : argument == "plan" ? "plan" : "build";
        return runSessionCommand(thread, action, {}, [reply](QJsonObject result) {
            result.remove("text");
            reply(result);
        });
    }
    // Only an explicit goal control may carry user text. Core stores it in the selected thread.
    if (name == "goal" && (argument.toUtf8().size() > 700 || argument.contains(QChar::Null)))
        return reply({{"error",tr("目标最多 700 个 UTF-8 字节")}});
    if (name != "goal" && (!argument.isEmpty() || (name != "status" && name != "plan" && name != "build" && name != "compact")))
        return reply({{"error",tr("当前会话不支持该命令或参数")}});
    const auto id = requestId();
    controls_.insert(id, {thread, name, std::move(reply)});
    QJsonObject operation{{"command","session_control"},{"request_id",id},{"thread_id",thread},{"action",name}};
    if (name == "goal") operation.insert("argument",argument);
    if (!runtime_->dispatch(operation))
        return controls_.take(id).reply({{"error",tr("未能提交会话命令")}});
    QTimer::singleShot(25000, this, [this,id] {
        if (auto control = controls_.take(id); control.reply)
            control.reply({{"error",tr("命令结果未确认，请检查会话状态")}});
    });
}

bool DesktopCodexBackend::createSession(const QString& model, const QString& workspace) {
    if (!isReady() || !pendingSessionRequest_.isEmpty()) return false;
    pendingSessionRequest_ = requestId();
    QJsonObject request{{"command", "start"}, {"request_id", pendingSessionRequest_}};
    if (!model.isEmpty()) request.insert("model_route", model);
    if (!workspace.isEmpty()) request.insert("workspace", workspace);
    if (runtime_->dispatch(request)) return true;
    pendingSessionRequest_.clear();
    return false;
}
bool DesktopCodexBackend::resumeSession(const QString& thread) {
    if (!isReady() || thread.isEmpty() || !pendingSessionRequest_.isEmpty()) {
        qWarning("[codex] resume rejected ready=%d failed=%d pending=%d", isReady(), failed_, openingSession());
        return false;
    }
    pendingSessionRequest_ = requestId();
    if (runtime_->dispatch({{"command", "resume"}, {"request_id", pendingSessionRequest_}, {"thread_id", thread}}))
        return true;
    pendingSessionRequest_.clear();
    return false;
}
void DesktopCodexBackend::refreshCatalog() {
    if (!isReady()) return;
    if (!catalogRequest_.isEmpty()) {
        catalogDirty_ = true;
        return;
    }
    catalogDirty_ = false;
    appendCatalog_ = false;
    catalogCursor_.clear();
    catalogRequest_ = requestId();
    if (!runtime_->dispatch({{"command", "catalog"}, {"request_id", catalogRequest_}, {"cursor", QJsonValue::Null}})) {
        catalogRequest_.clear();
        emit failed(QStringLiteral("codex_catalog_not_queued"));
    }
}
bool DesktopCodexBackend::hasMoreSessions() const {
    return !catalogCursor_.isEmpty();
}
void DesktopCodexBackend::loadMoreSessions() {
    if (!isReady() || !catalogRequest_.isEmpty() || catalogCursor_.isEmpty()) return;
    appendCatalog_ = true;
    catalogRequest_ = requestId();
    if (!runtime_->dispatch({{"command", "catalog"}, {"request_id", catalogRequest_}, {"cursor", catalogCursor_}})) {
        catalogRequest_.clear();
        emit failed(QStringLiteral("codex_catalog_not_queued"));
    }
}
std::shared_ptr<MaiConversationSource> DesktopCodexBackend::source(const QString& thread) {
    if (!isReady() || thread.isEmpty()) return {};
    auto result = std::make_shared<DesktopCodexConversationSource>(
        *runtime_, configuration_.account.toStdString(), thread.toStdString());
    result->setImageWorkspace([owner = QPointer(this), thread] {
        return owner && owner->isReady() ? owner->workspaceFor(thread) : QString();
    });
    // Capture the thread that owns this source, never the current sidebar
    // selection. The scheduler may finish opening after the first view.
    result->setTaskRequest([owner = QPointer(this), thread](const QJsonObject& request,
                                                          AgentSessionTaskDialog::Completion done) {
        if (!owner || !owner->taskHost_)
            return done({{"ok", false}, {"error", tr("定时任务暂不可用")}});
        owner->taskHost_->manageSessionTasks(thread, request, std::move(done));
    });
    connect(this, &DesktopCodexBackend::sessionTasksChanged, result.get(),
            [source = result.get(), thread](const QString& changed) {
                if (changed.isEmpty() || changed == thread) source->notifyTasksChanged();
            });
    if (usageByThread_.contains(thread)) result->setLastUsage(usageByThread_.value(thread));
    return result;
}
void DesktopCodexBackend::enqueue(const DesktopCodexFrame& event) {
    if (failed_) return;
    pendingBytes_ += std::size_t(event.size());
    pending_.push_back(event);
    parseNext();
}
void DesktopCodexBackend::parseNext() {
    if (parsing_ || pending_.empty() || failed_) return;
    parsing_ = true;
    auto batch = takeCodexBatch(pending_,pendingBytes_);
    auto* watcher = new QFutureWatcher<std::vector<Metadata>>(this);
    connect(watcher, &QFutureWatcherBase::finished, this, [this, watcher] {
        auto decoded = watcher->future().takeResult();
        watcher->deleteLater();
        QPointer<DesktopCodexBackend> guard(this);
        for (auto& event : decoded) {
            if (failed_) break;
            apply(std::move(event));
            if (!guard) return;
        }
        parsing_ = false;
        parseNext();
    });
    watcher->setFuture(QtConcurrent::run([batch = std::move(batch),
        sync = observingSync_ || bool(configuration_.sharedTools), account = account()] {
        std::vector<Metadata> results;
        results.reserve(batch.size());
        for (const auto& event : batch) results.push_back(decodeMetadata(event,sync,account));
        return results;
    }));
}

DesktopCodexBackend::Metadata DesktopCodexBackend::decodeMetadata(
        const DesktopCodexFrame& event, bool sync, const QString& account) {
    Metadata result;
    const auto value = event.envelope();
    result.kind = value.value("kind").toString();
    result.request = value.value("request_id").toString();
    result.thread = value.value("thread_id").toString();
    if (result.kind == "core_event") {
        const auto msg = value["payload"].toObject()["msg"].toObject();
        result.eventType = msg["type"].toString();
        // A limits-only event has no last_token_usage. Keep the two
        // measurements independent and never forward quota via syncEvent.
        if (result.eventType == "token_count" && !result.thread.isEmpty() &&
            (!msg.contains("thread_id") || msg["thread_id"].toString() == result.thread) &&
            msg["rate_limits"].isObject()) {
            const auto data = msg["rate_limits"].toObject();
            const auto primary = CodexStatus::Window::fromCore(data["primary"].toObject());
            const auto secondary = CodexStatus::Window::fromCore(data["secondary"].toObject());
            if (primary.minutes > 0 || secondary.minutes > 0)
                result.limits = LimitSample{primary, secondary, QDateTime::currentSecsSinceEpoch()};
        }
    }
    // Observe native text even when the thread is not the selected page.
    // A sync subscription is not required for local text recovery.
    const bool forward = (sync || result.eventType == "token_count" || result.kind == "model_configuration") &&
        (result.kind != "history_page" || result.request.startsWith("sync-"));
    const bool archive = result.kind == "history_page" || result.kind == "live_snapshot" ||
        result.eventType == "item_started" || result.eventType == "item_completed";
    if (!result.thread.isEmpty() && (forward || archive)) {
        MaiConversationScope scope{{"codex", account.toStdString(), result.thread.toStdString()}, 1};
        auto projected = event.project(scope);
        if (archive) for (const auto& e : projected) DesktopTextCapsule::record(scope.identity, e.body);
        if (forward) result.events = std::move(projected);
    }
    if (result.kind == "session_deleted")
        DesktopTextCapsule::erase({"codex", account.toStdString(), result.thread.toStdString()});
    if (result.kind == "history_page" && result.request.startsWith("session-tool-"))
        result.page = value.value("payload").toObject();
    if (result.kind == "session_control") result.control = value["payload"].toObject();
    if (result.kind == "session_settings")
        result.workspace = value.value("payload").toObject().value("workspace").toString();
    if (result.kind == "session_started") {
        const auto payload = value.value("payload").toObject();
        result.model = payload.value("model").toString();
        result.workspace = payload.value("cwd").toString();
        result.title = payload.value("thread_name").toString();
    }
    if (result.kind == "error") result.error = value.value("payload").toString();
    if (result.kind == "host_tool_request") result.tool = value.value("payload").toObject();
    if (result.kind == "host_tool_closed") result.toolId = value.value("payload").toString();
    if (result.kind == "catalog") {
        const auto payload = value.value("payload").toObject();
        result.cursor = payload.value("next_cursor").toString();
        const auto rows = payload.value("items").toArray();
        for (const auto& row : rows) {
            const auto entry = row.toObject();
            result.sessions.push_back({entry.value("id").toString().toStdString(),
                                       entry.value("title").toString().toStdString(),
                                       entry.value("model").toString().toStdString(), entry.value("updated_at_ms").toInteger()});
        }
    }
    return result;
}
void DesktopCodexBackend::apply(Metadata value) {
    if (controls_.contains(value.request)) {
        const auto control = controls_.take(value.request);
        if (value.thread != control.thread || value.kind != "session_control" ||
            !configuration_.hostToolsOwnerValid || !configuration_.hostToolsOwnerValid())
            return control.reply({{"error",value.error == "thread_busy" ? tr("请等待当前任务完成") : tr("会话未确认命令")}});
        const auto state = value.control;
        if (control.name == "goal") {
            const auto goal = state["goal"].toObject();
            const auto output = state["cleared"].toBool() ? tr("目标已清除") :
                goal.isEmpty() ? tr("当前没有目标") :
                goal["objective"].toString() + "\n" + goal["status"].toString();
            return control.reply({{"ok",true},{"text",output}});
        }
        const bool plan = state["mode"] == "plan";
        const auto mode = plan ? QStringLiteral("Plan") : QStringLiteral("Build");
        const auto modeId = plan ? QStringLiteral("plan") : QStringLiteral("default");
        if (control.name != "status")
            return control.reply({{"ok",true},{"mode",modeId},{"text",control.name == "compact" ?
                tr("已提交上下文压缩请求") : tr("已切换到 %1").arg(mode)}});
        CodexStatus status;
        status.model = state["model"].toString();
        status.effort = state["effort"].toString();
        if (const auto model = maiCloudModelInfo(status.model.toStdString()))
            status.provider = QString::fromStdString(model->provider);
        status.directory = state["workspace"].toString();
        status.session = control.thread;
        status.mode = state["mode"].toString();
        status.policy = CodexStatus::fromPolicyCode(state["policy"].toString());
        if (state["busy"].toBool()) status.activity = "Running";
        for (const auto& session : sessions_) {
            if (session.id == control.thread.toStdString()) {
                status.threadName = QString::fromStdString(session.title);
                break;
            }
        }
        // Use the same latest-request measurement and display baseline as the connector.
        if (usageByThread_.contains(control.thread)) {
            auto usage = usageByThread_.value(control.thread);
            formatCodexContextUsage(usage);
            status.context = QString::fromStdString(usage.summary);
        }
        // The embedded provider uses MaiChat credentials. Never query a
        // separate CLI account, or estimate its allowance from token counts.
        if (status.provider == "openai") {
            const auto now = QDateTime::currentSecsSinceEpoch();
            if (const auto* sample = limitsByThread_.object(control.thread);
                sample && now >= sample->receivedAt && now - sample->receivedAt < 900) {
                for (const auto& window : {sample->primary, sample->secondary}) {
                    if (window.reset > 0 && window.reset <= now) continue;
                    const auto line = window.line();
                    if (!line.isEmpty()) status.limits << line;
                }
            }
            if (status.limits.isEmpty()) status.limits << tr("当前会话暂无可用的额度数据");
        }
        return control.reply({{"ok",true},{"mode",modeId},{"text",status.markdown()}});
    }
    // Use only the original native settings snapshot, never another thread's directory.
    if (!value.thread.isEmpty() && !value.workspace.isEmpty() && QDir::isAbsolutePath(value.workspace))
        workspaces_.insert(value.thread, value.workspace);
    if (value.limits)
        limitsByThread_.insert(value.thread, new LimitSample(*value.limits));
    // Keep numeric samples while the view is detached. Never replay a measurement
    // as a command or derive window occupancy from the account's cumulative cost.
    for (const auto& event : value.events) {
        if (const auto* usage = std::get_if<MaiConversationUsage>(&event.body)) {
            usageByThread_.insert(value.thread, *usage);
            usageOrder_.removeAll(value.thread);
            usageOrder_.append(value.thread);
            if (usageOrder_.size() > 32) usageByThread_.remove(usageOrder_.takeFirst());
        } else if (const auto* model = std::get_if<MaiConversationModelState>(&event.body)) {
            for (auto& session : liveSessions_) {
                if (session.id != value.thread.toStdString() || session.model == model->modelId) continue;
                session.model = model->modelId;
                limitsByThread_.remove(value.thread);
                usageByThread_.remove(value.thread);
                usageOrder_.removeAll(value.thread);
            }
        }
    }
    // A failed deferred action may cause the UI to close its engine.
    QPointer<DesktopCodexBackend> sessionOwner(this);
    sessionMetadata(value);
    if (!sessionOwner) return;
    if (observingSync_ || configuration_.sessionTools) {
        QPointer<DesktopCodexBackend> guard(this);
        emit syncEvent(value.thread, value.kind, value.request, value.events,
                       value.kind == "error" ? value.error : value.workspace);
        if (!guard) return;
    }
    if (!managementRequest_.isEmpty() && value.request == managementRequest_) {
        managementRequest_.clear();
        if (managementAction_ == "clear" && value.thread == managementThread_ &&
            (value.kind == "session_cleared" || value.error == "clear_failed_after_close")) {
            // Both paths closed the old writer. Reopen without selecting a
            // page, and invalidate only the matching thread on success.
            const bool cleared = value.kind == "session_cleared";
            if (cleared) {
                limitsByThread_.remove(value.thread);
                usageByThread_.remove(value.thread);
                usageOrder_.removeAll(value.thread);
            }
            managementAction_ = cleared ? "reopen_cleared" : "reopen_failed";
            managementRequest_ = requestId();
            if (runtime_->dispatch({{"command","resume"},{"request_id",managementRequest_},
                                    {"thread_id",value.thread}})) return;
            managementRequest_.clear();
            emit sessionActionFailed("reopen_failed");
            return;
        }
        if (managementAction_ == "reopen_cleared" || managementAction_ == "reopen_failed") {
            if (value.kind != "session_started" || value.thread != managementThread_) {
                emit sessionActionFailed("reopen_failed");
                return;
            }
            refreshCatalog();
            if (managementAction_ == "reopen_cleared") emit sessionCleared(value.thread);
            else emit sessionActionFailed("clear_failed");
            return;
        }
        if (value.kind == "session_started" && value.thread == managementThread_ && renameToolId_.isEmpty()) {
            if (dispatchSessionAction()) return;
            emit sessionActionFailed("not_queued");
            return;
        }
        const bool renamed = managementAction_ == "rename" && value.kind == "session_settings" &&
                             value.thread == managementThread_;
        if (renamed) {
            for (auto& row : liveSessions_)
                if (row.id == value.thread.toStdString()) row.title = managementTitle_.toStdString();
            refreshCatalog();
        }
        if (!renameToolId_.isEmpty()) {
            // A canceled invocation cannot receive a later result, even if a
            // subsequent call reuses the same model-generated call ID.
            const auto id = std::exchange(renameToolId_, {});
            const auto found = toolJobs_.find(id);
            if (found == toolJobs_.end() || found->second->thread != managementThread_) return;
            const auto job = found->second;
            job->result.insert("success", renamed);
            if (!renamed) job->result.insert("output", "The current conversation rename was not confirmed.");
            submitHostToolResult(id, job);
            return;
        }
        if (renamed) return;
        if (value.kind != "session_deleted") {
            QPointer<DesktopCodexBackend> guard(this);
            emit sessionActionFailed(value.error);
            if (!guard || value.error != "delete_failed_after_close") return;
        }
    }
    if (value.kind == "session_deleted" || value.error == "delete_failed_after_close") {
        // Both paths have retired the original writer. A rejected deletion
        // must be reopened from the durable catalog before any further input.
        const auto remove = [&](auto& rows) {
            rows.erase(std::remove_if(rows.begin(), rows.end(), [&](const auto& row) {
                return row.id == value.thread.toStdString();
            }), rows.end());
        };
        workspaces_.remove(value.thread);
        limitsByThread_.remove(value.thread);
        usageByThread_.remove(value.thread);
        usageOrder_.removeAll(value.thread);
        remove(liveSessions_);
        remove(sessions_);
        catalogRequest_.clear();
        emit sessionDeleted(value.thread);
        refreshCatalog();
        return;
    }
    if (value.kind == "host_tool_request") {
        startHostTool(value.thread, value.tool);
    } else if (value.kind == "host_tool_closed") {
        const auto found = toolJobs_.find(value.toolId);
        if (found != toolJobs_.end() && found->second->thread == value.thread) {
            found->second->cancel->store(true);
            pendingInputs_.remove(found->second->inputKey);
            toolJobs_.erase(found);
        }
    } else if (value.kind == "ready") {
        everReady_ = true;
        ready_ = true;
        QPointer<DesktopCodexBackend> guard(this);
        emit readyChanged(true);
        if (guard) refreshCatalog();
    } else if (value.kind == "session_started" &&
               (value.request == pendingSessionRequest_ || value.request.startsWith("sync-") ||
                value.request.startsWith("session-tool-") || value.request.startsWith("im-bound-"))) {
        const bool local = value.request == pendingSessionRequest_;
        if (local) pendingSessionRequest_.clear();
        bool known = false;
        for (const auto& session : liveSessions_) known |= session.id == value.thread.toStdString();
        if (!known)
            liveSessions_.push_back({value.thread.toStdString(), value.title.toStdString(), value.model.toStdString(), QDateTime::currentMSecsSinceEpoch()});
        QPointer<DesktopCodexBackend> guard(this);
        if (local) emit sessionReady(value.thread);
        if (guard) refreshCatalog();
    } else if (value.kind == "catalog" && value.request == catalogRequest_) {
        // Uncommitted empty threads still exist in the real manager. Keep their
        // actual configured IDs in this process's catalog, never a fake history
        // row. Durable metadata takes precedence once the original store has it.
        if (!appendCatalog_) sessions_.clear();
        for (auto& session : value.sessions) {
            bool known = false;
            for (auto& previous : sessions_)
                if (previous.id == session.id) {
                    previous = session;
                    known = true;
                    break;
                }
            if (!known) sessions_.push_back(std::move(session));
        }
        for (const auto& session : liveSessions_) {
            bool known = false;
            for (const auto& previous : sessions_) known |= previous.id == session.id;
            if (!known) sessions_.push_back(session);
        }
        catalogLoaded_ = true;
        catalogCursor_ = value.cursor;
        catalogRequest_.clear();
        QPointer<DesktopCodexBackend> guard(this);
        emit sessionsChanged();
        if (guard && catalogDirty_) refreshCatalog();
    } else if (value.kind == "core_event") {
        // Transcript events go directly to sources, never another history store.
        if (value.eventType == "task_complete" || value.eventType == "turn_aborted") refreshCatalog();
    } else if (value.kind == "error") {
        if (!everReady_ && value.request.isEmpty()) {
            fail(value.error.isEmpty() ? QStringLiteral("codex_start_failed") : value.error);
            return;
        }
        const bool sessionRequest = !pendingSessionRequest_.isEmpty() && value.request == pendingSessionRequest_;
        const bool catalogRequest = !catalogRequest_.isEmpty() && value.request == catalogRequest_;
        if (!sessionRequest && !catalogRequest) return;  // The original source reports its own scoped error.
        if (sessionRequest) pendingSessionRequest_.clear();
        if (catalogRequest) catalogRequest_.clear();
        emit failed(value.error.isEmpty() ? QStringLiteral("codex_backend_unavailable") : value.error);
    }
}

void DesktopCodexBackend::cancelHostTools(const QString& thread) {
    for (auto it = toolJobs_.begin(); it != toolJobs_.end();) {
        if (thread.isEmpty() || it->second->thread == thread) {
            it->second->cancel->store(true);
            pendingInputs_.remove(it->second->inputKey);
            it = toolJobs_.erase(it);
        } else
            ++it;
    }
}
void DesktopCodexBackend::startHostTool(const QString& thread, const QJsonObject& payload) {
    const auto service = configuration_.sharedTools;
    const auto id = payload.value("id").toString();
    if (!isReady() || thread.isEmpty() || !id.startsWith("host-tool-") || id.size() > 128 || toolJobs_.count(id))
        return;
    if (toolJobs_.size() >= 64) {
        if (runtime_) runtime_->close();
        fail(QStringLiteral("codex_host_tool_budget_exceeded"));
        return;
    }
    auto job = std::make_shared<ToolJob>();
    job->thread = thread;
    job->cancel = std::make_shared<std::atomic<bool>>(false);
    const bool budget = toolJobs_.size() >= 8;
    toolJobs_.emplace(id, job);
    if (budget || !service || !service->isActive() || !configuration_.hostToolsOwnerValid ||
        !configuration_.hostToolsOwnerValid() || !payload.value("arguments").isObject()) {
        job->result = {{"command", "complete_host_tool"},
                       {"request_id", id},
                       {"thread_id", thread},
                       {"tool_id", id},
                       {"success", false},
                       {"output", "Host tool is unavailable or its worker budget was exceeded; no tool was started."}};
        submitHostToolResult(id, job);
        return;
    }
    job->cancel = service->createCancellation();
    job->enteredExecution = true;
    MaiToolContext context;
    context.sessionId = thread.toStdString();
    context.turnId = payload.value("turn_id").toString().toStdString();
    context.callId = payload.value("call_id").toString().toStdString();
    context.partId = context.callId;
    // Provider call IDs can repeat across turns. Use the native turn as
    // the parent identity for idempotency in the shared task store.
    context.messageId = context.turnId;
    context.model = configuredModel().toStdString();
    for (const auto& row : liveSessions_) {
        if (row.id == context.sessionId && !row.model.empty()) context.model = row.model;
    }
    context.root = workspaceFor(thread).toStdString();
    context.cancel = job->cancel.get();
    job->approvalGranted = payload.value("approval_granted").toBool(false);
    const auto name = payload.value("tool").toString().toStdString();
    const auto arguments = payload.value("arguments").toObject();
    if (name == kConnectorCreate) {
        // The live Agent already runs on the destination computer. No device,
        // login, program or command is accepted from the tool arguments.
        const auto path = arguments["workspace_path"].toString();
        if (!configuration_.createConnector || context.turnId.empty() || context.callId.empty() ||
            context.isCanceled() || arguments.size() != 1 || path.trimmed().isEmpty())
            return finishSessionTool(id, {}, "Codex connector requires only an existing absolute workspace_path");
        const QPointer<DesktopCodexBackend> owner(this);
        const auto current = [owner, id, weak = std::weak_ptr<ToolJob>(job)] {
            if (!owner) return false;
            const auto found = owner->toolJobs_.find(id);
            return found != owner->toolJobs_.end() && found->second == weak.lock();
        };
        QTimer::singleShot(35000, this, [owner, id, current] {
            if (current())
                owner->finishSessionTool(id, {}, "Creation unconfirmed. Check the Codex connector before retrying.");
        });
        configuration_.createConnector(path, [owner, id, job, current](QString room, QString error) {
            if (!current() || job->cancel->load()) return;
            if (!owner->configuration_.hostToolsOwnerValid() || !owner->configuration_.sharedTools->isActive())
                return owner->finishSessionTool(id, {}, "Connector owner changed");
            if (!error.isEmpty()) return owner->finishSessionTool(id, {}, error);
            if (!room.startsWith("hcx_")) return owner->finishSessionTool(id, {}, "Invalid Codex connector result");
            owner->finishSessionTool(id, {{"ok", true}, {"backend", "host-codex"}, {"session_id", room}}, {});
        });
        return;
    }
    if (name == "session_rename") {
        // A live native call identifies its own root. Never trust a thread ID
        // from tool arguments, an old sidebar selection or another account.
        job->result = {{"command", "complete_host_tool"}, {"request_id", id}, {"thread_id", thread},
                       {"tool_id", id}, {"success", false}};
        const auto title = arguments.value("title").toString().trimmed();
        if (context.turnId.empty() || context.callId.empty() || job->cancel->load()) {
            job->result.insert("output", "A live tool call is required to rename this conversation.");
        } else if (arguments.size() != 1 || maiValidateSessionTitle(arguments.value("title").toString().toStdString()) ||
                   title.isEmpty()) {
            job->result.insert("output", "Supply only a nonblank single-line title up to 120 characters.");
        } else if (!managementRequest_.isEmpty()) {
            job->result.insert("output", "Another conversation action is pending.");
        } else {
            managementAction_ = "rename";
            managementTitle_ = title;
            managementThread_ = thread;
            // This thread is live by construction. Skip resume to avoid
            // activating a second writer or changing the selected conversation.
            if (dispatchSessionAction()) {
                renameToolId_ = id;
                const QJsonObject result{{"session_id", thread}, {"title", title}};
                job->result.insert("output", QString::fromUtf8(QJsonDocument(result).toJson(QJsonDocument::Compact)));
                return;
            }
            job->result.insert("output", "Could not queue the conversation rename.");
        }
        submitHostToolResult(id, job);
        return;
    }
    if (startSessionTool(id, job, QString::fromStdString(name), arguments, context)) return;
    const auto args = QJsonDocument(arguments).toJson(QJsonDocument::Compact).toStdString();
    auto* watcher = new QFutureWatcher<std::pair<bool, QString>>(this);
    connect(watcher, &QFutureWatcherBase::finished, this, [this, watcher, job, id] {
        auto result = watcher->result();
        watcher->deleteLater();
        const auto found = toolJobs_.find(id);
        if (found == toolJobs_.end() || found->second != job || job->cancel->load() || !isReady()) return;
        if (!configuration_.hostToolsOwnerValid || !configuration_.hostToolsOwnerValid()) {
            cancelHostTools(job->thread);
            if (runtime_)
                runtime_->dispatch({{"command", "interrupt"}, {"request_id", id}, {"thread_id", job->thread}});
            return;
        }
        job->result = {{"command", "complete_host_tool"}, {"request_id", id},
                       {"thread_id", job->thread},        {"tool_id", id},
                       {"success", result.first},         {"output", result.second}};
        submitHostToolResult(id, job);
    });
    watcher->setFuture(QtConcurrent::run([service, job, context, name, args] {
        MaiThread::setCurrentName("codex-host-tool");
        // Account writes still require the original native decision.
        // Approval is never a model argument.
        const auto result = service->executeCodex(name, args, context, [job] { return job->approvalGranted; });
        const std::string raw = result.hasError() ? result.error().message() : result.output();
        QString output = QString::fromUtf8(raw.data(), qsizetype(raw.size()));
        if (raw.size() > 32768) {
            output = QString::fromUtf8(QJsonDocument(QJsonObject{{"output_truncated", true},
                                                                 {"original_bytes", qint64(raw.size())},
                                                                 {"result_prefix", output.left(8192)},
                                                                 {"notice",
                                                                  "Output was truncated. Query fewer records. Do not "
                                                                  "repeat a write just to obtain its output."}})
                                           .toJson(QJsonDocument::Compact));
        }
        return std::make_pair(!result.hasError(), std::move(output));
    }));
}
void DesktopCodexBackend::submitHostToolResult(const QString& id, const std::shared_ptr<ToolJob>& job) {
    const auto found = toolJobs_.find(id);
    if (found == toolJobs_.end() || found->second != job || job->cancel->load() || !runtime_ || !isReady()) return;
    if (job->enteredExecution && (!configuration_.hostToolsOwnerValid || !configuration_.hostToolsOwnerValid() ||
                                  !configuration_.sharedTools || !configuration_.sharedTools->isActive())) {
        cancelHostTools(job->thread);
        runtime_->dispatch({{"command", "interrupt"}, {"request_id", id}, {"thread_id", job->thread}});
        return;
    }
    const auto status = runtime_->submit(job->result);
    if (status == 2 && job->retries++ < 1500) {
        QTimer::singleShot(20, this, [this, id, job] { submitHostToolResult(id, job); });
        return;
    }
    // Retry only a busy result submission, never execution. Cancellation or
    // an expired native callback cannot resurrect the call on another thread.
    if (status != 0) job->cancel->store(true);
    toolJobs_.erase(found);
}

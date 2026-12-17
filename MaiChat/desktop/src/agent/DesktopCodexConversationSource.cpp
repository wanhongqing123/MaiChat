#include "agent/DesktopCodexConversationSource.h"
#include "agent/DesktopCodexRuntime.h"
#include "agent/DesktopSessionAttachments.h"
#include <QDir>
#include <QTemporaryFile>
#include "agent/DesktopAccountModelClient.h"
#include "agent/AgentContextUsagePresentation.h"
#include "MaiCodexConversationProjection.h"

#include <QFutureWatcher>
#include <QJsonObject>
#include <QJsonArray>
#include <QThread>
#include <QUuid>
#include <QtConcurrent>
#include <type_traits>

namespace {
QString text(const std::string& value) {
    return QString::fromUtf8(value.data(), qsizetype(value.size()));
}
bool same(const MaiConversationScope& a, const MaiConversationScope& b) {
    return a.generation == b.generation && a.identity.backendId == b.identity.backendId &&
           a.identity.accountId == b.identity.accountId && a.identity.conversationId == b.identity.conversationId;
}
// This is a private display projection only. Leave model input and the
// server's attachment_id publication unchanged. Match only imported images,
// never arbitrary Markdown paths, generated answers or ordinary files.
void restoreImages(MaiConversationMessage& message, const MaiConversationScope& scope,
                   const QString& workspace, QHash<QString, QString>& paths) {
    if (message.role != MaiConversationRole::User) return;
    // This runs on the projection worker, for new messages, live snapshots
    // and paged history alike. The view receives only an opaque attachment ID.
    for (auto& part : message.parts) {
        if (part.kind != MaiConversationPartKind::Image || part.attachmentId.rfind("local-image-", 0) != 0) continue;
        const auto id = text(part.attachmentId);
        const auto path = DesktopSessionAttachments::composerImagePath(workspace, id.mid(12));
        if (!path.isEmpty()) {
            paths.insert(id, path);
        } else {
            part.kind = MaiConversationPartKind::Text;
            part.text = DesktopCodexConversationSource::tr("图片已移走或不可访问").toStdString();
            part.attachmentId.clear();
        }
    }
    if (workspace.isEmpty() || message.parts.size() != 1 ||
        message.parts.front().kind != MaiConversationPartKind::Text ||
        message.parts.front().text.find(".maichat/session-attachments/") == std::string::npos) return;
    auto& body = message.parts.front();
    const QString prefix = QStringLiteral("[附件] .maichat/session-attachments/");
    auto lines = text(body.text).split('\n');
    std::vector<MaiConversationPart> images;
    // The sender appends at most ten references after the optional caption.
    for (int i = lines.size() - 1, remaining = 10; i >= 0 && remaining-- > 0; --i) {
        if (!lines[i].startsWith(prefix)) break;
        const auto item = DesktopSessionAttachments::importedImage(text(scope.identity.accountId),
            text(scope.identity.conversationId), workspace, lines[i].mid(prefix.size()));
        if (item.path.isEmpty()) continue;
        const auto id = item.metadata["attachment_id"].toString();
        paths.insert(id, item.path);
        MaiConversationPart part;
        part.kind = MaiConversationPartKind::Image;
        part.id = part.attachmentId = id.toStdString();
        images.push_back(std::move(part));
        lines.removeAt(i);
    }
    if (images.empty()) return;
    body.text = lines.join('\n').toStdString();
    if (body.text.empty()) message.parts.clear();
    for (auto it = images.rbegin(); it != images.rend(); ++it) message.parts.push_back(std::move(*it));
}
}  // namespace

QString DesktopCodexConversationSource::preparedImagePath(const std::string& id) const {
    return preparedImages_.value(text(id));
}

DesktopCodexConversationSource::DesktopCodexConversationSource(DesktopCodexRuntime& runtime, std::string account,
                                                               std::string nativeThread, QObject* parent)
    : QObject(parent), runtime_(&runtime), account_(std::move(account)), thread_(std::move(nativeThread)) {
    connect(runtime_, &DesktopCodexRuntime::eventReady, this, [this](const QByteArray& value) { enqueue(value); });
    connect(runtime_, &DesktopCodexRuntime::errorCode, this, [this](const QString&) {
        ++activation_;
        deliveryFailed_ = true;
        pending_.clear();
        pendingBytes_ = 0;
        publish(MaiConversationFailure{{}, "source_resync_required", "Backend delivery unavailable"});
    });
}
DesktopCodexConversationSource::~DesktopCodexConversationSource() {
    close();
}
MaiConversationCapabilities DesktopCodexConversationSource::capabilities() const {
    MaiConversationCapabilities result;
    result.send = !waitingSnapshot_ && !deliveryFailed_;
    result.interrupt = true;
    result.history = result.send && historyReady_ && runtime_ && runtime_->supportsHistory();
    result.questions = result.send && runtime_ && runtime_->supportsQuestions();
    result.approvals = result.send && runtime_ && runtime_->supportsApprovals();
    result.toolDetails = result.send && runtime_ && runtime_->supportsToolFields();
    result.permissionSettings = result.send && runtime_ && runtime_->supportsPermissionSettings();
    result.modelSelection = result.send && runtime_ && runtime_->supportsModelConfiguration();
    return result;
}
void DesktopCodexConversationSource::open(const MaiConversationScope& scope, EventHandler handler) {
    Q_ASSERT(thread() == QThread::currentThread());
    close();
    if (!scope.generation || scope.identity.backendId != "codex" || scope.identity.accountId != account_ ||
        scope.identity.conversationId != thread_)
        return;
    scope_ = scope;
    handler_ = std::move(handler);
    sequence_ = 0;
    deliveryFailed_ = false;
    historyReady_ = true;
    waitingSnapshot_ = runtime_ && runtime_->supportsLiveSnapshot();
    snapshotRequest_ = "snapshot-" + QUuid::createUuid().toString(QUuid::WithoutBraces).toStdString();
    QPointer<DesktopCodexConversationSource> guard(this);
    const auto activation = activation_;
    const auto installedScope = scope_;
    publish(capabilities());
    if (!guard || activation != activation_ || !same(installedScope, scope_) || !handler_) return;
    if (waitingSnapshot_) {
        if (!runtime_ ||
            !runtime_->dispatch(
                {{"command", "live_snapshot"}, {"request_id", text(snapshotRequest_)}, {"thread_id", text(thread_)}})) {
            waitingSnapshot_ = false;
            deliveryFailed_ = true;
            publish(MaiConversationFailure{snapshotRequest_, "source_resync_required", "Live baseline unavailable"});
        }
    } else
        requestLiveControls();
}
void DesktopCodexConversationSource::requestLiveControls() {
    if (runtime_ && handler_ && capabilities().modelSelection)
        runtime_->dispatch({{"command", "model_configuration"},
                            {"request_id", QString("model-%1").arg(scope_.generation)},
                            {"thread_id", text(thread_)}});
    if (runtime_ && handler_ && capabilities().approvals)
        runtime_->dispatch({{"command", "pending_approvals"},
                            {"request_id", QString("approvals-%1").arg(scope_.generation)},
                            {"thread_id", text(thread_)}});
    if (runtime_ && handler_ && capabilities().questions)
        runtime_->dispatch({{"command", "pending_questions"},
                            {"request_id", QString("pending-%1").arg(scope_.generation)},
                            {"thread_id", text(thread_)}});
    // Query once per attachment. A saturated runtime cannot leave an old
    // session's selection enabled or a permanent loading label.
    if (runtime_ && handler_ && capabilities().permissionSettings &&
        !runtime_->dispatch({{"command", "permission_policy"},
                             {"request_id", QString("policy-%1").arg(scope_.generation)},
                             {"thread_id", text(thread_)}}))
        publish(MaiConversationPermissionState{{}, std::nullopt});
}
void DesktopCodexConversationSource::close() {
    tasksChanged_ = {};
    imageRequest_.clear();
    preparedImages_.clear();
    Q_ASSERT(thread() == QThread::currentThread());
    ++activation_;
    handler_ = {};
    waitingSnapshot_ = false;
    snapshotRequest_.clear();
    pending_.clear();
    pendingBytes_ = 0;
}
void DesktopCodexConversationSource::publish(MaiConversationEventBody body) {
    if (auto* model = std::get_if<MaiConversationModelState>(&body))
        for (auto& choice : model->choices) {
            choice.title = DesktopAccountModelClient::displayName(text(choice.id)).toStdString();
            choice.providerTitle = DesktopAccountModelClient::providerTitle(text(choice.id)).toStdString();
        }
    if (std::holds_alternative<MaiConversationModelState>(body) && lastUsage_) {
        const auto saved = std::exchange(lastUsage_, std::nullopt);
        const QPointer<DesktopCodexConversationSource> guard(this);
        const auto activation = activation_;
        publish(*saved);
        if (!guard || activation != activation_ || !handler_) return;
    }
    if (auto* usage = std::get_if<MaiConversationUsage>(&body)) {
        lastUsage_.reset();
        formatCodexContextUsage(*usage);
    }
    if (auto* approval = std::get_if<MaiConversationApproval>(&body)) {
        const auto localized = [](const std::string& value) -> std::string {
            const auto translate = [](const QString& value) { return value.toUtf8().toStdString(); };
            if (value == "Tool approval") return translate(tr("工具审批"));
            if (value == "Command approval") return translate(tr("命令审批"));
            if (value == "File change approval") return translate(tr("文件更改审批"));
            if (value == "Permission request") return translate(tr("权限请求"));
            if (value == "Allow once") return translate(tr("仅允许本次"));
            if (value == "Allow for this session") return translate(tr("允许当前会话"));
            if (value == "Allow and save command rule") return translate(tr("允许并记住命令规则"));
            if (value == "Allow and save tool policy") return translate(tr("允许并记住工具规则"));
            if (value == "Save network allow rule") return translate(tr("记住网络允许规则"));
            if (value == "Save network deny rule") return translate(tr("记住网络拒绝规则"));
            if (value == "Allow for this turn") return translate(tr("允许本轮"));
            if (value == "Stop") return translate(tr("停止"));
            if (value == "Deny") return translate(tr("拒绝"));
            return value;
        };
        approval->title = localized(approval->title);
        for (auto& choice : approval->choices) choice.title = localized(choice.title);
        auto summary = text(approval->summary);
        summary.replace("Command arguments:\n", tr("命令参数：\n"));
        summary.replace("Working directory:\n", tr("工作目录：\n"));
        summary.replace("Reason:\n", tr("原因：\n"));
        summary.replace("Requested permissions:\n", tr("请求的权限：\n"));
        summary.replace("Network destination:\n", tr("网络目标：\n"));
        summary.replace("Proposed remembered command prefix:\n", tr("将记住的命令前缀：\n"));
        approval->summary = summary.toUtf8().toStdString();
    }
    if (handler_) {
        // Copy before invoking: the consumer may close or delete this source.
        auto handler = handler_;
        handler({scope_, ++sequence_, std::move(body)});
    }
}
void DesktopCodexConversationSource::dispatchImages(MaiConversationCommand command, QList<QImage> images) {
    if (!handler_ || !same(command.scope,scope_) || command.requestId.empty()) return;
    const auto* input = std::get_if<MaiConversationSend>(&command.body);
    const auto root = workspace_ ? workspace_() : QString();
    if (!input || !input->attachmentIds.empty() || !input->quotedMessageId.empty() ||
        images.isEmpty() || images.size() > 10 || root.isEmpty() || !imageRequest_.empty() ||
        !runtime_ || deliveryFailed_ || waitingSnapshot_)
        return publish(MaiConversationFailure{command.requestId,"image_unavailable",{}});
    // Preparing images can outlive a selection. Only a still-bound source
    // can admit them, and every rejected preparation removes its own files.
    struct Batch {
        QStringList paths;
        bool admitted = false;
        ~Batch() {
            if (!admitted) for (const auto& file : paths) QFile::remove(file);
        }
    };
    using Prepared = std::shared_ptr<Batch>;
    auto* watcher = new QFutureWatcher<Prepared>(this);
    imageRequest_ = command.requestId;
    connect(watcher,&QFutureWatcherBase::finished,this,
            [this,watcher,command = std::move(command),root,count = images.size(),activation = activation_] {
        auto prepared = watcher->result();
        watcher->deleteLater();
        if (!handler_ || activation != activation_ || !same(command.scope,scope_) ||
            imageRequest_ != command.requestId) return;
        imageRequest_.clear();
        if (deliveryFailed_ || !runtime_ || !workspace_ || workspace_() != root ||
            prepared->paths.size() != count)
            return publish(MaiConversationFailure{command.requestId,"image_unavailable",{}});
        prepared->admitted = runtime_->sendInput(text(thread_),text(command.requestId),
            std::get<MaiConversationSend>(command.body),DesktopCodexRuntime::Admission::Interactive,
            {},prepared->paths);
        if (!prepared->admitted) publish(MaiConversationFailure{command.requestId,"not_queued",{}});
    });
    watcher->setFuture(QtConcurrent::run([root, images = std::move(images)] {
        auto result = std::make_shared<Batch>();
        const auto dir = DesktopSessionAttachments::attachmentDirectory(root);
        if (dir.isEmpty()) return result;
        for (const auto& image : images) {
            QTemporaryFile file(QDir(dir).filePath("image-XXXXXXXXXXXX.png"));
            if (!file.open() || !image.save(&file,"PNG") || !file.flush() ||
                QFileInfo(file).canonicalPath() != dir) return result;
            result->paths.append(file.fileName());
            file.setAutoRemove(false);
        }
        return result;
    }));
}

void DesktopCodexConversationSource::dispatch(MaiConversationCommand command) {
    Q_ASSERT(thread() == QThread::currentThread());
    if (!handler_ || !same(command.scope, scope_) || command.requestId.empty()) return;
    if (!imageRequest_.empty() && std::holds_alternative<MaiConversationInterrupt>(command.body)) {
        publish(MaiConversationFailure{std::exchange(imageRequest_,{}),"image_cancelled",{}});
        return;
    }
    if (deliveryFailed_ && !std::holds_alternative<MaiConversationInterrupt>(command.body)) {
        publish(MaiConversationFailure{command.requestId, "source_resync_required", "Backend delivery unavailable"});
        return;
    }
    if (waitingSnapshot_ && !std::holds_alternative<MaiConversationInterrupt>(command.body)) {
        publish(MaiConversationFailure{command.requestId, "source_sync_pending", "Live baseline is pending"});
        return;
    }
    QJsonObject request{{"request_id", text(command.requestId)}, {"thread_id", text(thread_)}};
    bool supported = true;
    std::visit(
        [&](const auto& value) {
            using Body = std::decay_t<decltype(value)>;
            if constexpr (std::is_same_v<Body, MaiConversationSend>) {
                supported = value.attachmentIds.empty() && value.quotedMessageId.empty();
                // The typed input is dispatched below, without channel JSON.
            } else if constexpr (std::is_same_v<Body, MaiConversationInterrupt>) {
                // Current native interrupt is session-wide. A conditional turn stop
                // cannot safely be weakened to stop whichever turn is current.
                supported = value.turnId.empty();
                request.insert("command", "interrupt");
            } else if constexpr (std::is_same_v<Body, MaiConversationHistoryRead>) {
                supported = capabilities().history && value.limit >= 1 && value.limit <= 150;
                request.insert("command", "history");
                request.insert("cursor",
                               value.cursor.empty() ? QJsonValue(QJsonValue::Null) : QJsonValue(text(value.cursor)));
                request.insert("limit", int(value.limit));
            } else if constexpr (std::is_same_v<Body, MaiConversationPermissionSelect>) {
                supported = capabilities().permissionSettings;
                request.insert("command", "select_permission_policy");
                switch (value.policy) {
                    case MaiConversationPermissionPolicy::Ask: request.insert("policy", "ask"); break;
                    case MaiConversationPermissionPolicy::Assisted: request.insert("policy", "assisted"); break;
                    case MaiConversationPermissionPolicy::FullAccess: request.insert("policy", "full_access"); break;
                    default: supported = false; break;
                }
            } else if constexpr (std::is_same_v<Body, MaiConversationModelSelect>) {
                supported = capabilities().modelSelection && !value.modelId.empty();
                request.insert("command", "select_model");
                request.insert("model_route", text(value.modelId));
                if (value.effort) request.insert("effort", text(*value.effort));
            } else if constexpr (std::is_same_v<Body, MaiConversationToolRead>) {
                supported = capabilities().toolDetails && !value.turnId.empty() && !value.messageId.empty() &&
                            value.messageId == value.partId && value.maxBytes >= 256 && value.maxBytes <= 32768;
                request.insert("command", "tool_field");
                request.insert("turn_id", text(value.turnId));
                request.insert("item_id", text(value.messageId));
                request.insert("field", value.field == MaiConversationToolField::Input ? "input"
                                        : value.field == MaiConversationToolField::WorkingDirectory
                                            ? "working_directory"
                                        : value.field == MaiConversationToolField::Error ? "error"
                                                                                         : "output");
                request.insert("cursor",
                               value.cursor.empty() ? QJsonValue(QJsonValue::Null) : QJsonValue(text(value.cursor)));
                request.insert("max_bytes", int(value.maxBytes));
            } else if constexpr (std::is_same_v<Body, MaiConversationPermissionDecision>) {
                supported = capabilities().approvals && !value.permissionId.empty() && !value.choiceKey.empty();
                request.insert("command", "decide_approval");
                request.insert("approval_id", text(value.permissionId));
                request.insert("choice_key", text(value.choiceKey));
            } else if constexpr (std::is_same_v<Body, MaiConversationQuestionAnswer>) {
                supported = capabilities().questions && !value.questionId.empty();
                request.insert("command", "answer_question");
                request.insert("question_id", text(value.questionId));
                QJsonArray answers;
                for (const auto& field : value.answers) {
                    QJsonArray values;
                    for (const auto& answer : field) values.append(text(answer));
                    answers.append(values);
                }
                request.insert("answers", answers);
            } else {
                supported = false;
            }
        },
        command.body);
    if (!supported) {
        publish(MaiConversationFailure{command.requestId, "not_supported", "Operation unavailable for this source"});
    } else if (const auto* input = std::get_if<MaiConversationSend>(&command.body)) {
        if (!runtime_ || !runtime_->sendInput(text(thread_), text(command.requestId), *input))
            publish(MaiConversationFailure{command.requestId, "not_queued", "Backend input was not queued"});
    } else if (!runtime_ || !runtime_->dispatch(request)) {
        publish(MaiConversationFailure{command.requestId, "not_queued", "Backend request was not queued"});
    }
}
void DesktopCodexConversationSource::enqueue(const QByteArray& bytes) {
    if (!handler_ || deliveryFailed_) return;
    pendingBytes_ += std::size_t(bytes.size());
    pending_.push_back(bytes);
    parseNext();
}
void DesktopCodexConversationSource::parseNext() {
    if (parsing_ || pending_.empty() || !handler_) return;
    parsing_ = true;
    auto batch = takeCodexBatch(pending_, pendingBytes_);
    const auto scope = scope_;
    const auto activation = activation_;
    const auto workspace = workspace_ ? workspace_() : QString();
    const auto paths = std::make_shared<QHash<QString, QString>>();
    auto* watcher = new QFutureWatcher<std::vector<MaiConversationEvent>>(this);
    connect(watcher, &QFutureWatcher<std::vector<MaiConversationEvent>>::finished, this,
            [this, watcher, scope, activation, paths] {
                const auto events = watcher->future().takeResult();
                watcher->deleteLater();
                parsing_ = false;
                if (activation == activation_ && same(scope, scope_) && handler_) {
                    preparedImages_.insert(*paths);
                    QPointer<DesktopCodexConversationSource> guard(this);
                    for (const auto& event : events) {
                        if (const auto* snapshot = std::get_if<MaiConversationLiveSnapshot>(&event.body)) {
                            if (!waitingSnapshot_ || snapshot->requestId != snapshotRequest_) continue;
                            waitingSnapshot_ = false;
                            historyReady_ = snapshot->historyReady;
                            publish(capabilities());
                            if (!guard) return;
                            if (activation != activation_ || !same(scope, scope_) || !handler_) break;
                            publish(*snapshot);
                            if (!guard) return;
                            if (activation != activation_ || !same(scope, scope_) || !handler_) break;
                            requestLiveControls();
                            continue;
                        }
                        if (waitingSnapshot_) {
                            const auto* failure = std::get_if<MaiConversationFailure>(&event.body);
                            if (!failure ||
                                (failure->code != "source_resync_required" && failure->requestId != snapshotRequest_))
                                continue;
                            waitingSnapshot_ = false;
                            deliveryFailed_ = true;
                            ++activation_;
                            pending_.clear();
                            pendingBytes_ = 0;
                            publish(MaiConversationFailure{snapshotRequest_, "source_resync_required",
                                                           "Live baseline unavailable"});
                            if (!guard) return;
                            break;
                        }
                        if (const auto* failure = std::get_if<MaiConversationFailure>(&event.body);
                            failure && failure->code == "source_resync_required") {
                            ++activation_;
                            deliveryFailed_ = true;
                            pending_.clear();
                            pendingBytes_ = 0;
                        }
                        publish(event.body);
                        if (!guard) return;
                        if (activation != activation_ || !same(scope, scope_) || !handler_) break;
                        if (!historyReady_ && std::holds_alternative<MaiConversationTurnOutcome>(event.body)) {
                            historyReady_ = true;
                            publish(capabilities());
                            if (!guard) return;
                            if (activation != activation_ || !same(scope, scope_) || !handler_) break;
                        }
                    }
                }
                parseNext();
            });
    watcher->setFuture(QtConcurrent::run([batch = std::move(batch), scope, workspace, paths] {
        std::vector<MaiConversationEvent> events;
        for (const auto& bytes : batch) {
            auto projected = maiProjectCodexConversationEvent(scope,
                std::string_view(bytes.constData(), std::size_t(bytes.size())));
            for (auto& event : projected) {
                // A passive history read reports only to the sync owner.
                if (const auto* failure = std::get_if<MaiConversationFailure>(&event.body);
                    failure && failure->requestId.rfind("sync-", 0) == 0) continue;
                if (auto* message = std::get_if<MaiConversationMessage>(&event.body))
                    restoreImages(*message, scope, workspace, *paths);
                else if (auto* snapshot = std::get_if<MaiConversationLiveSnapshot>(&event.body)) {
                    for (auto& item : snapshot->messages) restoreImages(item, scope, workspace, *paths);
                } else if (auto* page = std::get_if<MaiConversationHistoryResult>(&event.body)) {
                    for (auto& item : page->messages) restoreImages(item, scope, workspace, *paths);
                }
                events.push_back(std::move(event));
            }
        }
        return events;
    }));
}

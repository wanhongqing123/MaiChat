#include "agent/DesktopMaiAgentConversationSource.h"

#include "MaiAgentConversationProjection.h"
#include "MaiIMHistoryFormat.h"
#include "MaiQuestionTranscript.h"
#include "MaiToolDetail.h"
#include "agent/AgentController.h"
#include "agent/DesktopAccountModelClient.h"
#include "agent/DesktopSessionAttachments.h"
#include "ui/ConversationSourceView.h"

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QTemporaryFile>
#include <QTimer>
#include <algorithm>
#include <charconv>
#include <utility>

namespace {
QString text(const std::string& s) {
    return QString::fromStdString(s);
}
using Paths = QHash<QString, QString>;

// All UI, history and mirror subscribers observe the same committed parts.
// An imported record is read-only, including damaged historical records.
MaiConversationMessage visibleMessage(const MaiMessage& source, const MaiSession& owner, Paths& paths) {
    const auto history = maiProjectIMHistoryForDisplay(source);
    if (history.state != MaiIMHistoryDisplayState::NotImported) {
        MaiConversationMessage row;
        row.id = source.id;
        row.createdMillis = source.created;
        row.imported = true;
        row.role = MaiConversationRole::User;
        if (history.state == MaiIMHistoryDisplayState::Available &&
            history.record.direction == MaiIMHistoryDirection::Outgoing)
            row.direction = MaiConversationDirection::Outgoing;
        row.parts.push_back({source.id, MaiConversationPartKind::Text,
                             history.state == MaiIMHistoryDisplayState::Available ? history.record.text
                                                                                  : "Historical message unavailable"});
        return row;
    }
    auto row = maiProjectAgentConversationMessage(source);
    row.parts.erase(std::remove_if(row.parts.begin(), row.parts.end(),
                                   [](const auto& part) {
                                       return part.modelDraft || part.kind == MaiConversationPartKind::Reasoning;
                                   }),
                    row.parts.end());
    for (const auto& part : source.parts) {
        if (part.modelDraft) continue;
        const auto* image = std::get_if<MaiImagePart>(&part.body);
        if (!image) continue;
        const auto filename = text(image->path);
        const auto resolved = QFileInfo(QDir(text(owner.directory)), filename).canonicalFilePath();
        if (!resolved.isEmpty()) paths.insert(text(part.id), resolved);
    }
    return row;
}

struct SendResult {
    std::string turn, input;
};

// Opaque cursors continue a single revision. No stored tool text is parsed
// as a command and no output is fetched while projecting ordinary messages.
std::optional<MaiConversationToolPage> detail(MaiAgent& agent, const std::string& session, const std::string& request,
                                              const MaiConversationToolRead& read) {
    MaiToolDetailQuery query;
    query.messageId = read.messageId;
    query.partId = read.partId;
    // The conversation request is an upper bound. Core rejects oversized
    // pages, so keep its native limit and continue via the revision cursor.
    query.maxBytes = std::min<std::size_t>(query.maxBytes, std::max(1u, read.maxBytes));
    using Field = MaiConversationToolField;
    query.field = read.field == Field::Error ? "error" : read.field == Field::Output ? "output" : "input";
    if (!read.cursor.empty()) {
        const auto offset = read.cursor.find(':');
        if (offset != 64) return {};
        query.expectedRevision = read.cursor.substr(0, offset);
        const char* end = read.cursor.data() + read.cursor.size();
        const auto parsed = std::from_chars(read.cursor.data() + offset + 1, end, query.offsetBytes);
        if (parsed.ec != std::errc{} || parsed.ptr != end || !query.offsetBytes) return {};
    }
    const auto result = agent.readToolDetail(session, query);
    if (!result) return {};
    const auto& page = result.value();
    MaiConversationToolPage output{request, read.messageId, read.partId, read.field};
    output.revision = page.revision;
    if (read.field == Field::WorkingDirectory) {
        MaiSession selected;
        if (!agent.getSession(session, selected)) return {};
        output.text = selected.directory;
        output.totalBytes = output.text.size();
    } else {
        output.text = page.text;
        output.totalBytes = page.totalBytes;
        output.hasMore = page.nextOffsetBytes != 0;
        if (output.hasMore) output.nextCursor = page.revision + ":" + std::to_string(page.nextOffsetBytes);
    }
    return output;
}
}  // namespace

struct DesktopMaiAgentConversationSource::Update {
    bool exists = false;
    Paths images;
    std::optional<MaiConversationMessage> message;
    std::optional<MaiConversationTurnOutcome> outcome;
    std::string turn;
    std::vector<MaiConversationApproval> approvals;
    std::vector<MaiConversationQuestion> questions;
};

DesktopMaiAgentConversationSource::DesktopMaiAgentConversationSource(AgentController& controller, std::string account,
                                                                     std::string session)
    : controller_(&controller), account_(std::move(account)), session_(std::move(session)) {}
DesktopMaiAgentConversationSource::~DesktopMaiAgentConversationSource() {
    close();
}

MaiConversationCapabilities DesktopMaiAgentConversationSource::capabilities() const {
    // A global approval policy is not a per-thread setting.
    const bool enabled = controller_ && ready_;
    return {enabled, enabled, enabled, enabled, enabled, enabled, enabled, false};
}

bool DesktopMaiAgentConversationSource::accepts(const MaiConversationScope& scope) const {
    return handler_ && controller_ && observation_ && scope.generation == scope_.generation &&
           scope.identity.accountId == account_ && scope.identity.conversationId == session_ &&
           scope.identity.backendId == "maiagent";
}

void DesktopMaiAgentConversationSource::publish(MaiConversationEventBody body) {
    if (!observation_ || !handler_) return;
    // Queuing onto the observation prevents synchronous reentry. Reopening
    // the very same thread destroys the previous observation and callbacks.
    MaiConversationEvent event{scope_, ++sequence_, std::move(body)};
    QTimer::singleShot(0, observation_.get(), [this, event = std::move(event)]() mutable {
        auto receiver = handler_;
        if (receiver) receiver(std::move(event));
    });
}
void DesktopMaiAgentConversationSource::fail(const std::string& request, const char* code) {
    publish(MaiConversationFailure{request, code, {}});
}
void DesktopMaiAgentConversationSource::close() {
    observation_.reset();
    handler_ = {};
    ready_ = false;
    scope_ = {};
    sequence_ = 0;
    turn_.clear();
    images_.clear();
    questions_.clear();
    approvals_.clear();
}

void DesktopMaiAgentConversationSource::open(const MaiConversationScope& scope, EventHandler handler) {
    close();
    if (!controller_ || !handler || !scope.generation || session_.empty() || scope.identity.backendId != "maiagent" ||
        scope.identity.accountId != account_ || scope.identity.conversationId != session_)
        return;
    scope_ = scope;
    handler_ = std::move(handler);
    observation_ = std::make_unique<QObject>();
    auto* context = observation_.get();
    auto* owner = controller_.data();
    const auto selected = text(session_);
    auto changed = [this, selected](const QString& id, const QString& message) {
        if (id == selected) refresh(message, false);
    };
    connect(owner, &AgentController::storedMessageUpdated, context, changed);
    connect(owner, &AgentController::textCommitted, context, changed);
    connect(owner, &AgentController::toolPartChanged, context, changed);
    connect(owner, &AgentController::turnStarted, context, [this, selected](const QString& id, const QString& turn) {
        if (id != selected) return;
        turn_ = turn.toStdString();
        publish(MaiConversationActivity{turn_, true});
    });
    // Control refreshes can already observe an idle session. Resolve the
    // persisted outcome by the completed event's ID, not by current activity.
    connect(owner, &AgentController::turnFinished, context,
            [this, selected](const QString& id, const QString& finished) {
                if (id == selected) refresh({}, true, finished);
            });
    // A child can ask the root viewer a question. Read the authoritative
    // pending lists on the worker; never resurrect controls from transcript.
    const auto controls = [this] { refresh({}, true); };
    connect(owner, &AgentController::permissionAsked, context, controls);
    connect(owner, &AgentController::permissionReplied, context, controls);
    connect(owner, &AgentController::questionAsked, context, controls);
    connect(owner, &AgentController::questionAnswered, context, controls);
    connect(owner, &QObject::destroyed, context, [this] {
        ready_ = false;
        publish(capabilities());
        fail({}, "source_unavailable");
    });
    refresh({}, true);
}

void DesktopMaiAgentConversationSource::refresh(const QString& message, bool controls, const QString& finished) {
    if (!controller_ || !observation_) return;
    auto update = std::make_shared<Update>();
    controller_->readOnWorker(
        observation_.get(),
        [update, session = session_, id = message.toStdString(), ending = finished.toStdString(),
         controls](MaiAgent& agent) {
            MaiSession selected;
            if (!agent.getSession(session, selected)) return;
            update->exists = true;
            if (!id.empty()) {
                MaiMessage item;
                if (agent.getMessage(session, id, item))
                    update->message = visibleMessage(item, selected, update->images);
            }
            if (!controls) return;
            update->turn = agent.activeTurnId(session);
            if (!ending.empty()) {
                auto outcome = agent.getTurnOutcome(session, ending);
                if (outcome && outcome.value().status != MaiTurnStatus::Running) {
                    const auto status = outcome.value().status;
                    const auto state = status == MaiTurnStatus::Completed     ? MaiConversationTurnState::Completed
                                       : status == MaiTurnStatus::Interrupted ? MaiConversationTurnState::Canceled
                                                                              : MaiConversationTurnState::Failed;
                    update->outcome = MaiConversationTurnOutcome{
                        ending, state, state == MaiConversationTurnState::Failed ? "model_request_failed" : ""};
                }
            }
            using Kind = MaiConversationPermissionChoiceKind;
            for (const auto& p : agent.listPendingPermissions()) {
                if (!maiQuestionBelongsToSession(agent, session, p.sessionId)) continue;
                MaiConversationApproval a;
                a.permissionId = p.id;
                a.messageId = p.messageId;
                a.partId = p.partId;
                a.turnId = update->turn;
                a.title = p.toolName;
                a.summary = p.arguments;
                a.choices.push_back({"allow", "允许一次", Kind::Approve});
                if (p.allowForSession) a.choices.push_back({"remember", "本会话允许", Kind::Remember});
                a.choices.push_back({"deny", "拒绝", Kind::Reject});
                update->approvals.push_back(std::move(a));
            }
            for (const auto& q : agent.listPendingQuestions()) {
                if (!maiQuestionBelongsToSession(agent, session, q.sessionId)) continue;
                MaiConversationQuestion question;
                question.questionId = q.id;
                question.messageId = q.messageId;
                question.partId = q.partId;
                question.turnId = update->turn;
                MaiConversationQuestionField field;
                field.id = q.id;
                field.prompt = q.question;
                field.allowOther = true;
                for (const auto& option : q.options) field.options.push_back({option, {}});
                question.fields.push_back(std::move(field));
                update->questions.push_back(std::move(question));
            }
        },
        [this, update, controls] {
            if (!controller_) return;
            if (!update->exists) {
                ready_ = false;
                publish(capabilities());
                return fail({}, "session_not_found");
            }
            images_.insert(update->images);
            if (update->message && !update->message->parts.empty()) publish(std::move(*update->message));
            if (!controls) return;
            if (!ready_) {
                ready_ = true;
                publish(capabilities());
                showModel({});
            }
            if (update->outcome) publish(std::move(*update->outcome));
            if (turn_ != update->turn) {
                publish(MaiConversationActivity{update->turn.empty() ? turn_ : update->turn, !update->turn.empty()});
                turn_ = update->turn;
            }
            QSet<QString> permissions, questions;
            for (auto& p : update->approvals) {
                const auto id = text(p.permissionId);
                permissions.insert(id);
                if (!approvals_.contains(id)) publish(std::move(p));
            }
            for (auto& q : update->questions) {
                const auto id = text(q.questionId);
                questions.insert(id);
                if (!questions_.contains(id)) publish(std::move(q));
            }
            for (const auto& id : approvals_ - permissions) publish(MaiConversationApprovalRemoved{id.toStdString()});
            for (const auto& id : questions_ - questions) publish(MaiConversationQuestionRemoved{id.toStdString()});
            approvals_ = std::move(permissions);
            questions_ = std::move(questions);
        });
}

void DesktopMaiAgentConversationSource::readHistory(const std::string& request,
                                                    const MaiConversationHistoryRead& read) {
    if (read.limit == 0 || read.limit > 150) return fail(request, "invalid_history_page");
    auto result = std::make_shared<MaiConversationHistoryResult>();
    auto paths = std::make_shared<Paths>();
    controller_->readOnWorker(
        observation_.get(),
        [result, paths, session = session_, request, read](MaiAgent& agent) {
            MaiSession selected;
            if (!agent.getSession(session, selected)) return;
            result->requestId = request;
            auto page = agent.listDisplayMessagesPage(session, read.cursor, read.limit + 1);
            result->hasMore = page.size() > read.limit;
            if (result->hasMore) {
                page.resize(read.limit);
                result->nextCursor = page.back().id;
            }
            for (auto it = page.rbegin(); it != page.rend(); ++it) {
                auto row = visibleMessage(*it, selected, *paths);
                if (!row.parts.empty()) result->messages.push_back(std::move(row));
            }
        },
        [this, result, paths, request] {
            if (result->requestId.empty()) return fail(request, "history_unavailable");
            images_.insert(*paths);
            publish(std::move(*result));
        });
}

void DesktopMaiAgentConversationSource::readTool(const std::string& request, const MaiConversationToolRead& read) {
    auto page = std::make_shared<std::optional<MaiConversationToolPage>>();
    controller_->readOnWorker(
        observation_.get(),
        [page, session = session_, request, read](MaiAgent& agent) { *page = detail(agent, session, request, read); },
        [this, page, request] {
            if (*page)
                publish(std::move(**page));
            else
                fail(request, "tool_detail_unavailable");
        });
}

void DesktopMaiAgentConversationSource::showModel(const std::string& request) {
    auto selected = std::make_shared<MaiSession>();
    controller_->readOnWorker(
        observation_.get(), [session = session_, selected](MaiAgent& agent) { agent.getSession(session, *selected); },
        [this, selected, request] {
            if (!controller_) return;
            AgentController::SessionModelConfiguration config;
            if (selected->id != session_ || !controller_->sessionModelConfiguration(*selected, config)) {
                if (!request.empty()) fail(request, "model_unavailable");
                return;
            }
            MaiConversationModelState state;
            state.requestId = request;
            state.modelId = config.model.toStdString();
            state.effort = config.reasoningEffort.toStdString();
            for (const auto& model : DesktopAccountModelClient::supportedModels()) {
                MaiConversationModelOption choice;
                choice.id = model.toStdString();
                choice.title = DesktopAccountModelClient::displayName(model).toStdString();
                state.choices.push_back(std::move(choice));
            }
            publish(std::move(state));
        });
}

void DesktopMaiAgentConversationSource::dispatch(MaiConversationCommand command) {
    if (!accepts(command.scope) || command.requestId.empty()) return;
    const auto request = command.requestId;
    if (!ready_) return fail(request, "source_unavailable");
    if (std::holds_alternative<MaiConversationSend>(command.body)) return send(std::move(command), {});
    if (auto* read = std::get_if<MaiConversationHistoryRead>(&command.body)) return readHistory(request, *read);
    if (auto* read = std::get_if<MaiConversationToolRead>(&command.body)) return readTool(request, *read);
    // A delayed stop is bound to the original turn, never the next one.
    if (const auto* stop = std::get_if<MaiConversationInterrupt>(&command.body)) {
        const auto target = stop->turnId.empty() ? turn_ : stop->turnId;
        if (target.empty() || target != turn_ || !controller_->interrupt(text(session_), text(target)))
            fail(request, "turn_unavailable");
        return;
    }
    if (const auto* select = std::get_if<MaiConversationModelSelect>(&command.body)) {
        const auto effort = select->effort ? std::make_optional(text(*select->effort)) : std::nullopt;
        auto changed = std::make_shared<bool>(false);
        controller_->mutateOnWorker(
            observation_.get(),
            [owner = controller_.data(), id = text(session_), model = text(select->modelId), effort,
             changed](MaiAgent&) { *changed = owner->setSessionModelConfiguration(id, model, effort); },
            [this, changed, request] {
                if (*changed && controller_)
                    showModel(request);
                else
                    fail(request, "model_unavailable");
            });
        return;
    }
    const auto* permission = std::get_if<MaiConversationPermissionDecision>(&command.body);
    const auto* answer = std::get_if<MaiConversationQuestionAnswer>(&command.body);
    if (permission && !approvals_.contains(text(permission->permissionId))) return fail(request, "stale_permission");
    if (answer && (!questions_.contains(text(answer->questionId)) || answer->answers.size() != 1 ||
                   answer->answers[0].size() != 1))
        return fail(request, "stale_question");
    if (!permission && !answer) return fail(request, "unsupported");
    auto accepted = std::make_shared<bool>(false);
    controller_->mutateOnWorker(
        observation_.get(),
        [session = session_, body = std::move(command.body), accepted](MaiAgent& agent) {
            if (const auto* decision = std::get_if<MaiConversationPermissionDecision>(&body)) {
                for (const auto& p : agent.listPendingPermissions()) {
                    if (p.id != decision->permissionId || !maiQuestionBelongsToSession(agent, session, p.sessionId))
                        continue;
                    MaiPermissionDecision value;
                    if (decision->choiceKey == "allow")
                        value = MaiPermissionDecision::Approved;
                    else if (decision->choiceKey == "remember" && p.allowForSession)
                        value = MaiPermissionDecision::ApprovedForSession;
                    else if (decision->choiceKey == "deny")
                        value = MaiPermissionDecision::Denied;
                    else
                        return;
                    *accepted = bool(agent.submit(MaiReplyPermission{p.id, value}));
                    return;
                }
            } else {
                const auto& reply = std::get<MaiConversationQuestionAnswer>(body);
                for (const auto& q : agent.listPendingQuestions()) {
                    if (q.id != reply.questionId || !maiQuestionBelongsToSession(agent, session, q.sessionId)) continue;
                    *accepted = bool(agent.submit(MaiReplyQuestion{q.id, reply.answers[0][0]}));
                    return;
                }
            }
        },
        [this, request, accepted] {
            if (!*accepted) fail(request, "stale_control");
            refresh({}, true);
        });
}

void DesktopMaiAgentConversationSource::dispatchImages(MaiConversationCommand command, QList<QImage> images) {
    if (!accepts(command.scope) || command.requestId.empty()) return;
    if (!ready_ || images.isEmpty() || images.size() > 10 || !std::holds_alternative<MaiConversationSend>(command.body))
        return fail(command.requestId, "image_unavailable");
    send(std::move(command), std::move(images));
}
QString DesktopMaiAgentConversationSource::preparedImagePath(const std::string& id) const {
    return images_.value(text(id));
}

void DesktopMaiAgentConversationSource::send(MaiConversationCommand command, QList<QImage> images) {
    auto input = std::get<MaiConversationSend>(std::move(command.body));
    const auto request = command.requestId;
    if (!input.attachmentIds.empty()) return fail(request, "unsupported_attachment");
    auto result = std::make_shared<SendResult>();
    // Use the controller's serial mutation worker for the image copies and
    // admission. Only pixels from this local composer can create new files.
    controller_->mutateOnWorker(
        observation_.get(),
        [session = session_, target = turn_, request, input = std::move(input), images = std::move(images),
         result](MaiAgent& agent) {
            MaiSession selected;
            if (!agent.getSession(session, selected)) return;
            std::vector<std::unique_ptr<QTemporaryFile>> files;
            std::vector<MaiModelImage> media;
            if (!images.isEmpty()) {
                const auto dir = DesktopSessionAttachments::attachmentDirectory(text(selected.directory));
                if (dir.isEmpty()) return;
                for (const auto& image : images) {
                    auto file = std::make_unique<QTemporaryFile>(QDir(dir).filePath("image-XXXXXXXXXXXX.png"));
                    if (!file->open() || !image.save(file.get(), "PNG") || !file->flush() ||
                        QFileInfo(file->fileName()).canonicalPath() != dir)
                        return;
                    media.push_back({file->fileName().toStdString(), "image/png"});
                    files.push_back(std::move(file));
                }
            }
            if (target.empty()) {
                MaiSendPrompt prompt{session, input.text, std::move(media), {}, input.quotedMessageId};
                prompt.expectedDirectory = selected.directory;
                auto started = agent.submitPrompt(prompt, result->input);
                if (!started) return;
                result->turn = started.value();
            } else {
                MaiSteerPrompt steer{session, target, request, input.text, std::move(media), {}, input.quotedMessageId};
                steer.expectedDirectory = selected.directory;
                auto stored = agent.submit(steer);
                if (!stored) return;
                result->turn = target;
                result->input = stored.value();
            }
            for (auto& file : files) file->setAutoRemove(false);
        },
        [this, result, request] {
            if (result->input.empty()) return fail(request, "input_not_accepted");
            turn_ = result->turn;
            publish(MaiConversationInputTurn{request, turn_});
            publish(MaiConversationInputReceipt{request, result->input});
        });
}

AgentSessionTaskDialog::Request DesktopMaiAgentConversationSource::bindSessionTasks(std::function<void()> changed) {
    if (!observation_ || !controller_) return {};
    connect(controller_, &AgentController::sessionTaskCreated, observation_.get(),
            [session = text(session_), changed = std::move(changed)](const QString& owner) {
                if (owner == session && changed) changed();
            });
    return [scope = QPointer(observation_.get()), owner = controller_, session = text(session_)](
               const QJsonObject& request, AgentSessionTaskDialog::Completion done) {
        if (!scope || !owner) return;
        owner->manageSessionTasks(session, request, scope, std::move(done));
    };
}

void bindMaiAgentConversation(ConversationSourceView& view, AgentController& controller, const std::string& account,
                              const std::string& session) {
    view.setSource(std::make_shared<DesktopMaiAgentConversationSource>(controller, account, session),
                   {"maiagent", account, session});
}

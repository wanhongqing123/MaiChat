#include "ui/ConversationSourceView.h"
#include "ui/ConversationProtocolPresentation.h"
#include "ui/ComposerTextEdit.h"
#include "ui/UiZoom.h"
#include "markdown/MarkdownView.h"
#include <QVBoxLayout>
#include <QHBoxLayout>
#include <QLabel>
#include <QPushButton>
#include <QLineEdit>
#include <QComboBox>
#include <QGroupBox>
#include <QPointer>
#include <QDateTime>
#include <QScrollBar>
#include <QScrollArea>
#include <QUuid>
#include <QThread>
#include <QEvent>
#include <QSet>
#include <QKeyEvent>
#include <QInputMethodEvent>
#include <QMimeData>
#include <mutex>
#include <unordered_map>
#include <unordered_set>
#include <map>
#include <tuple>

namespace {
QString text(const std::string& value) {
    return QString::fromUtf8(value.data(), qsizetype(value.size()));
}
std::string bytes(const QString& value) {
    const auto utf8 = value.toUtf8();
    return {utf8.constData(), std::size_t(utf8.size())};
}
QString rowKey(const std::string& message, const std::string& part) {
    // Part IDs are backend-local. Length-prefix the original message identity
    // so two messages may safely use the same part ID without sharing a row.
    return QString::number(message.size()) + QLatin1Char(':') + text(message) + text(part);
}
ConversationToolPresentation toolPresentation(const MaiConversationMessage& message, const MaiConversationPart& part) {
    ConversationToolPresentation tool;
    tool.messageId = text(message.id);
    tool.partId = text(part.id);
    tool.toolName = text(part.toolName);
    tool.displayName = part.toolName == "exec_command" || part.toolName == "write_stdin" ? QStringLiteral("Shell")
                                                                                         : text(part.toolName);
    switch (part.toolState) {
        case MaiConversationToolState::Pending: tool.state = "pending"; break;
        case MaiConversationToolState::Running: tool.state = "running"; break;
        case MaiConversationToolState::Completed: tool.state = "completed"; break;
        case MaiConversationToolState::Failed: tool.state = "failed"; break;
        case MaiConversationToolState::Canceled: tool.state = "canceled"; break;
        default: tool.state = "unknown"; break;
    }
    return tool;
}
}  // namespace
struct ConversationSourceView::State {
    struct Delivery {
        std::mutex mutex;
        ConversationSourceView* owner = nullptr;
    };
    std::shared_ptr<Delivery> delivery = std::make_shared<Delivery>();
    std::shared_ptr<MaiConversationSource> source;
    MaiConversationBinding binding;
    MaiConversationScope scope;
    MaiConversationCapabilities capabilities;
    ConversationMessageView::HostBinder binder;
    QLabel* title = nullptr;
    QLabel* status = nullptr;
    MarkdownView* timeline = nullptr;
    ComposerTextEdit* editor = nullptr;
    QPushButton* send = nullptr;
    QPushButton* stop = nullptr;
    QPushButton* older = nullptr;
    QVBoxLayout* questions = nullptr;
    QScrollArea* controls = nullptr;
    QHash<QString, QPointer<QWidget>> questionRows;
    QHash<QString, QPointer<QPushButton>> pendingQuestions;
    QHash<QString, QPointer<ConversationMessageView>> approvalRows;
    QHash<QString, QString> pendingApprovals;
    QSet<QString> standaloneApprovals;
    QHash<QString, QPointer<ConversationMessageView>> rows;
    QStringList order;
    std::unordered_map<std::string, MaiConversationMessage> messages;
    std::unordered_set<std::string> liveMessages;
    std::string cursor, pendingInput, pendingHistory;
    QString pendingDraft;
    bool composing = false;
    bool running = false;
    std::string activeTurn;
    std::map<std::tuple<std::string, std::string, std::string>, QString> drafts;
};
ConversationSourceView::ConversationSourceView(QWidget* parent) : QWidget(parent), state_(std::make_unique<State>()) {
    state_->delivery->owner = this;
    setObjectName(QStringLiteral("conversationSourceView"));
    setProperty("conversationSourceSurface", true);
    UiZoom::setStyle(this, QStringLiteral("QWidget[conversationSourceSurface=\"true\"]{background:#ffffff;}"));
    auto* layout = new QVBoxLayout(this);
    layout->setContentsMargins(0, 0, 0, 0);
    layout->setSpacing(0);
    state_->title = new QLabel(this);
    state_->title->setText(QStringLiteral("Codex"));
    state_->title->setFixedHeight(UiZoom::s(54));
    UiZoom::setStyle(state_->title, QStringLiteral("QLabel{padding:0 28px;border-bottom:1px solid #dedede;}"));
    UiZoom::setFont(state_->title, UiZoom::TextRole::Body, state_->title->font());
    layout->addWidget(state_->title);
    state_->older = new QPushButton(tr("加载更早消息"), this);
    state_->older->hide();
    layout->addWidget(state_->older);
    state_->timeline = new MarkdownView(this);
    auto theme = MarkdownTheme::standard(UiZoom::markdownScale(), UiZoom::fontFamilies().first());
    theme.viewMargin = ConversationMessageView::timelineHorizontalInset();
    state_->timeline->setTheme(theme);
    state_->timeline->viewport()->installEventFilter(this);
    layout->addWidget(state_->timeline, 1);
    ConversationMessageView::bindTimelineDividers(*state_->timeline);
    state_->controls = new QScrollArea(this);
    state_->controls->setWidgetResizable(true);
    state_->controls->setFrameShape(QFrame::NoFrame);
    state_->controls->setMaximumHeight(UiZoom::s(280));
    auto* controlsHost = new QWidget(state_->controls);
    state_->questions = new QVBoxLayout(controlsHost);
    state_->controls->setWidget(controlsHost);
    state_->controls->hide();
    layout->addWidget(state_->controls);
    state_->status = new QLabel(this);
    state_->status->setWordWrap(true);
    layout->addWidget(state_->status);
    auto* composer = new QWidget(this);
    auto* composerLayout = new QVBoxLayout(composer);
    composerLayout->setContentsMargins(UiZoom::s(12), UiZoom::s(2), UiZoom::s(12), UiZoom::s(8));
    state_->editor = new ComposerTextEdit(composer);
    state_->editor->setObjectName("conversationSourceComposer");
    state_->editor->installEventFilter(this);
    state_->editor->setPlaceholderText(tr("交给它做点什么…"));
    state_->editor->setFixedHeight(UiZoom::s(128));
    UiZoom::setFont(state_->editor, UiZoom::TextRole::Body, state_->editor->font());
    UiZoom::setStyle(state_->editor,
                     QStringLiteral("QTextEdit{border:1px solid #d4d4d4;border-radius:14px;background:#ffffff;"
                                    "color:#171717;padding:10px 52px 10px 13px;}"
                                    "QTextEdit:focus{border-color:#b3b3b3;}"));
    composerLayout->addWidget(state_->editor);
    layout->addWidget(composer);
    state_->stop = new QPushButton(QStringLiteral("■"), state_->editor);
    state_->stop->setAccessibleName(tr("停止当前任务"));
    state_->stop->setToolTip(tr("停止当前任务"));
    state_->stop->setFixedSize(UiZoom::s(36), UiZoom::s(36));
    UiZoom::setStyle(
        state_->stop,
        QStringLiteral("QPushButton{background:#f5f5f5;border:1px solid #d4d4d4;border-radius:18px;color:#dc2626;}"));
    state_->stop->setEnabled(false);
    state_->stop->hide();
    state_->editor->setLeadingAction(state_->stop);
    state_->send = new QPushButton(QStringLiteral("↑"), state_->editor);
    state_->send->setObjectName("conversationSourceSend");
    state_->send->setAccessibleName(tr("发送"));
    state_->send->setToolTip(tr("发送"));
    state_->send->setFixedSize(UiZoom::s(36), UiZoom::s(36));
    UiZoom::setStyle(
        state_->send,
        QStringLiteral("QPushButton{background:#171717;color:#ffffff;border:0;border-radius:18px;font-size:24px;}"
                       "QPushButton:disabled{background:#d4d4d4;}"));
    state_->send->setEnabled(false);
    state_->editor->setCornerAction(state_->send);
    connect(state_->editor, &QTextEdit::textChanged, this, &ConversationSourceView::refreshComposer);
    state_->editor->setMimeHandler([this](const QMimeData* mime) {
        if (!mime || (!mime->hasUrls() && !mime->hasImage())) return false;
        state_->status->setText(tr("当前对话暂不支持附件"));
        return true;
    });
    connect(state_->send, &QPushButton::clicked, this, &ConversationSourceView::sendText);
    connect(state_->stop, &QPushButton::clicked, this, [this] { dispatch(MaiConversationInterrupt{}); });
    connect(state_->older, &QPushButton::clicked, this,
            [this] { dispatch(MaiConversationHistoryRead{state_->cursor, 40}); });
}
ConversationSourceView::~ConversationSourceView() {
    {
        std::lock_guard<std::mutex> lock(state_->delivery->mutex);
        state_->delivery->owner = nullptr;
    }
    detachSource();
}
bool ConversationSourceView::eventFilter(QObject* watched, QEvent* event) {
    if (watched == state_->editor) {
        if (event->type() == QEvent::InputMethod)
            state_->composing = !static_cast<QInputMethodEvent*>(event)->preeditString().isEmpty();
        if (event->type() == QEvent::KeyPress) {
            auto* key = static_cast<QKeyEvent*>(event);
            if (!state_->composing && (key->key() == Qt::Key_Return || key->key() == Qt::Key_Enter) &&
                key->modifiers() == Qt::NoModifier) {
                sendText();
                return true;
            }
        }
    }
    if (watched == state_->timeline->viewport() && event->type() == QEvent::Resize) {
        const int width =
            qMax(1, state_->timeline->viewport()->width() - 2 * ConversationMessageView::timelineHorizontalInset());
        state_->timeline->beginBatchUpdates();
        for (const auto& row : state_->rows)
            if (row) row->setAvailableWidth(width);
        state_->timeline->endBatchUpdates();
    }
    return QWidget::eventFilter(watched, event);
}
void ConversationSourceView::refreshComposer() {
    state_->send->setEnabled(state_->source && state_->capabilities.send && state_->pendingInput.empty() &&
                             !state_->editor->toPlainText().trimmed().isEmpty());
    const bool stopping =
        state_->source && state_->capabilities.interrupt && (state_->running || !state_->pendingInput.empty());
    state_->stop->setEnabled(stopping);
    state_->stop->setVisible(stopping);
}
void ConversationSourceView::applyActivity(const MaiConversationActivity& activity) {
    if (activity.running) {
        state_->activeTurn = activity.turnId;
        state_->running = true;
    } else if (state_->activeTurn.empty() || state_->activeTurn == activity.turnId) {
        state_->running = false;
    }
    refreshComposer();
}
void ConversationSourceView::removeMessage(const std::string& id) {
    state_->liveMessages.insert(id);
    const auto found = state_->messages.find(id);
    if (found == state_->messages.end()) return;
    for (const auto& part : found->second.parts) {
        const auto key = rowKey(found->second.id, part.id);
        if (auto row = state_->rows.take(key)) row->hide();
        state_->timeline->removeItem(key);
        state_->order.removeAll(key);
    }
    state_->messages.erase(found);
}
void ConversationSourceView::setTitle(const QString& title) {
    state_->title->setText(title);
}
MaiConversationIdentity ConversationSourceView::identity() const {
    return state_->scope.identity;
}
void ConversationSourceView::setConversationHostBinder(ConversationMessageView::HostBinder binder) {
    state_->binder = std::move(binder);
}
void ConversationSourceView::detachSource() {
    if (state_->source) {
        const auto& identity = state_->scope.identity;
        state_->drafts[{identity.backendId, identity.accountId, identity.conversationId}] =
            state_->editor->toPlainText();
        while (state_->drafts.size() > 8) state_->drafts.erase(state_->drafts.begin());
    }
    state_->binding.invalidate();
    if (state_->source) state_->source->close();
    state_->source.reset();
    for (const auto& row : state_->questionRows)
        if (row) delete row;
    state_->questionRows.clear();
    state_->pendingQuestions.clear();
    const auto approvals = state_->approvalRows.keys();
    for (const auto& id : approvals) closeApproval(bytes(id));
    state_->pendingApprovals.clear();
    refreshLiveControls();
    state_->send->setEnabled(false);
    state_->stop->setEnabled(false);
    state_->stop->hide();
}
void ConversationSourceView::setSource(std::shared_ptr<MaiConversationSource> source,
                                       MaiConversationIdentity identity) {
    Q_ASSERT(thread() == QThread::currentThread());
    detachSource();
    for (const auto& key : state_->order) state_->timeline->removeItem(key);
    state_->order.clear();
    state_->rows.clear();
    state_->messages.clear();
    state_->liveMessages.clear();
    for (const auto& row : state_->questionRows)
        if (row) delete row;
    state_->questionRows.clear();
    state_->pendingQuestions.clear();
    state_->cursor.clear();
    state_->older->hide();
    state_->status->clear();
    state_->pendingInput.clear();
    state_->pendingHistory.clear();
    state_->pendingDraft.clear();
    state_->running = false;
    state_->activeTurn.clear();
    state_->capabilities = {};
    state_->scope = state_->binding.activate(std::move(identity));
    state_->source = std::move(source);
    const auto& selected = state_->scope.identity;
    state_->editor->setPlainText(state_->drafts[{selected.backendId, selected.accountId, selected.conversationId}]);
    if (!state_->source) return;
    auto delivery = state_->delivery;
    state_->source->open(state_->scope, [delivery](MaiConversationEvent event) {
        std::lock_guard<std::mutex> lock(delivery->mutex);
        auto* owner = delivery->owner;
        if (!owner) return;
        QMetaObject::invokeMethod(
            owner, [owner, event = std::move(event)]() mutable { owner->receive(std::move(event)); },
            Qt::QueuedConnection);
    });
}
std::string ConversationSourceView::dispatch(MaiConversationCommandBody body) {
    if (!state_->source) return {};
    const bool history = std::holds_alternative<MaiConversationHistoryRead>(body);
    if (history && !state_->pendingHistory.empty()) return {};
    const auto request = bytes(QUuid::createUuid().toString(QUuid::WithoutBraces));
    if (history) {
        state_->pendingHistory = request;
        state_->older->setEnabled(false);
    }
    state_->source->dispatch({state_->scope, request, std::move(body)});
    return request;
}
void ConversationSourceView::sendText() {
    if (!state_->source || !state_->capabilities.send || !state_->pendingInput.empty()) return;
    const auto value = state_->editor->toPlainText();
    if (value.trimmed().isEmpty()) return;
    state_->pendingInput = bytes(QUuid::createUuid().toString(QUuid::WithoutBraces));
    state_->pendingDraft = value;
    // Submission uses the existing button/draft state. A transient global
    // sending label would flash before the original Core input receipt.
    state_->status->clear();
    refreshComposer();
    state_->source->dispatch({state_->scope, state_->pendingInput, MaiConversationSend{bytes(value), {}, {}}});
}
void ConversationSourceView::upsert(const MaiConversationMessage& message, bool fromHistory) {
    // A store read can finish after a newer live event. History fills missing
    // rows; it cannot rewind the current scope's already observed live body.
    if (fromHistory && state_->liveMessages.count(message.id)) return;
    if (!fromHistory) state_->liveMessages.insert(message.id);
    state_->messages[message.id] = message;
    for (const auto& part : message.parts) {
        if (part.kind != MaiConversationPartKind::Text && part.kind != MaiConversationPartKind::Tool) continue;
        const auto key = rowKey(message.id, part.id);
        auto row = state_->rows.value(key);
        const auto timestamp = message.createdMillis > 0
                                   ? QDateTime::fromMSecsSinceEpoch(message.createdMillis).toString("HH:mm")
                                   : QString();
        if (!row) {
            auto presentation = conversationProtocolPresentation(message, &part, {}, timestamp);
            presentation.availableWidth =
                qMax(1, state_->timeline->viewport()->width() - 2 * ConversationMessageView::timelineHorizontalInset());
            if (part.kind == MaiConversationPartKind::Tool) {
                presentation.tool = toolPresentation(message, part);
            }
            ConversationMessageView::Actions actions;
            const auto scope = state_->scope;
            QPointer<ConversationSourceView> owner(this);
            actions.isCurrent = [owner, scope] { return owner && owner->state_->binding.accepts(scope); };
            row = new ConversationMessageView(std::move(presentation), actions);
            if (state_->binder && part.kind == MaiConversationPartKind::Text) {
                const auto messageId = message.id;
                const auto partId = part.id;
                state_->binder(row, std::move(actions), [owner, scope, messageId, partId](auto complete) {
                    if (!owner || !owner->state_->binding.accepts(scope)) {
                        complete({}, QStringLiteral("source_changed"));
                        return;
                    }
                    const auto found = owner->state_->messages.find(messageId);
                    if (found == owner->state_->messages.end()) {
                        complete({}, QStringLiteral("source_unavailable"));
                        return;
                    }
                    for (const auto& fragment : found->second.parts)
                        if (fragment.id == partId) {
                            auto value = conversationProtocolPresentation(found->second, &fragment);
                            complete(std::move(value.message), {});
                            return;
                        }
                    complete({}, QStringLiteral("source_unavailable"));
                });
            }
            state_->rows.insert(key, row);
            state_->order.push_back(key);
            state_->timeline->addWidget(key, row);
        } else if (part.kind == MaiConversationPartKind::Text) {
            row->updateText(text(part.text));
            row->setTimestamp(timestamp);
        } else if (part.kind == MaiConversationPartKind::Tool) {
            row->updateToolPresentation(toolPresentation(message, part));
        }
    }
}
void ConversationSourceView::closeApproval(const std::string& id) {
    const auto key = text(id);
    if (auto row = state_->approvalRows.take(key)) {
        if (state_->standaloneApprovals.remove(key))
            delete row;
        else
            row->updatePermission(std::nullopt);
    }
    for (auto it = state_->pendingApprovals.begin(); it != state_->pendingApprovals.end();)
        if (it.value() == key)
            it = state_->pendingApprovals.erase(it);
        else
            ++it;
    refreshLiveControls();
}
void ConversationSourceView::refreshLiveControls() {
    state_->controls->setVisible(!state_->questionRows.isEmpty() || !state_->standaloneApprovals.isEmpty());
}
void ConversationSourceView::showApproval(const MaiConversationApproval& approval) {
    if (!state_->capabilities.approvals) return;
    const auto id = text(approval.permissionId);
    if (state_->approvalRows.value(id)) return;
    ConversationMessageView::Permission permission;
    permission.targetId = id;
    permission.description = text(approval.title) + QLatin1Char('\n') + text(approval.summary);
    for (const auto& choice : approval.choices) {
        const auto kind = choice.kind == MaiConversationPermissionChoiceKind::Approve
                              ? ConversationMessageView::PermissionChoiceKind::Approve
                          : choice.kind == MaiConversationPermissionChoiceKind::Remember
                              ? ConversationMessageView::PermissionChoiceKind::Remember
                              : ConversationMessageView::PermissionChoiceKind::Reject;
        permission.choices.push_back({kind, text(choice.key), text(choice.title)});
    }
    const auto scope = state_->scope;
    QPointer<ConversationSourceView> owner(this);
    ConversationMessageView::Actions actions;
    actions.isCurrent = [owner, scope] { return owner && owner->state_->binding.accepts(scope); };
    actions.decidePermission = [owner, scope, id](const auto& decision) {
        if (!owner || !owner->state_->binding.accepts(scope) || decision.targetId != id) return;
        const auto row = owner->state_->approvalRows.value(id);
        if (!row) return;
        row->setPermissionState(ConversationMessageView::ApprovalState::Sending);
        const auto request = owner->dispatch(MaiConversationPermissionDecision{bytes(id), bytes(decision.choiceKey)});
        if (request.empty())
            row->setPermissionState(ConversationMessageView::ApprovalState::Available);
        else
            owner->state_->pendingApprovals.insert(text(request), id);
    };
    auto row = state_->rows.value(rowKey(approval.messageId, approval.partId));
    if (row && !row->toolPartIds().contains(text(approval.partId))) row = nullptr;
    if (row) {
        row->updateActions(std::move(actions));  // Real permission composition change, not streamed metadata.
        row->updatePermission(std::move(permission));
    } else {
        // A live control is not another backend message. Empty message/fragment
        // IDs intentionally keep this outside timeline identity and forwarding.
        ConversationMessageView::Presentation presentation;
        presentation.message.id.clear();
        presentation.message.direction = RemoteIMMessageDirection::Incoming;
        presentation.permission = std::move(permission);
        presentation.availableWidth = qMax(1, width() - 24);
        row = new ConversationMessageView(std::move(presentation), std::move(actions));
        state_->standaloneApprovals.insert(id);
        state_->questions->addWidget(row);
    }
    state_->approvalRows.insert(id, row);
    refreshLiveControls();
}
void ConversationSourceView::showQuestion(const MaiConversationQuestion& question) {
    if (!state_->capabilities.questions) return;
    const auto id = text(question.questionId);
    if (state_->questionRows.value(id)) return;
    auto* box = new QGroupBox(tr("需要你的回答"), this);
    auto* form = new QVBoxLayout(box);
    struct Input {
        QPointer<QComboBox> choices;
        QPointer<QLineEdit> text;
    };
    auto inputs = std::make_shared<QVector<Input>>();
    for (const auto& field : question.fields) {
        auto* label = new QLabel(text(field.prompt), box);
        label->setWordWrap(true);
        label->setTextFormat(Qt::PlainText);
        form->addWidget(label);
        Input input;
        if (!field.options.empty()) {
            input.choices = new QComboBox(box);
            for (const auto& option : field.options) {
                input.choices->addItem(text(option.label));
                input.choices->setItemData(input.choices->count() - 1, text(option.description), Qt::ToolTipRole);
            }
            if (field.allowOther) input.choices->addItem(tr("其他"));
            form->addWidget(input.choices);
        }
        if (field.options.empty() || field.allowOther) {
            input.text = new QLineEdit(box);
            if (field.secret) input.text->setEchoMode(QLineEdit::Password);
            form->addWidget(input.text);
            if (input.choices) {
                input.text->setEnabled(false);
                const auto otherIndex = int(field.options.size());
                connect(input.choices, &QComboBox::currentIndexChanged, input.text,
                        [editor = input.text, otherIndex](int index) {
                            if (editor) editor->setEnabled(index == otherIndex);
                        });
            }
        }
        inputs->push_back(input);
    }
    auto* answer = new QPushButton(tr("提交回答"), box);
    form->addWidget(answer);
    const auto scope = state_->scope;
    connect(answer, &QPushButton::clicked, this, [this, scope, question, inputs, answer] {
        if (!state_->binding.accepts(scope) || !state_->questionRows.value(text(question.questionId))) return;
        MaiConversationQuestionAnswer response;
        response.questionId = question.questionId;
        for (const auto& input : *inputs) {
            const auto value = input.text && input.text->isEnabled() ? input.text->text()
                               : input.choices                       ? input.choices->currentText()
                                                                     : QString();
            response.answers.push_back({bytes(value)});
        }
        answer->setEnabled(false);
        const auto request = dispatch(std::move(response));
        if (!request.empty())
            state_->pendingQuestions.insert(text(request), answer);
        else
            answer->setEnabled(true);
    });
    state_->questionRows.insert(id, box);
    state_->questions->addWidget(box);
    refreshLiveControls();
}
void ConversationSourceView::receive(MaiConversationEvent event) {
    if (!state_->binding.deliver(event)) return;
    if (const auto* caps = std::get_if<MaiConversationCapabilities>(&event.body)) {
        const bool first = !state_->capabilities.history && caps->history;
        state_->capabilities = *caps;
        refreshComposer();
        if (first) dispatch(MaiConversationHistoryRead{{}, 40});
    } else if (const auto* message = std::get_if<MaiConversationMessage>(&event.body)) {
        upsert(*message);
    } else if (const auto* removed = std::get_if<MaiConversationMessageRemoved>(&event.body)) {
        removeMessage(removed->messageId);
    } else if (const auto* snapshot = std::get_if<MaiConversationLiveSnapshot>(&event.body)) {
        state_->timeline->beginBatchUpdates();
        for (const auto& id : snapshot->removedMessageIds) removeMessage(id);
        for (const auto& message : snapshot->messages) upsert(message);
        state_->timeline->endBatchUpdates();
        applyActivity(snapshot->activity);
    } else if (const auto* activity = std::get_if<MaiConversationActivity>(&event.body)) {
        applyActivity(*activity);
    } else if (const auto* delta = std::get_if<MaiConversationTextDelta>(&event.body)) {
        auto found = state_->messages.find(delta->messageId);
        if (found == state_->messages.end()) return;
        for (auto& part : found->second.parts)
            if (part.id == delta->partId) {
                part.text += delta->text;
                break;
            }
        upsert(found->second);
    } else if (const auto* page = std::get_if<MaiConversationHistoryResult>(&event.body)) {
        if (page->requestId != state_->pendingHistory) return;
        state_->pendingHistory.clear();
        state_->older->setEnabled(true);
        const auto anchor = state_->order.isEmpty() ? QString() : state_->order.front();
        const auto previous = state_->order;
        state_->timeline->beginBatchUpdates();
        QStringList older;
        for (const auto& message : page->messages) {
            upsert(message, true);
            for (const auto& part : message.parts) {
                const auto key = rowKey(message.id, part.id);
                if (state_->rows.value(key) && !previous.contains(key)) older.push_back(key);
            }
        }
        if (!anchor.isEmpty())
            for (const auto& key : older) state_->timeline->moveItemBefore(key, anchor);
        for (const auto& key : older) state_->order.removeAll(key);
        state_->order = older + state_->order;
        state_->timeline->endBatchUpdates();
        state_->cursor = page->nextCursor;
        state_->older->setVisible(page->hasMore);
    } else if (const auto* receipt = std::get_if<MaiConversationInputReceipt>(&event.body)) {
        if (receipt->requestId == state_->pendingInput) {
            if (state_->editor->toPlainText() == state_->pendingDraft) state_->editor->clear();
            state_->pendingInput.clear();
            state_->status->clear();
            state_->running = true;
            refreshComposer();
        }
    } else if (const auto* approval = std::get_if<MaiConversationApproval>(&event.body)) {
        showApproval(*approval);
    } else if (const auto* removed = std::get_if<MaiConversationApprovalRemoved>(&event.body)) {
        closeApproval(removed->permissionId);
    } else if (const auto* question = std::get_if<MaiConversationQuestion>(&event.body)) {
        showQuestion(*question);
    } else if (const auto* closed = std::get_if<MaiConversationQuestionRemoved>(&event.body)) {
        if (auto row = state_->questionRows.take(text(closed->questionId))) delete row;
        for (auto it = state_->pendingQuestions.begin(); it != state_->pendingQuestions.end();)
            if (!it.value())
                it = state_->pendingQuestions.erase(it);
            else
                ++it;
        refreshLiveControls();
    } else if (const auto* outcome = std::get_if<MaiConversationTurnOutcome>(&event.body)) {
        applyActivity({outcome->turnId, false});
        if (outcome->state == MaiConversationTurnState::Failed) state_->status->setText(tr("本次任务失败，请重试"));
        emit turnFinished();
    } else if (const auto* failure = std::get_if<MaiConversationFailure>(&event.body)) {
        const auto approval = state_->pendingApprovals.take(text(failure->requestId));
        if (auto row = state_->approvalRows.value(approval))
            row->setPermissionState(ConversationMessageView::ApprovalState::Available);
        if (!state_->pendingHistory.empty() && failure->requestId == state_->pendingHistory) {
            state_->pendingHistory.clear();
            state_->older->setEnabled(true);
            state_->older->show();
        }
        if (auto answer = state_->pendingQuestions.take(text(failure->requestId))) answer->setEnabled(true);
        if (failure->code == "source_resync_required") {
            state_->pendingInput.clear();
            state_->capabilities.send = false;
            state_->send->setEnabled(false);
            // A lost transcript must still permit an explicit session Stop.
            // No completion is inferred from successfully queuing that request.
            state_->stop->setEnabled(state_->capabilities.interrupt);
            state_->stop->setVisible(state_->capabilities.interrupt);
        }
        if (failure->requestId == state_->pendingInput) {
            state_->pendingInput.clear();
            refreshComposer();
        }
        state_->status->setText(tr("操作未完成，请重试"));
        emit sourceError(text(failure->code));
    }
}

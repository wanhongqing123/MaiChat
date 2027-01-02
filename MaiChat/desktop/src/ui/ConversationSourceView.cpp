#include "model/ConversationAttachment.h"
#include "agent/DesktopTextCapsule.h"
#include <QDialog>
#include <QDialogButtonBox>
#include <QListWidget>
#include "agent/DesktopConversationToolState.h"
#include "ui/ConversationSourceView.h"
#include "ui/CodexStatus.h"
#include <QAction>
#include "ui/ConversationHistoryTrigger.h"
#include "MaiTimelinePage.h"
#include "ui/ConversationProtocolPresentation.h"
#include "ui/ComposerTextEdit.h"
#include "ui/ComposerDictation.h"
#include "ui/ConversationImageInput.h"
#include "ui/ConversationTaskSource.h"
#include "agent/AgentTaskButton.h"
#include "ui/DraftAttachmentStrip.h"
#include "ui/DesktopRasterImage.h"
#include <QFutureWatcher>
#include <QBuffer>
#include <QDir>
#include <QFileInfo>
#include <QMimeDatabase>
#include <QtConcurrent/QtConcurrentRun>
#include <QUrl>
#include <QPixmap>
#include "ui/ComposerResizeSplitter.h"
#include "ui/CreatorSurface.h"
#include "model/RemoteIMToolCardPresentation.h"
#include "agent/AgentToolGroupWidget.h"
#include "agent/AgentToolDetailRow.h"
#include "ui/MessageContextMenu.h"
#include <QStackedLayout>
#include "ui/ConversationActivityLine.h"
#include "ui/UiZoom.h"
#include "ui/ComposerQuote.h"
#include "markdown/MarkdownView.h"
#include <QVBoxLayout>
#include <QHBoxLayout>
#include <QLabel>
#include <QProgressBar>
#include <QPushButton>
#include <QLineEdit>
#include <QSignalBlocker>
#include <QPointer>
#include <QDateTime>
#include <QScrollBar>
#include <QScrollArea>
#include <QScreen>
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
#include <utility>
#include <algorithm>
#include <optional>

namespace {
// QScrollArea caches the initial child size. The approval row grows when
// decisions stack, so follow the live height cap instead of the first layout.
class ApprovalScrollArea final : public QScrollArea {
  public:
    using QScrollArea::QScrollArea;
    QSize sizeHint() const override {
        return {QScrollArea::sizeHint().width(), maximumHeight()};
    }
};

constexpr unsigned kHistorySlots = 40;

// Only contiguous tool-only messages with a real turn share a slot. Mixed
// text/tool messages keep their own logical message boundary.
std::optional<std::string> historyGroup(const MaiConversationMessage& message) {
    if (message.turnId.empty() || message.parts.empty() || message.quote ||
        !std::all_of(message.parts.begin(), message.parts.end(), [](const auto& part) {
            return part.kind == MaiConversationPartKind::Tool;
        })) return {};
    return message.turnId;
}

struct HistoryBatch {
    MaiTimelinePage<std::string> counter{kHistorySlots};
    std::vector<MaiConversationMessage> newestFirst;
    std::unordered_set<std::string> cursors;
    std::unordered_set<std::string> ids;
    void reset() { *this = HistoryBatch{}; }
};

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
// Host tools without paged fields must not render the four blank Shell sections.
// The search item carries a short display value, never the raw result payload.
void setHostToolPreview(ConversationToolPresentation& tool, const MaiConversationPart& part) {
    for (auto field : {ConversationToolField::Input, ConversationToolField::WorkingDirectory,
                       ConversationToolField::Output, ConversationToolField::Error})
        tool.fields[field].visible = false;
    if (tool.toolName == "webSearch") {
        tool.displayName = QObject::tr("网页搜索");
        tool.note = part.text.empty() ? QObject::tr("宿主未提供搜索内容") : text(part.text);
    } else if (!part.text.empty() && tool.toolName != "commandExecution") {
        tool.displayName = text(part.text) + QStringLiteral(" · ") + tool.toolName;
        tool.note = QObject::tr("调用参数和结果已隐藏");
    } else {
        tool.note = QObject::tr("宿主未提供此工具的详细信息");
    }
}

ConversationToolPresentation toolPresentation(const MaiConversationMessage& message, const MaiConversationPart& part) {
    ConversationToolPresentation tool;
    tool.messageId = text(message.id);
    tool.partId = text(part.id);
    tool.toolName = text(part.toolName);
    tool.detailSummary = conversationExecutionSummary(part.durationMillis, part.exitCode);
    tool.displayName = part.toolName == "exec_command" || part.toolName == "write_stdin" ? QStringLiteral("Shell")
                                                                                         : text(part.toolName);
    if (tool.toolName == "commandExecution") tool.displayName = text(part.text);
    tool.state = desktopConversationToolState(part.toolState);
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
    QLabel* context = nullptr;
    QProgressBar* usageBar = nullptr;
    qint64 taskStarted = 0;
    std::string modelFailure;
    QPointer<QLabel> turnNotice;
    QLabel* status = nullptr;
    QPushButton* more = nullptr;
    QFrame* panel = nullptr;
    std::vector<MaiConversationModelOption> catalog;
    QPushButton* provider = nullptr;
    QLabel* providerValue = nullptr;
    QWidget* providerOptions = nullptr;
    QString activeProvider, activeModelTitle, activeEffortTitle, contextSummary;
    QPushButton* capsule = nullptr;
    QPushButton* clear = nullptr;
    QString clearingThread;
    QHash<QWidget*, QFrame*> dividers;
    QPushButton* model = nullptr;
    QPushButton* effort = nullptr;
    QLabel* modelValue = nullptr;
    QLabel* effortValue = nullptr;
    QWidget* modelOptions = nullptr;
    QScrollArea* modelScroll = nullptr;
    QWidget* effortOptions = nullptr;
    QWidget* welcome = nullptr;
    QStackedLayout* layers = nullptr;
    QString sourceTitle;
    QAction* attach = nullptr;
    MaiConversationModelState modelState;
    std::string pendingModel;
    QPushButton* connectorPermission = nullptr;
    QWidget* connectorPermissionOptions = nullptr;
    QLabel* connectorPermissionValue = nullptr;
    QPushButton* mode = nullptr;
    QWidget* modeOptions = nullptr;
    QLabel* modeValue = nullptr;
    QPushButton* policy = nullptr;
    AgentTaskButton* tasks = nullptr;
    AgentSessionTaskDialog::Request taskRequest;
    QPointer<AgentSessionTaskDialog> taskDialog;
    QWidget* policyOptions = nullptr;
    QLabel* policyValue = nullptr;
    std::optional<MaiConversationPermissionPolicy> currentPolicy;
    bool hostPolicyKnown = false;
    std::string pendingPolicy;
    MarkdownView* timeline = nullptr;
    ComposerTextEdit* editor = nullptr;
    QPushButton* send = nullptr;
    QPushButton* stop = nullptr;
    QPushButton* older = nullptr;
    ConversationHistoryTrigger* historyTrigger = nullptr;
    bool hasMore = false;
    QVBoxLayout* questions = nullptr;
    QScrollArea* controls = nullptr;
    // Only live source events can bind replies. A rendered history row
    // (including a retained question) can never bind a new answer.
    QList<MaiConversationQuestion> prompts;
    std::vector<std::vector<std::string>> answers;
    QString savedDraft, placeholder;
    std::string pendingAnswer, pendingStop;
    QLineEdit* secret = nullptr;
    QHash<QString, QPointer<ConversationMessageView>> approvalRows;
    QHash<QString, QString> pendingApprovals;
    QSet<QString> standaloneApprovals;
    QHash<QString, QPointer<ConversationMessageView>> rows;
    struct ToolState {
        ConversationToolPresentation presentation;
        QMap<ConversationToolField, std::string> cursors;
        QSet<ConversationToolField> pending;
        MaiConversationToolState status = MaiConversationToolState::Unknown;
    };
    QHash<QString, ToolState> tools;
    QHash<QString, ConversationToolFieldRequest> toolRequests;
    using PageKey = std::tuple<std::string, std::string, std::string>;
    struct ToolGroup {
        QPointer<AgentToolGroupWidget> header;
        QStringList members;
    };
    QHash<QString, ToolGroup> groups;
    struct RetainedPage {
        QHash<QString, ToolGroup> groups;
        std::shared_ptr<MarkdownView::PageState> page;
        QHash<QString, QPointer<ConversationMessageView>> rows;
        QStringList order;
        std::unordered_map<std::string, MaiConversationMessage> messages;
        QHash<QString, ToolState> tools;
        std::string cursor;
        std::vector<MaiConversationMessage> remainder;
        bool hasMore = false;
        qint64 retainedMillis = 0;
        quint64 serial = 0;
        quint64 cost = 0;
    };
    std::map<PageKey, RetainedPage> pages;
    quint64 pageSerial = 0;
    bool restoringHistory = false;
    // Keys already on screen before this activation's live events arrived.
    QSet<QString> restoredKeys;
    QStringList order;
    std::unordered_map<std::string, MaiConversationMessage> messages;
    std::unordered_set<std::string> liveMessages;
    std::string cursor, pendingInput, pendingHistory;
    // A submission receipt can precede the first visible input part.
    bool awaitingPromptRow = false;
    std::string promptRowId;
    HistoryBatch history;
    std::vector<MaiConversationMessage> remainder;
    QString pendingDraft;
    QStringList inputPreviewKeys, failedPreviewKeys, retryPreviewKeys;
    quint64 retryAttachmentRevision = 0;
    // A receipt can unlock the next send before the matching message is rendered.
    // Keep these rows scoped to the open page, outside history and sync.
    QHash<QString, QStringList> receivedPreviews;
    bool draftMode = false;
    QString firstText, firstModel;
    bool composing = false;
    bool running = false;
    std::string activeTurn;
    // Command admission and Core events arrive independently. These IDs belong
    // only to the single outstanding submission, never to another retained page.
    std::string pendingInputTurn, terminalBeforeBinding;
    struct FileReference {
        QString path;
        QString reference;
    };
    // Keep references and pixels with their original draft. Only the send
    // boundary serializes a path for a local source. The editor owns text.
    struct Attachments {
        QList<QImage> images;
        QList<FileReference> files;
        bool isEmpty() const { return images.isEmpty() && files.isEmpty(); }
        QString withFiles(QString body, bool preview = false) const {
            for (const auto& file : files) {
                if (!body.isEmpty()) body += QLatin1Char('\n');
                body += preview ? QFileInfo(file.path).fileName() : file.reference;
            }
            return body;
        }
    };
    struct Quote {
        std::string id;
        QString excerpt;
    };
    ComposerQuote::Strip quoteStrip{};
    Quote quote, sentQuote;
    struct Draft {
        QString text;
        Attachments attachments;
        Quote quote;
    };
    std::map<PageKey, Draft> drafts;
    Attachments attachments;
    ConnectorCommandButton* commands = nullptr;
    ComposerDictation dictation;
    ConnectorCommandButton::Handler agentCommands;
    DraftAttachmentStrip* attachmentStrip = nullptr;
    std::function<bool(const QString&)> canSendImages;
    std::function<QString()> workspace;
    bool inlineImages = false;
    std::function<QString(const std::string&)> inlineImagePath;
    int loadingFiles = 0;
    quint64 composerGeneration = 0;
    quint64 attachmentRevision = 0, submittedRevision = 0;
    Attachments sentAttachments;
    bool firstSubmission = false;
};
ConversationSourceView::ConversationSourceView(QWidget* parent) : QWidget(parent), state_(std::make_unique<State>()) {
    state_->delivery->owner = this;
    setObjectName(QStringLiteral("conversationSourceView"));
    // Paint the existing themed paper under the transparent resize handle
    // and composer margins, including when embedded in the grey Creator page.
    setAttribute(Qt::WA_StyledBackground);
    setProperty("conversationSourceSurface", true);
    UiZoom::setStyle(this, QStringLiteral("QWidget[conversationSourceSurface=\"true\"]{background:#ffffff;}"));
    auto* layout = new QVBoxLayout(this);
    layout->setContentsMargins(0, 0, 0, 0);
    layout->setSpacing(0);
    auto* header = new QWidget(this);
    header->setObjectName("conversationSourceHeader");
    auto* head = CreatorSurface::header(header);
    head->addSpacing(UiZoom::s(76));
    auto* summary = new QWidget(header);
    summary->setObjectName("agentContextSummary");
    auto* metrics = new QHBoxLayout(summary);
    metrics->setContentsMargins(0, 0, 0, 0);
    metrics->setSpacing(UiZoom::s(7));
    // Keep the local origin next to the provider inside the centered context summary.
    auto* origin = new QLabel(summary);
    CreatorSurface::setSessionOrigin(origin, {});
    metrics->addWidget(origin);
    state_->title = new QLabel(summary);
    state_->title->setObjectName("agentModelProvider");
    state_->title->setTextFormat(Qt::PlainText);
    state_->title->setAlignment(Qt::AlignCenter);
    state_->title->setSizePolicy(QSizePolicy::Maximum, QSizePolicy::Preferred);
    UiZoom::setFont(state_->title, UiZoom::TextRole::Metadata, state_->title->font());
    UiZoom::setStyle(state_->title, "QLabel{color:#525252;background:transparent;border:none;}");
    metrics->addWidget(state_->title);
    state_->usageBar = new QProgressBar(summary);
    state_->usageBar->setObjectName("agentContextUsageBar");
    state_->usageBar->setRange(0, 100);
    state_->usageBar->setFixedSize(UiZoom::s(80), UiZoom::s(5));
    state_->usageBar->setTextVisible(false);
    metrics->addWidget(state_->usageBar);
    state_->context = new QLabel(summary);
    state_->context->setObjectName("agentContextStatus");
    state_->context->setTextFormat(Qt::PlainText);
    UiZoom::setFont(state_->context, UiZoom::TextRole::Detail, state_->context->font());
    state_->context->setSizePolicy(QSizePolicy::Preferred, QSizePolicy::Preferred);
    state_->context->setMinimumWidth(0);
    summary->setSizePolicy(QSizePolicy::Maximum, QSizePolicy::Preferred);
    metrics->addWidget(state_->context);
    head->addStretch(1);
    head->addWidget(summary);
    head->addStretch(1);
    showUsage({});
    auto* right = new QWidget(header);
    right->setFixedWidth(UiZoom::s(76));
    auto* rightRow = new QHBoxLayout(right);
    rightRow->setContentsMargins(0, 0, 0, 0);
    rightRow->setSpacing(UiZoom::s(8));
    rightRow->addStretch();
    state_->tasks = new AgentTaskButton(right);
    state_->tasks->setObjectName("agentTasksButton");
    state_->tasks->setAccessibleName(tr("查看和管理会话定时任务"));
    state_->tasks->setToolTip(state_->tasks->accessibleName());
    rightRow->addWidget(state_->tasks);
    connect(state_->tasks, &QPushButton::clicked, this, [this] {
        if (!state_->taskRequest) return;
        if (state_->taskDialog && state_->taskDialog->isVisible()) {
            state_->taskDialog->openAnchored(state_->tasks);
            return;
        }
        auto* dialog = new AgentSessionTaskDialog(tr("当前会话"), state_->taskRequest, this);
        dialog->setAttribute(Qt::WA_DeleteOnClose);
        state_->taskDialog = dialog;
        connect(dialog, &QDialog::finished, this, [this, dialog](int result) {
            if (state_->taskDialog != dialog) return;
            if (result == AgentSessionTaskDialog::EmptyList) state_->tasks->forgetTasks();
        });
        dialog->openAnchored(state_->tasks);
    });
    state_->more = CreatorSurface::more(right);
    state_->more->setObjectName("conversationSourceMore");
    rightRow->addWidget(state_->more);
    head->addWidget(right);
    layout->addWidget(header);
    auto* panel = new QFrame(this, Qt::Popup | Qt::FramelessWindowHint | Qt::NoDropShadowWindowHint);
    panel->setObjectName("conversationSourceActions");
    state_->panel = panel;
    auto* actions = CreatorSurface::actionPanel(panel);
    const auto divider = [&](QWidget* button) {
        auto* line = new QFrame(panel);
        line->setFixedHeight(1);
        UiZoom::setStyle(line, "QFrame{background:#ededed;border:0;}");
        actions->addWidget(line);
        state_->dividers.insert(button, line);
    };
    const auto section = [&](const QString& id, const QString& name, QLabel** value, QWidget** options) {
        auto* button = CreatorSurface::summary(panel, id, name, tr("未选择"), value);
        actions->addWidget(button);
        *options = new QWidget(panel);
        auto* items = new QVBoxLayout(*options);
        items->setContentsMargins(0, UiZoom::s(4), 0, UiZoom::s(4));
        items->setSpacing(0);
        QWidget* sectionBody = *options;
        if (options == &state_->modelOptions) {
            // Keep the same menu anchored at More, even on a short or zoomed display.
            state_->modelScroll = new QScrollArea(panel);
            state_->modelScroll->setFrameShape(QFrame::NoFrame);
            state_->modelScroll->setWidgetResizable(true);
            state_->modelScroll->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
            state_->modelScroll->setWidget(*options);
            UiZoom::setStyle(state_->modelScroll, "QScrollArea{background:transparent;border:0;}"
                "QScrollArea>QWidget>QWidget{background:transparent;}"
                "QScrollBar:vertical{width:6px;background:transparent;}"
                "QScrollBar::handle:vertical{background:#dedede;border-radius:3px;min-height:24px;}"
                "QScrollBar::add-line:vertical,QScrollBar::sub-line:vertical{height:0;}");
            sectionBody = state_->modelScroll;
        }
        actions->addWidget(sectionBody);
        sectionBody->hide();
        connect(button, &QPushButton::clicked, this, [this, options = sectionBody] {
            const bool expand = options->isHidden();
            if (expand && options == state_->modelScroll) {
                const int available = state_->more->screen()->availableGeometry().height();
                const int reserved = UiZoom::s(state_->catalog.empty() ? 288 : 370);
                const int height = state_->modelOptions->layout()->sizeHint().height();
                state_->modelScroll->setFixedHeight(qMin(height, qMax(UiZoom::s(76), available - reserved)));
                state_->modelScroll->verticalScrollBar()->setValue(0);
            }
            state_->providerOptions->hide();
            state_->modelScroll->hide();
            state_->effortOptions->hide();
            state_->policyOptions->hide();
            state_->modeOptions->hide();
            state_->connectorPermissionOptions->hide();
            options->setVisible(expand);
            CreatorSurface::position(state_->panel, state_->more->isHidden() ? state_->commands : state_->more);
        });
        return button;
    };
    state_->provider = section("conversationProviderPicker", tr("模型提供商"), &state_->providerValue, &state_->providerOptions);
    divider(state_->provider);
    state_->model = section("conversationModelPicker", tr("主模型"), &state_->modelValue, &state_->modelOptions);
    divider(state_->model);
    state_->effort = section("conversationEffortPicker", tr("思考强度"), &state_->effortValue, &state_->effortOptions);
    divider(state_->effort);
    state_->policy = section("conversationPolicyPicker", tr("操作权限"), &state_->policyValue, &state_->policyOptions);
    using Policy = MaiConversationPermissionPolicy;
    const auto addPolicy = [this](Policy policy, const QString& id, const QString& name, const QString& hint) {
        auto* option = new QPushButton(name, state_->policyOptions);
        option->setObjectName("conversationPolicyOption-" + id);
        option->setToolTip(hint);
        option->setAccessibleDescription(hint);
        option->setCheckable(true);
        option->setFixedHeight(UiZoom::s(38));
        option->setProperty("policy", static_cast<int>(policy));
        state_->policyOptions->layout()->addWidget(option);
        connect(option, &QPushButton::clicked, this, [this, option, policy] {
            option->setChecked(state_->currentPolicy == policy);
            if (!state_->policy->isEnabled() || !option->isVisible()) return;
            if (state_->currentPolicy == policy) { state_->panel->hide(); return; }
            selectPolicy(policy);
        });
    };
    addPolicy(Policy::Ask, "ask", tr("请求批准"), tr("修改文件和执行不受信任的命令前询问。"));
    addPolicy(Policy::Assisted, "assisted", tr("帮我批准"), tr("允许沙盒内操作。普通文件修改可按文件授权到本次会话。"));
    addPolicy(Policy::FullAccess, "full", tr("完全访问"), tr("允许当前会话在沙盒外执行命令、读写文件和联网，重开后仍生效。"));
    divider(state_->policy);
    state_->connectorPermission = section("conversationConnectorPermissionPicker", tr("操作权限"),
                                          &state_->connectorPermissionValue, &state_->connectorPermissionOptions);
    state_->connectorPermission->hide();
    divider(state_->connectorPermission);
    state_->mode = section("conversationModePicker", tr("工作模式"), &state_->modeValue, &state_->modeOptions);
    state_->mode->hide();
    divider(state_->mode);
    state_->capsule = new QPushButton(tr("时光胶囊"), panel);
    state_->capsule->setObjectName("agentTimeCapsule");
    state_->capsule->setFixedHeight(UiZoom::s(42));
    actions->addWidget(state_->capsule);
    connect(state_->capsule, &QPushButton::clicked, this, [this] {
        state_->panel->hide();
        const auto scope = state_->scope;
        if (!DesktopTextCapsule::local(scope.identity)) return;
        const auto current = [this, scope] {
            const auto& now = state_->scope;
            return now.generation == scope.generation && now.identity.accountId == scope.identity.accountId &&
                now.identity.backendId == scope.identity.backendId && now.identity.conversationId == scope.identity.conversationId &&
                state_->source && !state_->draftMode && state_->prompts.isEmpty();
        };
        using Result = std::optional<QList<DesktopTextCapsule::Row>>;
        auto* watcher = new QFutureWatcher<Result>(this);
        connect(watcher, &QFutureWatcherBase::finished, this, [this, watcher, current] {
            const auto rows = watcher->result();
            watcher->deleteLater();
            if (!current()) return;
            auto* dialog = new QDialog(this);
            dialog->setAttribute(Qt::WA_DeleteOnClose);
            dialog->setWindowTitle(tr("时光胶囊"));
            dialog->resize(UiZoom::s(530), UiZoom::s(530));
            auto* layout = new QVBoxLayout(dialog);
            layout->addWidget(new QLabel(!rows ? tr("无法读取本机时光胶囊") : rows->isEmpty() ?
                tr("本机还没有这段会话的文字记录。") : tr("勾选本机历史文字，按时间顺序添加到当前草稿。"), dialog));
            auto* list = new QListWidget(dialog);
            list->setObjectName("capsuleMessages");
            list->setWordWrap(true);
            layout->addWidget(list);
            if (rows) for (const auto& row : *rows) {
                const auto role = row.user ? tr("我") : tr("助手");
                const auto when = QDateTime::fromMSecsSinceEpoch(row.created).toString("yyyy-MM-dd HH:mm");
                auto* item = new QListWidgetItem(role + "  " + when + "\n" + row.text.left(240), list);
                item->setData(Qt::UserRole, "【" + role + "】\n" + row.text);
                item->setCheckState(Qt::Unchecked);
            }
            auto* buttons = new QDialogButtonBox(QDialogButtonBox::Cancel, dialog);
            auto* insert = buttons->addButton(tr("导入草稿"), QDialogButtonBox::AcceptRole);
            insert->setObjectName("capsuleInsert");
            insert->setEnabled(false);
            connect(list, &QListWidget::itemChanged, dialog, [list, insert] {
                for (int i = 0; i < list->count(); ++i)
                    if (list->item(i)->checkState() == Qt::Checked) return insert->setEnabled(true);
                insert->setEnabled(false);
            });
            connect(buttons, &QDialogButtonBox::rejected, dialog, &QDialog::reject);
            connect(buttons, &QDialogButtonBox::accepted, dialog, [this, current, dialog, list] {
                if (!current()) return dialog->reject();
                QStringList lines;
                for (int i = list->count() - 1; i >= 0; --i)
                    if (list->item(i)->checkState() == Qt::Checked) lines << list->item(i)->data(Qt::UserRole).toString();
                if (!lines.isEmpty()) appendDraft(tr("以下是此前对话的文字记录，供恢复上下文参考。\n\n") + lines.join("\n\n"));
                dialog->accept();
            });
            layout->addWidget(buttons);
            dialog->open();
        });
        watcher->setFuture(DesktopTextCapsule::read(scope.identity));
    });
    state_->clear = new QPushButton(tr("清空当前对话"), panel);
    state_->clear->setObjectName("agentClearConversation");
    state_->clear->setFixedHeight(UiZoom::s(42));
    actions->addWidget(state_->clear);
    connect(state_->clear, &QPushButton::clicked, this, [this] {
        if (!canClearHistory()) return;
        state_->panel->hide();
        emit clearRequested();
    });
    connect(state_->more, &QPushButton::clicked, this, [this] {
        if (state_->panel->isVisible()) { state_->panel->hide(); return; }
        state_->providerOptions->hide();
        browseProvider(state_->activeProvider);
        refreshComposer();
        state_->modelScroll->hide();
        state_->effortOptions->hide();
        state_->policyOptions->hide();
        state_->modeOptions->hide();
        state_->connectorPermissionOptions->hide();
        CreatorSurface::position(state_->panel, state_->more->isHidden() ? state_->commands : state_->more);
        state_->panel->show();
        state_->panel->raise();
    });
    auto* surface = new QWidget(this);
    state_->layers = new QStackedLayout(surface);
    state_->layers->setContentsMargins(0, 0, 0, 0);
    state_->layers->setStackingMode(QStackedLayout::StackAll);
    auto* transcript = new QWidget(surface);
    auto* column = new QVBoxLayout(transcript);
    column->setContentsMargins(0, 0, 0, 0);
    column->setSpacing(0);
    state_->layers->addWidget(transcript);
    state_->older = new QPushButton(tr("历史消息加载失败，点击重试"), this);
    state_->older->setObjectName("conversationLoadEarlier");
    state_->older->hide();
    column->addWidget(state_->older);
    state_->timeline = new MarkdownView(this);
    state_->timeline->setContextMenuPresentation(MessageContextMenu::presentMarkdownMenu);
    auto theme = MarkdownTheme::standard(UiZoom::markdownScale(), UiZoom::fontFamilies().first());
    theme.viewMargin = ConversationMessageView::timelineHorizontalInset();
    state_->timeline->setTheme(theme);
    state_->timeline->viewport()->installEventFilter(this);
    column->addWidget(state_->timeline, 1);
    ConversationMessageView::bindTimelineDividers(*state_->timeline);
    // The same scroll intent as IM drives earlier pages. Layout changes alone
    // cannot fetch history. The explicit button is reserved for retry.
    state_->historyTrigger = new ConversationHistoryTrigger(state_->timeline, this,
        [this] {
            return state_->source && state_->hasMore && state_->capabilities.history &&
                   state_->pendingHistory.empty() && state_->older->isHidden();
        }, [this] { readOlder(); });
    state_->controls = new ApprovalScrollArea(this);
    state_->controls->setObjectName(QStringLiteral("approvalArea"));
    state_->controls->setWidgetResizable(true);
    state_->controls->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    state_->controls->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Maximum);
    UiZoom::setStyle(state_->controls, QStringLiteral(
        "QScrollArea#approvalArea{background:transparent;border:0;}"));
    state_->controls->setFrameShape(QFrame::NoFrame);
    state_->controls->setMaximumHeight(UiZoom::s(280));
    state_->controls->viewport()->installEventFilter(this);
    auto* controlsHost = new QWidget(state_->controls);
    state_->questions = new QVBoxLayout(controlsHost);
    state_->questions->setContentsMargins(UiZoom::s(12), 0, UiZoom::s(12), UiZoom::s(6));
    state_->questions->setAlignment(Qt::AlignTop);
    state_->controls->setWidget(controlsHost);
    // setWidget turns autofill on. Let the transcript background continue
    // through the unused area, keeping only the actual message tinted.
    controlsHost->setAutoFillBackground(false);
    state_->controls->viewport()->setAutoFillBackground(false);
    controlsHost->installEventFilter(this);
    state_->controls->hide();
    column->addWidget(state_->controls);
    state_->status = new QLabel(this);
    state_->status->setObjectName("conversationSourceStatus");
    state_->status->setWordWrap(true);
    state_->status->setTextFormat(Qt::PlainText);
    state_->status->setSizePolicy(QSizePolicy::Preferred, QSizePolicy::Maximum);
    column->addWidget(state_->status);
    auto* composer = new QWidget(this);
    auto* composerLayout = new QVBoxLayout(composer);
    composerLayout->setContentsMargins(UiZoom::s(12), UiZoom::s(2), UiZoom::s(12), UiZoom::s(8));
    state_->quoteStrip = ComposerQuote::create(composer, [this] {
        state_->quote = {};
        refreshComposer();
        state_->editor->setFocus();
    }, true);
    composerLayout->addWidget(state_->quoteStrip.bar);
    state_->attachmentStrip = new DraftAttachmentStrip(composer);
    composerLayout->addWidget(state_->attachmentStrip);
    state_->editor = new ComposerTextEdit(composer);
    state_->editor->setObjectName("conversationSourceComposer");
    state_->editor->installEventFilter(this);
    CreatorSurface::editor(state_->editor);
    composer->setMinimumHeight(UiZoom::s(112));
    composerLayout->addWidget(state_->editor, 1);
    state_->placeholder = state_->editor->placeholderText();
    // Secret replies cannot go through the plain-text document, its undo
    // buffer or the cached drafts. Use a masked replacement only for them.
    state_->secret = new QLineEdit(composer);
    state_->secret->setEchoMode(QLineEdit::Password);
    state_->secret->setPlaceholderText(tr("输入私密回答，按回车发送"));
    state_->secret->hide();
    composerLayout->addWidget(state_->secret);
    connect(state_->secret, &QLineEdit::returnPressed, this, &ConversationSourceView::answerQuestion);
    auto* splitter = CreatorSurface::splitter(this, surface, composer);
    splitter->setObjectName("conversationSourceSplitter");
    layout->addWidget(splitter, 1);
    // Keyboard file selection uses the same policy as paste and drop.
    state_->attach = new QAction(state_->editor);
    state_->attach->setObjectName("conversationSourceAttach");
    state_->attach->setShortcut(QKeySequence::Open);
    state_->attach->setShortcutContext(Qt::WidgetWithChildrenShortcut);
    state_->attach->setVisible(false);
    state_->editor->addAction(state_->attach);
    connect(state_->attach, &QAction::triggered, this, &ConversationSourceView::attachRequested);
    state_->commands = new ConnectorCommandButton(state_->editor, state_->timeline);
    state_->commands->beforeDisplay = [this] { if (state_->welcome) state_->welcome->hide(); };
    state_->stop = new QPushButton(state_->editor);
    CreatorSurface::stop(state_->stop);
    state_->stop->setEnabled(false);
    state_->stop->hide();
    state_->editor->setSecondaryLeadingAction(state_->stop);
    state_->send = new QPushButton(state_->editor);
    state_->send->setObjectName("conversationSourceSend");
    CreatorSurface::send(state_->send);
    state_->send->setEnabled(false);
    state_->editor->setCornerAction(state_->send);
    connect(state_->editor, &QTextEdit::textChanged, this, &ConversationSourceView::refreshComposer);
    state_->editor->setMimeHandler([this](const QMimeData* mime) {
        if (!mime || (!mime->hasUrls() && !mime->hasImage())) return false;
        if (!state_->attach->isVisible()) {
            inputNotice(tr("此会话暂不支持图片"));
            return true;
        }
        if (!state_->prompts.isEmpty()) {
            inputNotice(tr("请先用文字回答当前问题"));
            return true;
        }
        QStringList paths;
        for (const auto& url : mime->urls())
            if (url.isLocalFile()) paths.append(url.toLocalFile());
        if (!paths.isEmpty()) appendFiles(paths);
        else if (mime->hasImage()) appendImage(qvariant_cast<QImage>(mime->imageData()));
        else if (mime->hasText()) return false;
        else inputNotice(tr("请粘贴图片或选择本地图片文件"));
        return true;
    });
    connect(state_->send, &QPushButton::clicked, this, [this] {
        if (CreatorSurface::isCornerStop(state_->send)) state_->stop->click();
        else sendText();
    });
    connect(state_->stop, &QPushButton::clicked, this, [this] { state_->pendingStop = dispatch(MaiConversationInterrupt{}); });
    connect(state_->older, &QPushButton::clicked, this,
            [this] { readOlder(); });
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
    if (state_->controls && watched == state_->controls->widget() && event->type() == QEvent::LayoutRequest) {
        // Recompute for a changed approval, font scale or wrapped recipient.
        state_->controls->setMaximumHeight(qMin(UiZoom::s(280), state_->questions->sizeHint().height()));
    }
    // Standalone approvals live outside the timeline. A vertical scrollbar
    // can change their viewport width even when the parent did not resize.
    if (state_->controls && watched == state_->controls->viewport() && event->type() == QEvent::Resize) {
        const auto margins = state_->questions->contentsMargins();
        const int available = qMax(1, state_->controls->viewport()->width() - margins.left() - margins.right());
        for (const auto& key : std::as_const(state_->standaloneApprovals))
            if (auto row = state_->approvalRows.value(key)) row->setAvailableWidth(available);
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
void ConversationSourceView::selectPolicy(MaiConversationPermissionPolicy policy) {
    if (!state_->policy->isEnabled() || !state_->policyOptions->isVisible()) return;
    state_->panel->hide();
    // Keep the draft and checked selection until the original thread acknowledges.
    state_->pendingPolicy = dispatch(MaiConversationPermissionSelect{policy});
    refreshComposer();
}
void ConversationSourceView::setAgentCommands(ConnectorCommandButton::Handler handler) {
    state_->agentCommands = std::move(handler);
}
void ConversationSourceView::enableConnectorCommands(ConnectorCommandButton::Handler handler) {
    // Keep the center clear. Use the header's existing model and permission
    // picker, including its busy-state checks and owner acknowledgement.
    state_->title->parentWidget()->hide();
    state_->more->show();
    state_->commands->bind(text(state_->scope.identity.conversationId), std::move(handler), state_->more);
}

void ConversationSourceView::setConnectorOptions(ConnectorSetting kind, const QString& current,
        const QList<QPair<QString, QString>>& choices, std::function<void(const QString&)> select) {
    if (state_->scope.identity.backendId != "host-antigravity") return;
    // As on the Codex connector, leave the center clear instead of showing
    // an indefinite context-usage placeholder when no metrics are provided.
    state_->title->parentWidget()->hide();
    const bool permission = kind == ConnectorSetting::Permission;
    auto* field = permission ? state_->connectorPermission : state_->mode;
    auto* value = permission ? state_->connectorPermissionValue : state_->modeValue;
    auto* options = permission ? state_->connectorPermissionOptions : state_->modeOptions;
    auto* layout = options->layout();
    while (auto* item = layout->takeAt(0)) { delete item->widget(); delete item; }
    field->setProperty("selectedValue", current);
    value->setText(current);
    field->setVisible(!choices.isEmpty());
    for (const auto& [id, name] : choices) {
        const auto label = id == "default" ? tr("默认") : id == "plan" ? tr("计划") :
                           id == "auto" ? tr("自动") :
                           id == "acceptEdits" || id == "accept_edits" || id == "accept-edits" ? tr("接受修改") : name;
        if (id == current) value->setText(label);
        auto* option = new QPushButton(label, options);
        option->setObjectName((permission ? "conversationConnectorPermissionOption-" : "conversationModeOption-") + id);
        option->setCheckable(true);
        option->setChecked(id == current);
        option->setFixedHeight(UiZoom::s(38));
        layout->addWidget(option);
        connect(option, &QPushButton::clicked, this, [this, field, option, id, current, select] {
            option->setChecked(id == current);
            if (!field->isEnabled() || !option->isVisible()) return;
            state_->panel->hide();
            if (id != current) select(id);
        });
    }
    field->setAccessibleName((permission ? tr("操作权限，%1") : tr("工作模式，%1")).arg(value->text()));
    refreshComposer();
}

void ConversationSourceView::refreshComposer() {
    const bool clearing = !state_->clearingThread.isEmpty() &&
                          state_->clearingThread == text(state_->scope.identity.conversationId);
    const bool answering = !state_->prompts.isEmpty();
    const bool hasText = !state_->editor->toPlainText().trimmed().isEmpty();
    const bool canSend = !clearing && (answering
        ? state_->source && state_->capabilities.questions && state_->pendingAnswer.empty() && hasText
        : (state_->draftMode || state_->source) && state_->capabilities.send && state_->pendingInput.empty() &&
          state_->pendingModel.empty() && state_->pendingPolicy.empty() && !state_->loadingFiles &&
          (!state_->attachments.isEmpty() || hasText));
    const bool connector = state_->scope.identity.backendId == "host-codex";
    const bool cornerStop = connector && state_->stop->isEnabled() && !(answering && canSend);
    CreatorSurface::setCornerStop(state_->send, cornerStop);
    state_->send->setEnabled(cornerStop || canSend);
    if (state_->commands) state_->commands->setEnabled(state_->prompts.isEmpty() && !clearing);
    state_->attach->setEnabled(state_->prompts.isEmpty() && !state_->loadingFiles);
    const bool quoting = !answering && !state_->quote.excerpt.isEmpty();
    state_->quoteStrip.bar->setVisible(quoting);
    const bool attachmentsVisible = !state_->attachments.isEmpty() && state_->prompts.isEmpty();
    state_->attachmentStrip->setVisible(attachmentsVisible);
    // Reserve the editor and its action bar even at the lowest splitter position.
    state_->attachmentStrip->parentWidget()->setMinimumHeight(UiZoom::s(attachmentsVisible ? 204 : 112) +
        (quoting ? state_->quoteStrip.bar->sizeHint().height() : 0));
    const bool idle = !clearing && (state_->draftMode || state_->source) && state_->capabilities.send && !state_->running &&
                      state_->pendingInput.empty() && state_->pendingModel.empty() && state_->pendingPolicy.empty();
    // All host connectors dictate into the existing draft. Never put
    // transcripts into a question, approval or a replacement conversation.
    const bool dictate = state_->scope.identity.backendId.rfind("host-", 0) == 0 &&
                         idle && !answering && state_->approvalRows.isEmpty() && !state_->stop->isEnabled();
    state_->dictation.update(state_->editor, state_->commands, state_->send, state_->stop,
                             dictate ? QString::number(state_->composerGeneration) : QString());
    const bool models = idle && state_->capabilities.modelSelection;
    const bool localDraft = state_->draftMode && !state_->catalog.empty();
    state_->policy->setVisible(localDraft || state_->capabilities.permissionSettings);
    state_->provider->setVisible(state_->capabilities.modelSelection && !state_->activeProvider.isEmpty());
    state_->provider->setEnabled(models && !state_->activeProvider.isEmpty());
    state_->policy->setEnabled(idle && state_->capabilities.permissionSettings && (state_->currentPolicy.has_value() || state_->hostPolicyKnown) &&
                               state_->approvalRows.isEmpty() && state_->prompts.isEmpty());
    if (!state_->policy->isEnabled()) state_->policyOptions->hide();
    state_->model->setVisible(state_->capabilities.modelSelection);
    state_->effort->setVisible(localDraft || (!state_->draftMode && state_->capabilities.modelSelection &&
                               (state_->effortOptions->layout()->count() > 1 || !state_->modelState.effort.empty())));
    state_->model->setEnabled(models && state_->modelOptions->layout()->count() > 0);
    state_->effort->setEnabled(models && state_->providerValue->text() == state_->activeProvider &&
                               state_->effortOptions->layout()->count() > 0);
    const bool native = idle && state_->approvalRows.isEmpty() && !answering;
    state_->mode->setEnabled(native && !state_->mode->isHidden());
    state_->connectorPermission->setEnabled(native && !state_->connectorPermission->isHidden());
    if (!state_->mode->isEnabled()) state_->modeOptions->hide();
    if (!state_->connectorPermission->isEnabled()) state_->connectorPermissionOptions->hide();
    const bool capsule = state_->source && !state_->draftMode && DesktopTextCapsule::local(state_->scope.identity);
    state_->capsule->setVisible(capsule);
    state_->capsule->setEnabled(capsule && !clearing && state_->prompts.isEmpty());
    state_->clear->setVisible(!state_->catalog.empty());
    state_->clear->setEnabled(canClearHistory());
    bool next = capsule || !state_->clear->isHidden();
    for (auto* button : {state_->mode, state_->connectorPermission, state_->policy, state_->effort, state_->model, state_->provider}) {
        auto* line = state_->dividers.value(button);
        line->setVisible(next && !button->isHidden());
        next |= !button->isHidden();
    }
    state_->more->setEnabled(state_->capsule->isEnabled() || state_->model->isEnabled() ||
                             state_->mode->isEnabled() || state_->connectorPermission->isEnabled() || state_->policy->isEnabled() || state_->clear->isEnabled());
    if (!state_->more->isEnabled()) state_->panel->hide();
}
void ConversationSourceView::showUsage(const MaiConversationUsage& usage) {
    state_->usageBar->setVisible(usage.usedPercent >= 0);
    if (usage.usedPercent >= 0) {
        state_->usageBar->setValue(usage.usedPercent);
        UiZoom::setStyle(state_->usageBar, CreatorSurface::contextProgressStyle(usage.usedPercent));
    }
    state_->contextSummary = text(usage.summary);
    const auto caption = state_->contextSummary.isEmpty() ? tr("等待用量") : state_->contextSummary;
    state_->context->setText(tr("上下文 · ") + caption);
    state_->context->setAccessibleName(state_->context->text());
    state_->context->setToolTip(text(usage.detail));
    const auto color = usage.usedPercent >= 90 ? "#c62828" : usage.usedPercent >= 70 ? "#737373" : "#171717";
    UiZoom::setStyle(state_->context, QStringLiteral("QLabel{color:%1;background:transparent;border:none;}").arg(color));
}

// A transient row follows the actual transcript. It never enters stored or retained history.
void ConversationSourceView::updateTurnNotice(const QString& failure) {
    // Busy, admission and the user row arrive on independent paths. A
    // pending request by itself must never expose a premature Stop action.
    if (state_->awaitingPromptRow && !state_->promptRowId.empty()) {
        const auto prompt = state_->messages.find(state_->promptRowId);
        if (prompt != state_->messages.end()) {
            for (const auto& part : prompt->second.parts) {
                if (state_->rows.value(rowKey(prompt->first, part.id))) {
                    state_->awaitingPromptRow = false;
                    break;
                }
            }
        }
    }
    // A turn started by a different device has no local pending request.
    // Wait for a mounted row from that turn too. A restored view may start
    // inside its answer or tool group, with the prompt on an earlier page.
    const bool hasBody = state_->running && !state_->awaitingPromptRow &&
        std::any_of(state_->messages.begin(), state_->messages.end(), [this](const auto& entry) {
            const auto& message = entry.second;
            if (message.id != state_->promptRowId && message.turnId != state_->activeTurn) return false;
            for (const auto& part : message.parts)
                if (state_->rows.value(rowKey(message.id, part.id)) &&
                    (part.kind != MaiConversationPartKind::Text || !part.text.empty())) return true;
            return false;
        });
    // A local preview counts for Stop once execution is confirmed, even if
    // the canonical row trails its receipt. Keep the footer on stored rows.
    const auto previews = state_->inputPreviewKeys.isEmpty()
        ? state_->receivedPreviews.value(text(state_->promptRowId)) : state_->inputPreviewKeys;
    const bool stopping = state_->source && state_->capabilities.interrupt && state_->running &&
        (hasBody || (!previews.isEmpty() && state_->rows.value(previews.first())) ||
         !state_->prompts.isEmpty() || !state_->approvalRows.isEmpty());
    state_->stop->setEnabled(stopping);
    const bool connector = state_->scope.identity.backendId == "host-codex";
    state_->stop->setVisible(stopping && !connector);
    if (state_->scope.identity.backendId.rfind("host-", 0) == 0) refreshComposer();
    const bool executing = failure.isEmpty() && hasBody &&
        state_->prompts.isEmpty() && state_->approvalRows.isEmpty();
    // Several tools can run concurrently. Keep the tool activity until
    // the last running item on this turn finishes, as in the IM timeline.
    const bool toolActive = executing && !state_->activeTurn.empty() &&
        std::any_of(state_->messages.begin(),state_->messages.end(),[this](const auto& entry) {
            const auto& message = entry.second;
            return message.turnId == state_->activeTurn &&
                std::any_of(message.parts.begin(),message.parts.end(),[](const auto& part) {
                    return part.kind == MaiConversationPartKind::Tool &&
                           part.toolState == MaiConversationToolState::Running;
                });
        });
    const auto title = toolActive ? tr("正在使用工具") : tr("正在执行");
    const QString key = QStringLiteral("creator-turn-notice");
    if (state_->turnNotice) {
        if (executing) {
            if (auto* line = dynamic_cast<ConversationActivityLine*>(state_->turnNotice.data())) {
                line->setActivity(title,state_->taskStarted);
                return;
            }
        }
        state_->turnNotice->hide();
        state_->timeline->removeItem(key);
        state_->turnNotice = nullptr;
    }
    if (executing) {
        auto* line = new ConversationActivityLine(state_->taskStarted,state_->taskStarted,title);
        line->setObjectName("agentThinkingCard");
        state_->turnNotice = line;
    } else if (!failure.isEmpty()) {
        auto* line = new QLabel(failure);
        line->setTextFormat(Qt::PlainText);
        line->setObjectName("conversationTurnError");
        line->setWordWrap(true);
        line->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Preferred);
        UiZoom::setFont(line, UiZoom::TextRole::Metadata, line->font());
        UiZoom::setStyle(line, "QLabel{color:#c62828;background:transparent;}");
        state_->turnNotice = line;
    }
    if (state_->turnNotice) state_->timeline->addWidget(key, state_->turnNotice);
}

static QString modelFailureText(const std::string& code) {
    if (code == "codex_credit_restriction")
        return QObject::tr("当前 OpenAI 组织已参加每月 API 赠额计划，无法通过 API 密钥使用 Codex。请切换模型提供商，或联系组织管理员。");
    if (code == "unsupported_effort") return QObject::tr("当前模型不支持所选思考强度，请在右上角更换强度后重试。");
    if (code == "overloaded") return QObject::tr("模型服务当前过载，请稍后重试。");
    if (code == "unauthorized") return QObject::tr("模型凭据验证失败，请检查 MaiChat 账号的模型授权。");
    if (code == "access_denied") return QObject::tr("当前账号没有访问此模型的权限。");
    if (code == "model_unavailable") return QObject::tr("当前模型不可用，请在右上角选择其他模型。");
    if (code == "quota") return QObject::tr("模型额度或预算已用尽，请检查账号额度。");
    if (code == "rate_limited") return QObject::tr("模型服务限制了请求频率，请稍后重试。");
    if (code == "context_full") return QObject::tr("上下文已满，请缩短输入或新建对话。");
    if (code == "bad_request") return QObject::tr("模型服务拒绝了请求，请检查输入和模型设置。");
    if (code == "connection") return QObject::tr("与模型服务的连接中断，请检查网络。");
    if (code == "server_error") return QObject::tr("模型服务暂时不可用，请稍后重试。");
    if (code == "sandbox") return QObject::tr("工作区执行环境不可用，请检查目录和操作权限。");
    return QObject::tr("模型请求失败，未收到具体错误类型。");
}

void ConversationSourceView::applyActivity(const MaiConversationActivity& activity) {
    if (activity.running) {
        // A receipt and a live snapshot can arrive in either order. Only a
        // different running turn starts a fresh clock. Preserve local send
        // time until the source supplies an earlier timestamp for this turn.
        if (state_->activeTurn != activity.turnId) {
            if (!state_->activeTurn.empty() && state_->pendingInput.empty() && !state_->awaitingPromptRow)
                state_->promptRowId.clear();
            if (!state_->activeTurn.empty() && state_->pendingInput.empty()) state_->taskStarted = 0;
            state_->modelFailure.clear();
        }
        if (state_->taskStarted <= 0) state_->taskStarted = QDateTime::currentMSecsSinceEpoch();
        if (activity.startedMillis > 0 && activity.startedMillis < state_->taskStarted)
            state_->taskStarted = activity.startedMillis;
        state_->activeTurn = activity.turnId;
        state_->running = true;
    } else if (state_->activeTurn.empty() || state_->activeTurn == activity.turnId) {
        state_->pendingStop.clear();
        const auto prompts = state_->prompts;
        for (const auto& question : prompts)
            if (question.turnId == activity.turnId) closeQuestion(question.questionId);
        state_->running = false;
        state_->awaitingPromptRow = false;
        state_->promptRowId.clear();
        if (state_->pendingInput.empty()) state_->taskStarted = 0;
    }
    refreshComposer();
    updateTurnNotice();
}
void ConversationSourceView::removeMessage(const std::string& id) {
    state_->liveMessages.insert(id);
    if (!state_->receivedPreviews.isEmpty()) removePreviewRows(state_->receivedPreviews.take(text(id)));
    const auto found = state_->messages.find(id);
    if (found == state_->messages.end()) return;
    for (const auto& part : found->second.parts) {
        const auto key = rowKey(found->second.id, part.id);
        if (auto row = state_->rows.take(key)) row->hide();
        state_->timeline->removeItem(key);
        state_->order.removeAll(key);
        state_->tools.remove(key);
    }
    state_->messages.erase(found);
}
void ConversationSourceView::setWelcome(QWidget* welcome) {
    if (state_->welcome) delete state_->welcome;
    state_->welcome = welcome;
    if (welcome) { state_->layers->addWidget(welcome); welcome->hide(); }
}
void ConversationSourceView::enableFileReferences(std::function<bool(const QString&)> canSendImages,
                                                  std::function<QString()> workspace) {
    state_->canSendImages = std::move(canSendImages);
    state_->workspace = std::move(workspace);
    state_->attach->setText(tr("选择图片或引用本地文件"));
    state_->attach->setVisible(true);
}

// External Codex accepts an image data URL, not a local workspace path.
void ConversationSourceView::enableInlineImages(std::function<QString()> workspace,
                                                 std::function<QString(const std::string&)> imagePath) {
    state_->inlineImagePath = std::move(imagePath);
    state_->workspace = std::move(workspace);
    state_->inlineImages = true;
    state_->attach->setText(state_->workspace ? tr("选择图片或引用本地文件") : tr("选择图片"));
    state_->attach->setVisible(true);
}

void ConversationSourceView::inputNotice(const QString& message) {
    state_->status->setText(message);
    state_->status->setVisible(!message.isEmpty());
}

void ConversationSourceView::appendImage(const QImage& image) {
    if (image.isNull()) return inputNotice(tr("无法读取这张图片"));
    // The native Send command accepts at most ten local images.
    if (state_->attachments.images.size() >= 10) return inputNotice(tr("每次最多发送 10 张图片"));
    state_->attachments.images.append(image);
    ++state_->attachmentRevision;
    inputNotice({});
    refreshAttachments();
    state_->editor->setFocus();
}

void ConversationSourceView::appendFiles(const QStringList& paths) {
    if (paths.isEmpty() || !state_->attach->isVisible() || !state_->prompts.isEmpty()) return;
    if (paths.size() + state_->loadingFiles > 10) return inputNotice(tr("每次最多选择 10 个文件"));
    struct Selection {
        QList<QImage> images;
        QList<State::FileReference> references;
        QString error;
    };
    const bool imagesOnly = state_->inlineImages && !state_->workspace;
    const auto workspace = state_->workspace ? state_->workspace() : QString();
    // Do not read compressed files on the GUI thread. A late result must
    // never attach itself to the next session, even in the same directory.
    // A blank draft has no thread binding yet. Track the composer itself
    // so a pending load can complete there but cannot cross a switch.
    const auto generation = state_->composerGeneration;
    state_->loadingFiles += paths.size();
    refreshComposer();
    inputNotice(tr("正在检查文件…"));
    auto* watcher = new QFutureWatcher<Selection>(this);
    connect(watcher,&QFutureWatcherBase::finished,this,[this,watcher,generation,count=paths.size()] {
        const auto selection = watcher->future().takeResult();
        watcher->deleteLater();
        if (generation != state_->composerGeneration) return;
        state_->loadingFiles -= count;
        refreshComposer();
        if (!state_->prompts.isEmpty()) return inputNotice(tr("请先用文字回答当前问题"));
        if (!selection.error.isEmpty()) return inputNotice(selection.error);
        if (state_->attachments.images.size() + selection.images.size() > 10)
            return inputNotice(tr("每次最多发送 10 张图片"));
        inputNotice({});
        state_->attachments.files.append(selection.references);
        state_->attachments.images.append(selection.images);
        ++state_->attachmentRevision;
        refreshAttachments();
        state_->editor->setFocus();
    });
    watcher->setFuture(QtConcurrent::run([paths, workspace, imagesOnly] {
        Selection result;
        const auto root = workspace.isEmpty() ? QString() : QFileInfo(workspace).canonicalFilePath();
        const QMimeDatabase mime;
        for (const auto& path : paths) {
            const QFileInfo file(path);
            if (QDir::fromNativeSeparators(path).startsWith("//") || !file.isAbsolute() ||
                (!file.isFile() && !file.isDir()) || !file.isReadable()) {
                result.error = tr("请选择可读取的本地文件或文件夹");
                break;
            }
            // A URL list is not an image list. Probe ambiguous types off the UI
            // thread, and never pass a log or database to the full raster reader.
            if (file.isFile() && mime.mimeTypeForFile(file).name().startsWith("image/")) {
                const auto image = desktopReadRasterFile(path).image;
                if (image.isNull()) {
                    result.error = tr("图片读取失败，请检查文件后重新选择");
                    break;
                }
                result.images.append(image);
                continue;
            }
            if (imagesOnly) {
                result.error = tr("此会话仅支持添加图片");
                break;
            }
            // Keep the canonical path separate from the transmitted reference. No upload or
            // permission grant is implied by dropping a file outside the workspace.
            const auto absolute = file.canonicalFilePath();
            if (absolute.isEmpty() || absolute.contains('\n') || absolute.contains('\r')) {
                result.error = tr("无法引用此路径，请重新选择文件");
                break;
            }
            const auto relative = root.isEmpty() ? absolute : QDir(root).relativeFilePath(absolute);
            if (QDir::isRelativePath(relative) && relative != ".." && !relative.startsWith("../"))
                result.references.append({absolute, tr("工作区附件：") + relative});
            else
                result.references.append({absolute, tr("本地路径：") + QDir::toNativeSeparators(absolute)});
        }
        return result;
    }));
}

void ConversationSourceView::refreshAttachments() {
    state_->attachmentStrip->clearItems();
    for (qsizetype i = 0; i < state_->attachments.files.size(); ++i) {
        state_->attachmentStrip->addFile(state_->attachments.files.at(i).path, [this, i] {
            state_->attachments.files.removeAt(i);
            ++state_->attachmentRevision;
            refreshAttachments();
        });
    }
    for (qsizetype i = 0; i < state_->attachments.images.size(); ++i) {
        state_->attachmentStrip->addImage(tr("第 %1 张图片").arg(i + 1), state_->attachments.images.at(i), [this, i] {
            state_->attachments.images.removeAt(i);
            ++state_->attachmentRevision;
            refreshAttachments();
        });
    }
    refreshComposer();
}


void ConversationSourceView::appendDraft(const QString& value) {
    if (value.isEmpty() || (!state_->source && !state_->draftMode)) return;
    auto* edit = state_->editor;
    auto cursor = edit->textCursor();
    cursor.movePosition(QTextCursor::End);
    if (!edit->document()->isEmpty()) cursor.insertBlock();
    cursor.insertText(value);
    edit->setTextCursor(cursor);
    edit->setFocus();
}
void ConversationSourceView::setTitle(const QString& title) {
    state_->sourceTitle = title;
    state_->title->setText(title);
}
MaiConversationIdentity ConversationSourceView::identity() const {
    return state_->scope.identity;
}
void ConversationSourceView::setConversationHostBinder(ConversationMessageView::HostBinder binder) {
    state_->binder = std::move(binder);
}
void ConversationSourceView::beginDraft(MaiConversationIdentity owner, const MaiConversationModelState& models) {
    setSource({}, std::move(owner));
    state_->draftMode = true;
    state_->capabilities.send = true;
    state_->capabilities.modelSelection = true;
    showModelState(models);
    if (state_->welcome) { state_->welcome->show(); state_->welcome->raise(); }
    state_->editor->setFocus();
}
bool ConversationSourceView::isDraft() const { return state_->draftMode; }
bool ConversationSourceView::hasDraftText() const { return !state_->editor->document()->isEmpty() || !state_->attachments.isEmpty() || state_->loadingFiles; }
void ConversationSourceView::acceptDraft(std::shared_ptr<MaiConversationSource> source,
                                         MaiConversationIdentity identity, const QString& requestedModel,
                                         const QString& submittedText) {
    if (!state_->draftMode || identity.accountId != state_->scope.identity.accountId ||
        identity.conversationId.empty() || !source) return;
    const auto draft = state_->editor->toPlainText();
    const auto attachments = state_->attachments;
    const bool unchanged = state_->attachmentRevision == state_->submittedRevision && !state_->loadingFiles;
    state_->draftMode = false; // move, do not duplicate this blank-page draft
    state_->drafts.erase({state_->scope.identity.backendId, state_->scope.identity.accountId, {}});
    setSource(std::move(source), std::move(identity));
    state_->editor->setPlainText(draft);
    state_->attachments = attachments;
    refreshAttachments();
    if ((!submittedText.isEmpty() || (!submittedText.isNull() && !attachments.isEmpty())) &&
        draft == submittedText && unchanged) {
        state_->firstSubmission = true;
        state_->submittedRevision = state_->attachmentRevision;
        state_->firstText = submittedText;
        state_->firstModel = requestedModel;
    }
    state_->editor->setFocus();
}
void ConversationSourceView::detachSource() {
    closeBinding();
    state_->commands->bind({}, {});
    state_->pages.clear();  // Explicit owner detach releases inactive account pages.
}
void ConversationSourceView::closeBinding() {
    state_->dictation.reset();
    clearInputPreview();
    for (const auto& keys : std::as_const(state_->receivedPreviews)) removePreviewRows(keys);
    removePreviewRows(state_->failedPreviewKeys);
    state_->failedPreviewKeys.clear();
    state_->retryPreviewKeys.clear();
    state_->receivedPreviews.clear();
    ++state_->composerGeneration;
    // Invalidate list replies before switching owners or closing a task editor.
    state_->tasks->forgetTasks();
    state_->taskRequest = {};
    if (auto dialog = std::exchange(state_->taskDialog, {})) dialog->close();
    if (!state_->prompts.isEmpty()) {
        state_->editor->setPlainText(state_->savedDraft);
        for (const auto& q : state_->prompts)
            for (size_t i = 0; i < q.fields.size(); ++i)
                removeMessage("question/" + q.questionId + "/" + std::to_string(i));
    }
    state_->prompts.clear();
    state_->answers.clear();
    state_->pendingAnswer.clear();
    state_->pendingStop.clear();
    state_->editor->setReadOnly(false);
    state_->secret->clear();
    state_->secret->hide();
    state_->editor->show();
    state_->editor->setPlaceholderText(state_->placeholder);
    if (state_->draftMode) {
        const auto& id = state_->scope.identity;
        state_->drafts[{id.backendId, id.accountId, {}}] = {state_->editor->toPlainText(), state_->attachments, state_->quote};
    }
    state_->draftMode = false;
    state_->firstText.clear();
    state_->firstModel.clear();
    state_->panel->hide();
    state_->modelScroll->hide();
    state_->effortOptions->hide();
    state_->policyOptions->hide();
    state_->modeOptions->hide();
    state_->mode->hide();
    state_->connectorPermissionOptions->hide();
    state_->connectorPermission->hide();
    if (state_->welcome) state_->welcome->hide();
    state_->providerOptions->hide();
    state_->provider->setEnabled(false);
    state_->model->setEnabled(false);
    state_->effort->setEnabled(false);
    if (state_->source) {
        const auto& identity = state_->scope.identity;
        state_->drafts[{identity.backendId, identity.accountId, identity.conversationId}] =
            {state_->editor->toPlainText(), state_->attachments, state_->quote};
        while (state_->drafts.size() > 8) state_->drafts.erase(state_->drafts.begin());
    }
    if (state_->turnNotice) {
        state_->timeline->removeItem("creator-turn-notice");
        state_->turnNotice = nullptr;
    }
    ++state_->attachmentRevision;
    state_->submittedRevision = state_->attachmentRevision;
    state_->sentAttachments = {};
    state_->quote = {};
    state_->firstSubmission = false;
    state_->loadingFiles = 0;
    state_->attachments = {};
    refreshAttachments();
    state_->historyTrigger->reset();
    state_->history.reset();
    state_->binding.invalidate();
    if (state_->source) state_->source->close();
    state_->source.reset();
    const auto approvals = state_->approvalRows.keys();
    for (const auto& id : approvals) closeApproval(bytes(id));
    state_->pendingApprovals.clear();
    refreshLiveControls();
    CreatorSurface::setCornerStop(state_->send, false);
    state_->send->setEnabled(false);
    state_->stop->setEnabled(false);
    state_->stop->hide();
}
void ConversationSourceView::setSource(std::shared_ptr<MaiConversationSource> source,
                                       MaiConversationIdentity identity) {
    Q_ASSERT(thread() == QThread::currentThread());
    const auto previousIdentity = state_->scope.identity;
    closeBinding();
    // In-place connector clear reattaches the same source. Its command
    // binding and pending clear receipt belong to that unchanged identity.
    if (identity.backendId != "host-codex" || previousIdentity.backendId != identity.backendId ||
        previousIdentity.accountId != identity.accountId || previousIdentity.conversationId != identity.conversationId)
        state_->commands->bind({}, {});
    const State::PageKey previous{previousIdentity.backendId, previousIdentity.accountId,
                                  previousIdentity.conversationId};
    if (!state_->order.isEmpty() && !previousIdentity.accountId.empty()) {
        State::RetainedPage saved;
        saved.page = state_->timeline->takePage();
        saved.rows = std::move(state_->rows);
        saved.order = std::move(state_->order);
        saved.messages = std::move(state_->messages);
        saved.tools = std::move(state_->tools);
        saved.groups = std::move(state_->groups);
        saved.cursor = state_->cursor;
        saved.remainder = std::move(state_->remainder);
        saved.hasMore = state_->hasMore;
        saved.retainedMillis = QDateTime::currentMSecsSinceEpoch();
        saved.serial = ++state_->pageSerial;
        saved.cost = MarkdownView::estimatedRetainedBytes(saved.page);
        for (const auto& message : saved.remainder)
            for (const auto& part : message.parts) saved.cost += part.text.size() * 2;
        for (const auto& message : saved.messages)
            for (const auto& part : message.second.parts) saved.cost += part.text.size() * 2;
        for (const auto& tool : saved.tools)
            for (const auto& field : tool.presentation.fields) saved.cost += quint64(field.text.size()) * 2;
        state_->pages[previous] = std::move(saved);
    }
    // Retained widgets are GUI-owned, never background-prepared. Count, bytes
    // and age bound dormant pages; account changes discard them immediately.
    const auto now = QDateTime::currentMSecsSinceEpoch();
    quint64 bytes = 0;
    for (auto it = state_->pages.begin(); it != state_->pages.end();) {
        if (std::get<1>(it->first) != identity.accountId || now - it->second.retainedMillis > 10 * 60 * 1000)
            it = state_->pages.erase(it);
        else {
            bytes += it->second.cost;
            ++it;
        }
    }
    // The requested page becomes active, so remove it from the inactive budget
    // before pruning the enlarged inactive set. Otherwise a five-page rotation
    // evicts the very page selected for restoration. Account/age checks above
    // still apply, and a null source must not consume a cached page.
    std::optional<State::RetainedPage> requested;
    const State::PageKey requestedKey{identity.backendId, identity.accountId, identity.conversationId};
    if (source) {
        if (auto found = state_->pages.find(requestedKey); found != state_->pages.end()) {
            bytes -= found->second.cost;
            requested.emplace(std::move(found->second));
            state_->pages.erase(found);
        }
    }
    while (!state_->pages.empty() && (state_->pages.size() > 4 || bytes > 16 * 1024 * 1024)) {
        auto oldest = std::min_element(state_->pages.begin(), state_->pages.end(),
                                       [](const auto& a, const auto& b) { return a.second.serial < b.second.serial; });
        bytes -= oldest->second.cost;
        state_->pages.erase(oldest);
    }
    state_->order.clear();
    state_->rows.clear();
    state_->messages.clear();
    state_->tools.clear();
    state_->groups.clear();
    state_->toolRequests.clear();
    state_->liveMessages.clear();
    state_->cursor.clear();
    state_->hasMore = false;
    state_->remainder.clear();
    state_->history.reset();
    state_->older->hide();
    state_->status->clear();
    state_->status->hide();
    state_->awaitingPromptRow = false;
    state_->promptRowId.clear();
    state_->pendingInput.clear();
    state_->pendingHistory.clear();
    state_->pendingDraft.clear();
    state_->sentQuote = {};
    state_->running = false;
    state_->activeTurn.clear();
    state_->modelFailure.clear();
    state_->taskStarted = 0;
    showUsage({});
    state_->pendingInputTurn.clear();
    state_->terminalBeforeBinding.clear();
    state_->capabilities = {};
    state_->pendingModel.clear();
    state_->modelState = {};
    state_->currentPolicy.reset();
    state_->hostPolicyKnown = false;
    state_->pendingPolicy.clear();
    state_->policyValue->setText(tr("读取中…"));
    state_->policy->setProperty("selectedValue", QString());
    state_->policy->setAccessibleName(tr("操作权限，读取中"));
    for (auto* option : state_->policyOptions->findChildren<QPushButton*>(QString(), Qt::FindDirectChildrenOnly))
        option->setChecked(false);
    state_->policy->hide();
    state_->policy->setEnabled(false);
    state_->title->setText(state_->sourceTitle);
    state_->activeProvider.clear();
    state_->provider->hide();
    state_->providerValue->clear();
    state_->modelValue->clear();
    state_->effortValue->clear();
    for (auto* options : {state_->providerOptions, state_->modelOptions, state_->effortOptions})
        while (auto* item = options->layout()->takeAt(0)) { delete item->widget(); delete item; }
    state_->model->hide();
    state_->effort->hide();
    state_->scope = state_->binding.activate(std::move(identity));
    state_->source = std::move(source);
    const auto& selected = state_->scope.identity;
    if (selected.backendId == "codex" && !selected.accountId.empty()) {
        QStringList supported{"status","models","model","help"};
        if (state_->source && state_->agentCommands) supported << "plan" << "build" << "goal" << "compact";
        if (state_->source) supported << "interrupt" << "permissions" << "clear";
        state_->commands->bind(selected.conversationId.empty() ? "draft" : text(selected.conversationId),
            [this](QString command, QString arg, ConnectorCommandButton::Reply reply) {
                const auto ok = [reply](QString result) { reply({{"ok",true},{"text",result}}); };
                if (state_->source && state_->agentCommands &&
                    (command == "status" || command == "plan" || command == "build" || command == "goal" || command == "compact"))
                    return state_->agentCommands(command, arg, std::move(reply));
                if (command == "status") {
                    // Drafts have no live session_control receipt. Do not infer settings
                    // from translated controls or reuse another session's usage.
                    CodexStatus status;
                    status.model = text(state_->modelState.modelId);
                    status.effort = text(state_->modelState.effort);
                    status.provider = state_->activeProvider;
                    status.policy = state_->currentPolicy;
                    if (state_->workspace) status.directory = state_->workspace();
                    status.session = text(state_->scope.identity.conversationId);
                    status.context = state_->contextSummary;
                    if (state_->running) status.activity = "Running";
                    return ok(status.markdown());
                }
                if (command == "models") {
                    // The full catalog also offers providers that require a new
                    // thread. List only the selected provider's session choices.
                    QStringList models;
                    for (const auto& choice : state_->modelState.choices) {
                        if (choice.id.empty()) continue;
                        const bool sameProvider = !state_->activeProvider.isEmpty() &&
                                                  text(choice.providerTitle) == state_->activeProvider;
                        if (sameProvider || choice.id == state_->modelState.modelId)
                            models << "- " + text(choice.id);
                    }
                    return ok(models.isEmpty() ? tr("暂无模型列表") : models.join('\n'));
                }
                if (command == "model") {
                    const auto args = arg.simplified().split(' ',Qt::SkipEmptyParts);
                    for (const auto& model : state_->modelState.choices) {
                        if (args.isEmpty() || args.size() > 2 || text(model.id) != args.first()) continue;
                        if (args.size() == 2 && std::find(model.efforts.begin(),model.efforts.end(),args.last().toStdString()) == model.efforts.end()) break;
                        if (state_->draftMode || state_->running || !state_->pendingModel.empty()) break;
                        MaiConversationModelSelect change{model.id, std::nullopt};
                        if (args.size() == 2) change.effort = args.last().toStdString();
                        state_->pendingModel = dispatch(std::move(change));
                        refreshComposer();
                        return ok(tr("已请求切换模型，生效后显示在会话顶部。"));
                    }
                    return reply({{"error",tr("请在空闲会话使用 /model 选择可用模型和思考强度")}});
                }
                if (command == "interrupt" && state_->stop->isEnabled() && state_->running) {
                    state_->stop->click();
                    return ok(tr("已请求中断当前任务"));
                }
                if (command == "clear" && canClearHistory()) {
                    state_->clear->click();
                    return reply({{"handled",true}});
                }
                reply({{"error",tr("当前会话无法执行此命令")}});
            },state_->more,supported);
    }
    const auto draft = state_->drafts[{selected.backendId, selected.accountId, selected.conversationId}];
    state_->editor->setPlainText(draft.text);
    state_->attachments = draft.attachments;
    state_->quote = draft.quote;
    state_->quoteStrip.label->setText(ComposerQuote::labelText(draft.quote.excerpt));
    refreshAttachments();
    if (!state_->source) return;
    state_->restoringHistory = false;
    state_->restoredKeys.clear();
    if (requested) {
        auto saved = std::move(*requested);
        state_->rows = std::move(saved.rows);
        state_->order = std::move(saved.order);
        state_->messages = std::move(saved.messages);
        state_->tools = std::move(saved.tools);
        state_->groups = std::move(saved.groups);
        state_->cursor = std::move(saved.cursor);
        state_->remainder = std::move(saved.remainder);
        state_->hasMore = saved.hasMore;
        for (auto& tool : state_->tools) {
            tool.pending.clear();
            tool.cursors.clear();
            for (auto& field : tool.presentation.fields) {
                field.text.clear();
                field.enabled = true;
                field.canLoad = true;
                field.button = tr("读取");
            }
        }
        // Only observation/layout survives. Every action is rebound once to
        // the new scope; old leases and live permission controls stay expired.
        for (const auto& message : state_->messages)
            for (const auto& part : message.second.parts)
                if (auto row = state_->rows.value(rowKey(message.first, part.id))) {
                    bindRowActions(row, message.first, part.id);
                    if (part.kind == MaiConversationPartKind::Tool) refreshTool(rowKey(message.first, part.id));
                }
        state_->timeline->restorePage(saved.page);
        refreshToolGroups();
        state_->restoringHistory = true;
        state_->restoredKeys = QSet<QString>(state_->order.cbegin(), state_->order.cend());
    }
    auto delivery = state_->delivery;
    state_->source->open(state_->scope, [delivery](MaiConversationEvent event) {
        std::lock_guard<std::mutex> lock(delivery->mutex);
        auto* owner = delivery->owner;
        if (!owner) return;
        QMetaObject::invokeMethod(
            owner, [owner, event = std::move(event)]() mutable { owner->receive(std::move(event)); },
            Qt::QueuedConnection);
    });
    if (auto* tasks = dynamic_cast<ConversationTaskSource*>(state_->source.get())) {
        state_->taskRequest = tasks->bindSessionTasks([guard = QPointer(this), generation = state_->composerGeneration] {
            if (guard && guard->state_->composerGeneration == generation && guard->state_->taskRequest)
                guard->state_->tasks->refreshTasks(guard->state_->taskRequest);
        });
        if (state_->taskRequest) state_->tasks->refreshTasks(state_->taskRequest);
    }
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
// Local display only. Do not publish this provisional row to history, the
// session synchronizer or other viewers. Only the host owns message identity.
void ConversationSourceView::showInputPreview() {
    const auto& backend = state_->scope.identity.backendId;
    if (state_->sentAttachments.isEmpty() && state_->sentQuote.excerpt.isEmpty() &&
        backend != "codex" && backend != "host-codex") return;
    // Only a retry of the restored attachment selection replaces the failed rows.
    // A fresh paste or an unrelated draft must not adopt the previous request.
    if (!state_->retryPreviewKeys.isEmpty() && state_->retryAttachmentRevision == state_->attachmentRevision) {
        removePreviewRows(state_->retryPreviewKeys);
        for (const auto& key : std::as_const(state_->retryPreviewKeys)) state_->failedPreviewKeys.removeAll(key);
    }
    state_->retryPreviewKeys.clear();
    MaiConversationMessage message;
    message.id = "sending/" + state_->pendingInput;
    message.role = MaiConversationRole::User;
    message.direction = MaiConversationDirection::Outgoing;
    message.delivery = MaiConversationDelivery::Sending;
    const auto stamp = QDateTime::currentDateTime().toString(QStringLiteral("HH:mm"));
    // Native MaiAgent resolves its own ID. Text-only backends receive the
    // excerpt in the same body that they will echo into history.
    const auto& quote = state_->sentQuote;
    if (!quote.id.empty()) message.quote = MaiConversationQuote{quote.id, bytes(quote.excerpt), {}};
    const auto previewText = state_->sentAttachments.withFiles(
        quote.id.empty() ? ComposerQuote::compose(state_->pendingDraft, quote.excerpt) : state_->pendingDraft, true);
    const auto& images = state_->sentAttachments.images;
    ConversationImageGroup group;
    if (!previewText.trimmed().isEmpty()) group.addText(0, previewText);
    for (qsizetype i = 0; i < images.size(); ++i) group.addImage(i + 1);
    auto append = [&](MaiConversationPart part, const QImage& pixels, qsizetype index) {
        RemoteIMMessage media;
        if (!pixels.isNull()) {
            ConversationAttachment{"image"}.apply(media, {});
            media.text = group.captionFor(index);
        }
        const bool timed = images.isEmpty() || index == group.timestampIndex();
        auto presentation = conversationProtocolPresentation(message, &part, std::move(media), timed ? stamp : QString());
        presentation.localImagePreview = pixels;
        presentation.availableWidth =
            qMax(1, state_->timeline->viewport()->width() - 2 * ConversationMessageView::timelineHorizontalInset());
        auto* row = new ConversationMessageView(std::move(presentation), {}, state_->timeline->viewport());
        const auto key = rowKey(message.id, part.id);
        state_->inputPreviewKeys.append(key);
        state_->rows.insert(key, row);
        if (state_->binder && !pixels.isNull()) {
            // A provisional image has no backend message to forward. Retire
            // its actions as soon as the source or this exact row changes.
            ConversationMessageView::Actions actions;
            actions.isCurrent = [owner = QPointer<ConversationSourceView>(this), scope = state_->scope, key, row] {
                return owner && owner->state_->binding.accepts(scope) && owner->state_->rows.value(key) == row;
            };
            state_->binder(row, std::move(actions), {});
        }
        state_->timeline->addWidget(key, row);
        if (state_->turnNotice) state_->timeline->moveItemBefore(key, "creator-turn-notice");
    };
    if (!previewText.trimmed().isEmpty() && !group.groupsCaption())
        append({"preview", MaiConversationPartKind::Text, bytes(previewText)}, {}, 0);
    for (qsizetype i = 0; i < images.size(); ++i)
        append({"image-" + std::to_string(i), MaiConversationPartKind::Image, {}}, images.at(i), i + 1);
    state_->timeline->scrollToBottom();
    state_->editor->clear();
    if (!state_->sentAttachments.isEmpty()) refreshAttachments();
}

void ConversationSourceView::clearInputPreview(const std::string& confirmedId, bool failed) {
    if (state_->inputPreviewKeys.isEmpty()) return;
    const auto keys = std::exchange(state_->inputPreviewKeys, {});
    auto attachments = std::exchange(state_->sentAttachments, {});
    if (!confirmedId.empty()) {
        // Receipts and bodies can arrive in either order. Match only the
        // backend message ID, never a caption or the currently running turn.
        const auto id = text(confirmedId);
        removePreviewRows(state_->receivedPreviews.take(id));
        if (!state_->messages.count(confirmedId) && !state_->liveMessages.count(confirmedId)) {
            state_->receivedPreviews.insert(id, keys);
            return;
        }
    } else {
        const bool canRestore = state_->quote.excerpt.isEmpty() && state_->attachments.isEmpty() && !state_->loadingFiles &&
            (state_->prompts.isEmpty() ? state_->editor->toPlainText().isEmpty() : state_->savedDraft.isEmpty());
        if (canRestore && !state_->sentQuote.excerpt.isEmpty()) {
            state_->quote = state_->sentQuote;
            state_->quoteStrip.label->setText(ComposerQuote::labelText(state_->quote.excerpt));
        }
        if (canRestore || (attachments.isEmpty() && state_->quote.excerpt.isEmpty())) {
            if (state_->prompts.isEmpty()) {
                if (state_->editor->toPlainText().isEmpty()) state_->editor->setPlainText(state_->pendingDraft);
            } else if (state_->savedDraft.isEmpty()) state_->savedDraft = state_->pendingDraft;
        }
        if (!attachments.isEmpty()) {
            if (failed) {
                // Image batches mark the images. File-only requests have one
                // provisional text row containing their display names.
                const auto count = qMax<qsizetype>(1, attachments.images.size());
                for (qsizetype i = keys.size() - count; i < keys.size(); ++i)
                    if (auto row = state_->rows.value(keys.at(i))) row->markDeliveryFailed();
                state_->failedPreviewKeys.append(keys);
            }
            if (canRestore) {
                state_->attachments = std::move(attachments);
                ++state_->attachmentRevision;
                if (failed) {
                    state_->retryPreviewKeys = keys;
                    state_->retryAttachmentRevision = state_->attachmentRevision;
                }
                refreshAttachments();
            }
            if (failed) return;
        }
    }
    removePreviewRows(keys);
}

void ConversationSourceView::removePreviewRows(const QStringList& keys) {
    for (const auto& key : keys) {
        if (auto row = state_->rows.take(key)) row->hide();
        state_->timeline->removeItem(key);
    }
}

void ConversationSourceView::sendText() {
    if (!state_->clearingThread.isEmpty() && state_->clearingThread == text(state_->scope.identity.conversationId))
        return;
    if (!state_->prompts.isEmpty()) return answerQuestion();
    if (state_->quote.excerpt.isEmpty() && state_->commands->consume(state_->editor->toPlainText())) return;
    if (state_->loadingFiles) return;
    state_->firstSubmission = false;
    const auto model = text(state_->modelState.modelId);
    if (!state_->attachments.images.isEmpty() && state_->canSendImages && !state_->canSendImages(model))
        return inputNotice(tr("当前模型仅支持文字，请切换到支持图片的模型"));
    if (state_->draftMode) {
        auto draft = state_->editor->toPlainText();
        if (draft.isNull()) draft = QStringLiteral("");
        state_->submittedRevision = state_->attachmentRevision;
        if (!draft.trimmed().isEmpty() || !state_->attachments.isEmpty()) emit draftRequested(model, draft);
        return;
    }
    state_->firstText.clear();
    if (!state_->source || !state_->capabilities.send ||
        !state_->pendingModel.empty() || !state_->pendingPolicy.empty()) return;
    const auto value = state_->editor->toPlainText();
    // There is one outstanding input slot. Never drop or replay a second
    // draft silently while the preceding message is still awaiting a receipt.
    if (!state_->pendingInput.empty()) {
        if (!value.trimmed().isEmpty())
            inputNotice(tr("本条消息暂未提交，草稿已保留，请稍后再发。"));
        return;
    }
    if (value.trimmed().isEmpty() && state_->attachments.isEmpty()) return;
    auto* receiver = dynamic_cast<ConversationImageInput*>(state_->source.get());
    if (!state_->attachments.images.isEmpty() && !receiver && !state_->inlineImages) return inputNotice(tr("此会话暂不支持图片"));
    state_->submittedRevision = state_->attachmentRevision;
    // Steering an existing turn must not hide its current activity.
    state_->awaitingPromptRow = !state_->running;
    state_->promptRowId.clear();
    state_->pendingInput = bytes(QUuid::createUuid().toString(QUuid::WithoutBraces));
    state_->pendingInputTurn.clear();
    state_->terminalBeforeBinding.clear();
    state_->pendingDraft = value;
    state_->sentQuote = std::exchange(state_->quote, {});
    // Transfer this selection once. A later paste belongs to the next input,
    // even when it has identical pixels and the same QImage cache key.
    state_->sentAttachments = std::exchange(state_->attachments, {});
    if (!state_->running) {
        state_->taskStarted = QDateTime::currentMSecsSinceEpoch();
    }
    state_->modelFailure.clear();
    if (state_->welcome) state_->welcome->hide();
    state_->status->clear();
    state_->status->hide();
    // Publish and scroll the user row before any composer state change or
    // synchronous response. Steering keeps the existing task interruptible.
    showInputPreview();
    refreshComposer();
    updateTurnNotice();
    // Reuse the local reference protocol. Images still travel separately
    // and never contribute their private filename to the message body.
    const auto& quote = state_->sentQuote;
    const auto body = state_->sentAttachments.withFiles(
        quote.id.empty() ? ComposerQuote::compose(value, quote.excerpt) : value);
    MaiConversationCommand command{state_->scope, state_->pendingInput, MaiConversationSend{bytes(body), {}, quote.id}};
    if (state_->sentAttachments.images.isEmpty()) state_->source->dispatch(std::move(command));
    else if (receiver) receiver->dispatchImages(std::move(command),state_->sentAttachments.images);
    else {
        // Encode an immutable copy off the UI thread. A late result cannot
        // consume the next draft or reach a different conversation.
        using Images = std::vector<std::string>;
        auto* watcher = new QFutureWatcher<Images>(this);
        connect(watcher, &QFutureWatcherBase::finished, this,
                [this, watcher, command = std::move(command), generation = state_->composerGeneration]() mutable {
            watcher->deleteLater();
            if (generation != state_->composerGeneration || !state_->source ||
                state_->pendingInput != command.requestId) return;
            auto images = watcher->future().takeResult();
            if (images.empty()) {
                clearInputPreview({}, true);
                state_->pendingInput.clear();
                refreshComposer();
                updateTurnNotice();
                return inputNotice(tr("无法编码图片，请重新选择"));
            }
            std::get<MaiConversationSend>(command.body).attachmentIds = std::move(images);
            state_->source->dispatch(std::move(command));
        });
        watcher->setFuture(QtConcurrent::run([images = state_->sentAttachments.images] {
            Images urls;
            for (const auto& image : images) {
                QBuffer buffer;
                if (!buffer.open(QIODevice::WriteOnly) || !image.save(&buffer, "PNG")) return Images{};
                urls.push_back("data:image/png;base64," + buffer.data().toBase64().toStdString());
            }
            return urls;
        }));
    }
}
void ConversationSourceView::upsert(const MaiConversationMessage& message, bool fromHistory, bool deferTool) {
    // A store read can finish after a newer live event. History fills missing
    // rows; it cannot rewind the current scope's already observed live body.
    if (fromHistory && state_->liveMessages.count(message.id)) return;
    if (!fromHistory) state_->liveMessages.insert(message.id);
    state_->messages[message.id] = message;
    // Only scoped, resolved photos can absorb a caption. Missing media
    // must leave the user's text visible, including on a history restore.
    ConversationImageGroup group;
    QHash<qsizetype, QString> paths;
    const bool outgoing = message.role == MaiConversationRole::User &&
                          message.direction == MaiConversationDirection::Outgoing;
    const auto count = qsizetype(message.parts.size());
    qsizetype imagePosition = -1;
    for (qsizetype i = 0; i < count; ++i) {
        const auto& part = message.parts[i];
        if (part.kind == MaiConversationPartKind::Image) {
            const auto* provider = dynamic_cast<const ConversationImageInput*>(state_->source.get());
            QString path;
            if (provider) path = provider->preparedImagePath(part.attachmentId);
            else if (state_->inlineImagePath) path = state_->inlineImagePath(part.attachmentId);
            if (path.isEmpty()) continue;
            paths.insert(i, path);
            group.addImage(i);
            // Later snapshots may fill an earlier gap in a live photo batch.
            if (!fromHistory && outgoing && count > 1 && imagePosition < 0) {
                const auto key = rowKey(message.id, part.id);
                if (state_->rows.contains(key)) imagePosition = state_->order.indexOf(key);
            }
        } else if (outgoing && count > 1 && part.kind == MaiConversationPartKind::Text) {
            group.addText(i, text(part.text));
        } else group.exclude();
    }
    // If the photo arrives late, reuse the caption's position. As with
    // deferred history rows, a null entry reserves the slot until mounted.
    if (group.groupsCaption()) {
        const auto oldKey = rowKey(message.id, message.parts[group.captionIndex()].id);
        if (auto old = state_->rows.take(oldKey)) {
            old->hide();
            state_->timeline->removeItem(oldKey);
            const auto imageKey = rowKey(message.id, message.parts[group.timestampIndex()].id);
            const auto position = state_->order.indexOf(oldKey);
            if (position >= 0 && !state_->rows.contains(imageKey)) {
                state_->order[position] = imageKey;
                state_->rows.insert(imageKey, nullptr);
                if (state_->restoredKeys.remove(oldKey)) state_->restoredKeys.insert(imageKey);
            } else state_->order.removeAll(oldKey);
        }
    }
    const bool imageTime = group.groupsCaption() ||
        (group.timestampIndex() >= 0 && message.parts.back().kind == MaiConversationPartKind::Image);
    for (qsizetype i = 0; i < count; ++i) {
        if (i == group.captionIndex()) continue;
        const auto& part = message.parts[i];
        const auto key = rowKey(message.id, part.id);
        RemoteIMMessage media;
        if (part.kind == MaiConversationPartKind::Image) {
            if (!paths.contains(i)) continue;
            ConversationAttachment{"image"}.apply(media, paths.value(i));
            media.text = group.captionFor(i);
        } else if (part.kind != MaiConversationPartKind::Text && part.kind != MaiConversationPartKind::Tool) continue;
        auto row = state_->rows.value(key);
        const bool deferred = !row && state_->rows.contains(key);
        const auto photoSlot = imagePosition >= 0 && media.hasImage ? imagePosition++ : -1;
        // Tool disclosures keep their own duration. A caption uses the IM
        // inline clock; an uncaptioned batch uses the last visible photo.
        const bool hasTime = imageTime ? i == group.timestampIndex() : part.kind == MaiConversationPartKind::Text;
        const auto timestamp = hasTime && message.createdMillis > 0
                                   ? QDateTime::fromMSecsSinceEpoch(message.createdMillis).toString("HH:mm")
                                   : QString();
        if (!row) {
            auto presentation = conversationProtocolPresentation(message, &part, std::move(media), timestamp);
            presentation.availableWidth =
                qMax(1, state_->timeline->viewport()->width() - 2 * ConversationMessageView::timelineHorizontalInset());
            if (part.kind == MaiConversationPartKind::Tool) {
                auto tool = toolPresentation(message, part);
                const bool host = state_->scope.identity.backendId == "host-codex";
                const bool shell = tool.toolName == "commandExecution" || tool.toolName == "fileChange";
                if (state_->capabilities.toolDetails && (!host || shell)) {
                    for (auto field : {ConversationToolField::Input, ConversationToolField::WorkingDirectory,
                                       ConversationToolField::Output, ConversationToolField::Error}) {
                        ConversationToolFieldPresentation value;
                        value.visible = shell ? field != ConversationToolField::Error :
                            field != ConversationToolField::WorkingDirectory || tool.displayName == "Shell";
                        value.canLoad = value.visible;
                        value.button = tr("读取");
                        tool.fields.insert(field, value);
                    }
                }
                if (host && !shell) setHostToolPreview(tool, part);
                state_->tools.insert(key, {tool, {}, {}, part.toolState});
                presentation.tool = std::move(tool);
                if (deferTool) {
                    // A folded history member keeps its original key and tool
                    // data. Its actual widget is needed only on disclosure.
                    if (!deferred) {
                        state_->rows.insert(key, nullptr);
                        state_->order.push_back(key);
                    }
                    continue;
                }
            }
            ConversationMessageView::Actions actions;
            const auto scope = state_->scope;
            QPointer<ConversationSourceView> owner(this);
            actions.isCurrent = [owner, scope] { return owner && owner->state_->binding.accepts(scope); };
            actions.loadToolField = [owner, scope](const ConversationToolFieldRequest& request) {
                if (owner && owner->state_->binding.accepts(scope)) owner->loadToolField(request);
            };
            actions.toolMemberExpansionChanged = [owner, scope, key](const QString&, bool expanded) {
                if (owner && owner->state_->binding.accepts(scope))
                    owner->state_->tools[key].presentation.expanded = expanded;
            };
            // Use the final parent from construction. Reparenting a completed
            // row makes Qt propagate styles through its entire subtree again.
            row = new ConversationMessageView(std::move(presentation), actions, state_->timeline->viewport());
            bindRowActions(row, message.id, part.id);
            state_->rows.insert(key, row);
            // The external connector can recover an earlier message from a
            // final snapshot after later tools are already visible. Insert it
            // at its original turn position, preserving all existing row IDs.
            auto insertion = state_->order.size();
            if (photoSlot >= 0) insertion = qMin(photoSlot, insertion);
            else if (!deferred && !fromHistory && state_->scope.identity.backendId == "host-codex" &&
                message.createdMillis > 0 && !message.turnId.empty()) {
                while (insertion > 0) {
                    const auto& earlierKey = state_->order.at(insertion - 1);
                    auto* earlierRow = state_->rows.value(earlierKey).data();
                    const auto prior = earlierRow ? bytes(earlierRow->logicalMessageId()) :
                        bytes(state_->tools.value(earlierKey).presentation.messageId);
                    const auto it = state_->messages.find(prior);
                    if (it == state_->messages.end() || it->second.turnId != message.turnId ||
                        it->second.createdMillis <= message.createdMillis) break;
                    --insertion;
                }
            }
            const bool reordered = insertion < state_->order.size();
            if (!deferred) state_->order.insert(insertion, key);
            state_->timeline->addWidget(key, row);
            if (!state_->receivedPreviews.isEmpty())
                removePreviewRows(state_->receivedPreviews.take(text(message.id)));
            // Keep one running row after streamed text and tool groups. Do
            // not recreate the spinner or force the user back to the bottom.
            if (state_->turnNotice)
                state_->timeline->moveItemBefore(key, QStringLiteral("creator-turn-notice"));
            if (deferred || reordered) {
                for (auto index = state_->order.indexOf(key) + 1; index < state_->order.size(); ++index) {
                    const auto& next = state_->order.at(index);
                    if (!state_->rows.value(next)) continue;
                    state_->timeline->moveItemBefore(key, next);
                    break;
                }
            }
        } else if (part.kind == MaiConversationPartKind::Image) {
            if (outgoing) row->updateText(media.text);
            row->setTimestamp(timestamp);
        } else if (part.kind == MaiConversationPartKind::Text) {
            row->updateText(text(part.text));
            row->setTimestamp(timestamp);
        } else if (part.kind == MaiConversationPartKind::Tool) {
            auto& stored = state_->tools[key];
            auto updated = toolPresentation(message, part);
            updated.expanded = stored.presentation.expanded;
            updated.fields = stored.presentation.fields;
            const bool changed = stored.status != part.toolState;
            if (changed) {
                // A newly persisted revision must be read from its beginning;
                // old in-flight pages cannot overwrite the completed tool.
                for (auto it = state_->toolRequests.begin(); it != state_->toolRequests.end();)
                    if (rowKey(bytes(it->messageId), bytes(it->partId)) == key)
                        it = state_->toolRequests.erase(it);
                    else
                        ++it;
                stored.cursors.clear();
                stored.pending.clear();
                for (auto& field : updated.fields) {
                    field.text.clear();
                    field.enabled = true;
                    field.canLoad = true;
                    field.button = tr("读取");
                }
            }
            if (state_->scope.identity.backendId == "host-codex" && updated.toolName != "commandExecution" && updated.toolName != "fileChange") {
                setHostToolPreview(updated, part);
                if (part.text.empty() && updated.toolName == "webSearch" && !stored.presentation.note.isEmpty())
                    updated.note = stored.presentation.note;
            }
            stored.status = part.toolState;
            stored.presentation = std::move(updated);
            refreshTool(key);
            if (changed && stored.presentation.expanded && (stored.presentation.toolName == "commandExecution" || stored.presentation.toolName == "fileChange")) {
                const auto tool = stored.presentation;
                for (const auto field : {ConversationToolField::Input, ConversationToolField::WorkingDirectory,
                                         ConversationToolField::Output})
                    loadToolField({tool.messageId, tool.partId, field});
            }
        }
    }
}
void ConversationSourceView::bindRowActions(ConversationMessageView* row, const std::string& messageId,
                                            const std::string& partId) {
    const auto scope = state_->scope;
    const auto key = rowKey(messageId, partId);
    QPointer<ConversationSourceView> owner(this);
    ConversationMessageView::Actions actions;
    actions.isCurrent = [owner, scope] { return owner && owner->state_->binding.accepts(scope); };
    actions.loadToolField = [owner, scope](const ConversationToolFieldRequest& request) {
        if (owner && owner->state_->binding.accepts(scope)) owner->loadToolField(request);
    };
    // Retained pages rebind here too. Read the live row, not the first
    // streaming fragment or a now-detached row from a previous account.
    if (!state_->tools.contains(key)) {
        actions.reply = [owner, scope, key, messageId, view = QPointer<ConversationMessageView>(row)] {
            if (!owner || !view || !owner->state_->binding.accepts(scope)) return;
            auto& state = *owner->state_;
            if (state.rows.value(key) != view || !state.source || !state.capabilities.send ||
                !state.prompts.isEmpty()) return;
            const auto excerpt = ComposerQuote::excerpt(view->quoteText());
            if (excerpt.isEmpty()) return;
            state.quote = {scope.identity.backendId == "maiagent" ? messageId : std::string{}, excerpt};
            state.quoteStrip.label->setText(ComposerQuote::labelText(excerpt));
            owner->refreshComposer();
            state.editor->setFocus();
        };
        actions.openQuote = [owner, scope](const QString& id) {
            if (!owner || !owner->state_->binding.accepts(scope)) return;
            auto& state = *owner->state_;
            for (const auto& key : std::as_const(state.order)) {
                auto target = state.rows.value(key);
                if (target && target->logicalMessageId() == id) {
                    state.timeline->verticalScrollBar()->setValue(qRound(state.timeline->itemRect(key).top()));
                    return;
                }
            }
            owner->inputNotice(tr("原消息未加载"));
        };
    }
    actions.toolExpansionChanged = [owner, scope, key](bool expanded) {
        if (!owner || !owner->state_->binding.accepts(scope)) return;
        auto tool = owner->state_->tools.find(key);
        if (tool == owner->state_->tools.end()) return;
        tool->presentation.expanded = expanded;
        if (!expanded) return;
        // Opening the group is layout only. On the member's own click, load
        // the first slice for just this identity, never advance a cursor.
        const auto value = tool->presentation;
        for (const auto field : {ConversationToolField::Input, ConversationToolField::WorkingDirectory,
                                 ConversationToolField::Output, ConversationToolField::Error}) {
            if (!owner || !owner->state_->binding.accepts(scope)) return;
            if (field == ConversationToolField::WorkingDirectory && value.displayName != "Shell" &&
                value.toolName != "commandExecution") continue;
            const auto slice = value.fields.value(field);
            if (slice.visible && slice.text.isEmpty() && slice.canLoad && slice.enabled &&
                tool->cursors.value(field).empty())
                owner->loadToolField({value.messageId, value.partId, field});
        }
    };
    if (state_->binder && state_->messages.count(messageId) &&
        std::any_of(state_->messages.at(messageId).parts.begin(), state_->messages.at(messageId).parts.end(),
                    [&](const auto& part) { return part.id == partId && part.kind == MaiConversationPartKind::Image; })) {
        state_->binder(row, std::move(actions), {});
    } else if (state_->binder && state_->messages.count(messageId) &&
        std::any_of(
            state_->messages.at(messageId).parts.begin(), state_->messages.at(messageId).parts.end(),
            [&](const auto& part) { return part.id == partId && part.kind == MaiConversationPartKind::Text; })) {
        state_->binder(row, std::move(actions), [owner, scope, messageId, partId](auto complete) {
            if (!owner || !owner->state_->binding.accepts(scope)) {
                complete({}, QStringLiteral("source_changed"));
                return;
            }
            const auto found = owner->state_->messages.find(messageId);
            if (found != owner->state_->messages.end())
                for (const auto& part : found->second.parts)
                    if (part.id == partId) {
                        auto value = conversationProtocolPresentation(found->second, &part);
                        complete(std::move(value.message), {});
                        return;
                    }
            complete({}, QStringLiteral("source_unavailable"));
        });
    } else
        row->updateActions(std::move(actions));
}
void ConversationSourceView::setLocalCatalog(std::vector<MaiConversationModelOption> catalog) {
    state_->catalog = std::move(catalog);
}

void ConversationSourceView::setClearingThread(const QString& thread) {
    state_->clearingThread = thread;
    refreshComposer();
}

bool ConversationSourceView::canClearHistory() const {
    return state_->clearingThread.isEmpty() && !state_->catalog.empty() && state_->source && !state_->draftMode && !state_->running &&
           state_->capabilities.send && state_->pendingInput.empty() && state_->pendingModel.empty() &&
           state_->pendingPolicy.empty() && state_->approvalRows.isEmpty() && state_->prompts.isEmpty() &&
           !state_->order.isEmpty();
}

void ConversationSourceView::historyCleared(const QString& thread) {
    // A late receipt can invalidate an inactive page but cannot select it.
    const auto id = state_->scope.identity;
    if (state_->clearingThread == thread) setClearingThread({});
    const State::PageKey key{id.backendId, id.accountId, bytes(thread)};
    state_->pages.erase(key);
    if (auto it = state_->drafts.find(key); it != state_->drafts.end()) it->second.quote = {};
    if (id.conversationId != bytes(thread) || !state_->source) return;
    // Discard the visible widgets before reattaching. The ordinary page
    // switch would otherwise restore these rows under the unchanged ID.
    state_->timeline->takePage();
    state_->quote = {};
    state_->order.clear();
    setSource(state_->source, id);
}

void ConversationSourceView::browseProvider(const QString& provider) {
    const bool current = provider == state_->activeProvider;
    state_->providerValue->setText(provider);
    state_->modelValue->setText(current ? state_->activeModelTitle : tr("请选择型号"));
    state_->effortValue->setText(current ? state_->activeEffortTitle : tr("选择型号后设置"));
    state_->effort->setEnabled(current && state_->effortOptions->layout()->count() > 0);
    for (auto* button : state_->modelOptions->findChildren<QPushButton*>())
        button->setVisible(provider.isEmpty() || button->property("provider").toString() == provider);
    state_->modelOptions->layout()->invalidate();
}

void ConversationSourceView::showModelState(const MaiConversationModelState& value) {
    if (!state_->pendingModel.empty() && state_->pendingModel != value.requestId) return;
    state_->pendingModel.clear();
    if (!state_->modelState.modelId.empty() && state_->modelState.modelId != value.modelId) {
        showUsage({});
    }
    state_->modelState = value;
    const auto section = [this](QPushButton* summary, QWidget* options, QLabel* label,
                                const QString& current, const QList<QPair<QString, QString>>& entries, bool effort) {
        while (auto* item = options->layout()->takeAt(0)) { delete item->widget(); delete item; }
        summary->setProperty("selectedValue", current);
        label->setText(current);
        for (const auto& entry : entries) {
            const auto id = entry.first;
            const auto& title = entry.second;
            auto* option = new QPushButton(title, options);
            option->setObjectName((effort ? "conversationEffortOption-" : "conversationModelOption-") + id);
            option->setCheckable(true);
            option->setChecked(current == id);
            option->setFixedHeight(UiZoom::s(38));
            if (current == id) label->setText(title);
            options->layout()->addWidget(option);
            connect(option, &QPushButton::clicked, this, [this, option, current, id, effort, summary] {
                option->setChecked(current == id);
                state_->panel->hide();
                if (!summary->isEnabled()) return;
                if (!effort && option->property("newThread").toBool()) {
                    emit newProviderRequested(id);
                    return;
                }
                if (state_->draftMode && !effort) { emit draftRequested(id, {}); return; }
                if (current == id) return;
                // Only the matching authoritative receipt changes the checked option.
                auto change = effort ? MaiConversationModelSelect{state_->modelState.modelId, bytes(id)}
                                     : MaiConversationModelSelect{bytes(id), std::nullopt};
                state_->pendingModel = dispatch(std::move(change));
                refreshComposer();
            });
        }
    };
    QList<QPair<QString, QString>> models, efforts;
    for (const auto& choice : value.choices) {
        models.append({text(choice.id), choice.title.empty() ? text(choice.id) : text(choice.title)});
        if (choice.id != value.modelId || state_->draftMode) continue;
        // ACP requires one of the CLI's advertised values, including for "none".
        if (state_->scope.identity.backendId != "host-antigravity") efforts.append({QString(), tr("默认强度")});
        for (const auto& raw : choice.efforts) {
            const auto level = text(raw).toLower();
            const auto title = level == "low" ? tr("低") : level == "medium" ? tr("中") :
                               level == "high" ? tr("高") : level == "xhigh" ? tr("超高") :
                               level == "max" ? tr("最高") : level == "extra" ? tr("超高") :
                               level == "none" ? tr("无") : text(raw);
            efforts.append({text(raw), title});
        }
    }
    QString provider;
    QHash<QString, QString> providers;
    for (const auto& choice : value.choices) {
        providers.insert(text(choice.id), text(choice.providerTitle));
        if (choice.id == value.modelId) provider = text(choice.providerTitle);
    }
    // An existing thread owns a single credential binding. Other suppliers
    // are offered only as explicit new conversations, never as a silent reroute.
    QSet<QString> external;
    if (!state_->draftMode && !provider.isEmpty()) {
        for (const auto& choice : state_->catalog) {
            const auto group = text(choice.providerTitle);
            const auto id = text(choice.id);
            if (group == provider || group.isEmpty() || providers.contains(id)) continue;
            models.append({id, text(choice.title) + tr(" · 新对话")});
            providers.insert(id, group);
            external.insert(id);
        }
    }
    section(state_->model, state_->modelOptions, state_->modelValue, text(value.modelId), models, false);
    section(state_->effort, state_->effortOptions, state_->effortValue, text(value.effort), efforts, true);
    state_->activeProvider = provider;
    state_->activeModelTitle = state_->modelValue->text();
    state_->activeEffortTitle = state_->draftMode ? tr("选择型号后设置") :
        (value.effort.empty() ? tr("默认强度") : state_->effortValue->text());
    if (state_->draftMode) state_->policyValue->setText(tr("默认请求批准"));
    auto* layout = state_->providerOptions->layout();
    while (auto* item = layout->takeAt(0)) { delete item->widget(); delete item; }
    QSet<QString> groups;
    for (int i = 0; i < models.size(); ++i) {
        const auto& id = models[i].first;
        const auto group = providers.value(id);
        auto* option = state_->modelOptions->layout()->itemAt(i)->widget();
        option->setProperty("provider", group);
        option->setProperty("newThread", external.contains(id));
        if (group.isEmpty() || groups.contains(group)) continue;
        groups.insert(group);
        auto* button = new QPushButton(group, state_->providerOptions);
        button->setObjectName("conversationProviderOption-" + group);
        button->setFixedHeight(UiZoom::s(38));
        button->setCheckable(true);
        button->setChecked(group == provider);
        layout->addWidget(button);
        connect(button, &QPushButton::clicked, this, [this, group, button] {
            button->setChecked(group == state_->activeProvider);
            if (!state_->provider->isEnabled()) return;
            browseProvider(group);
            state_->model->click();
        });
    }
    browseProvider(provider);
    state_->provider->setAccessibleName(tr("模型提供商，%1").arg(provider));
    state_->model->setAccessibleName(tr("主模型，%1").arg(state_->activeModelTitle));
    state_->effort->setAccessibleName(tr("思考强度，%1").arg(state_->activeEffortTitle));
    state_->title->setText(provider.isEmpty() ? state_->modelValue->text() : provider);
    state_->title->setToolTip(state_->sourceTitle + " · " + state_->modelValue->text());
    refreshComposer();
}
// A native tool is a separate backend message. Project only its visibility
// into a run so that real message/turn/part keys continue to own all actions.
void ConversationSourceView::materializeTool(const QString& key) {
    if (state_->rows.value(key) || !state_->tools.contains(key)) return;
    const auto id = bytes(state_->tools.constFind(key)->presentation.messageId);
    const auto message = state_->messages.find(id);
    if (message == state_->messages.end()) return;
    upsert(message->second, true);
}

void ConversationSourceView::refreshToolGroups() {
    if (state_->tools.isEmpty() && state_->groups.isEmpty()) return;
    auto* timeline = state_->timeline;
    timeline->beginBatchUpdates();
    auto previous = std::move(state_->groups);
    state_->groups.clear();
    QSet<QString> expanded, collapsed;
    for (const auto& group : previous)
        if (group.header && group.header->isExpanded())
            for (const auto& member : group.members) expanded.insert(member);
    QSet<ConversationMessageView*> awaitingApproval;
    for (const auto& row : state_->approvalRows)
        if (row) awaitingApproval.insert(row);
    QStringList members, tools, states;
    std::string turn;
    const auto flush = [&] {
        if (!members.isEmpty()) materializeTool(members.front());
        if (members.size() > 1) {
            const auto key = QStringLiteral("tool-run:") + members.front();
            auto group = previous.take(key);
            if (!group.header) {
                group.header = new AgentToolGroupWidget(key, state_->rows.value(members.front()));
                group.header->setObjectName("conversationToolRun");
                auto* button = group.header->disclosureButton();
                const QPointer<AgentToolGroupWidget> header = group.header;
                connect(button, &QPushButton::clicked, this, [this, key, header] {
                    // A retained or retired page cannot toggle its replacement.
                    if (header && state_->groups.value(key).header == header) refreshToolGroups();
                });
            }
            group.members = members;
            const auto origin = state_->scope.identity.backendId == "host-codex"
                                    ? AgentToolOrigin::External : AgentToolOrigin::NativeAgent;
            group.header->setTitle(agentToolGroupTitle(states, tools, origin));
            const bool open = std::any_of(members.cbegin(), members.cend(),
                [&](const QString& member) { return expanded.contains(member); });
            state_->groups.insert(key, group);
            if (open) {
                for (auto member = members.crbegin(); member != members.crend(); ++member)
                    materializeTool(*member);
            }
            for (const auto& member : members) {
                auto* row = state_->rows.value(member).data();
                if (row && !row->presentToolGroup(member == members.front() ? group.header.data() : nullptr,
                                                  members.size(), open))
                    collapsed.insert(member);
            }
        } else if (!members.isEmpty()) {
            if (auto row = state_->rows.value(members.front())) row->presentToolGroup(nullptr, 0, false);
        }
        members.clear(); tools.clear(); states.clear(); turn.clear();
    };
    for (const auto& key : state_->order) {
        const auto tool = state_->tools.constFind(key);
        if (tool == state_->tools.cend() || awaitingApproval.contains(state_->rows.value(key))) {
            flush();
            if (auto row = state_->rows.value(key); row && awaitingApproval.contains(row))
                row->presentToolGroup(nullptr, 0, false);
            continue;
        }
        const auto message = state_->messages.find(bytes(tool->presentation.messageId));
        // A MaiAgent message can contain several tool runs separated by
        // text. The current row is a tool; only adjacent rows may join it.
        if (message == state_->messages.end() || message->second.turnId.empty() || message->second.quote) {
            flush();
            if (auto row = state_->rows.value(key)) row->presentToolGroup(nullptr, 0, false);
            continue;
        }
        const auto name = tool->presentation.toolName;
        const auto status = tool->presentation.state;
        if (turn != message->second.turnId) flush();
        turn = message->second.turnId;
        members.append(key);
        tools.append(name);
        states.append(status);
    }
    flush();
    for (auto it = previous.cbegin(); it != previous.cend(); ++it) {
        if (!it->header) continue;
        it->header->hide();
        it->header->deleteLater();
    }
    timeline->setCollapsedWidgets(collapsed);
    timeline->endBatchUpdates();
}

void ConversationSourceView::refreshTool(const QString& key) {
    const auto tool = state_->tools.constFind(key);
    auto row = state_->rows.value(key);
    if (!row || tool == state_->tools.cend()) return;
    // A native shell tool returns structured arguments. Format a copy only
    // after the last page, keeping the source text and cursor intact. The
    // connector already supplies commandExecution as a literal command.
    auto presentation = tool->presentation;
    if (presentation.toolName == "exec_command" || presentation.toolName == "shell") {
        auto input = presentation.fields.find(ConversationToolField::Input);
        if (input != presentation.fields.end() && !input->canLoad && input->enabled && !input->invalidUtf8)
            input->text = AgentToolDetailRow::parametersText(presentation.toolName, input->text,
                                                             &presentation.shellCommandLength);
    }
    row->updateToolPresentation(presentation);
}
void ConversationSourceView::loadToolField(const ConversationToolFieldRequest& request) {
    if (!state_->capabilities.toolDetails || state_->toolRequests.size() >= 8) return;
    const auto key = rowKey(bytes(request.messageId), bytes(request.partId));
    auto tool = state_->tools.find(key);
    const auto message = state_->messages.find(bytes(request.messageId));
    if (tool == state_->tools.end() || message == state_->messages.end() || message->second.turnId.empty() ||
        tool->pending.contains(request.field))
        return;
    auto field = tool->presentation.fields.find(request.field);
    if (field == tool->presentation.fields.end() || !field->canLoad) return;
    MaiConversationToolRead read;
    read.messageId = bytes(request.messageId);
    read.partId = bytes(request.partId);
    read.turnId = message->second.turnId;
    read.field = request.field == ConversationToolField::Input              ? MaiConversationToolField::Input
                 : request.field == ConversationToolField::WorkingDirectory ? MaiConversationToolField::WorkingDirectory
                 : request.field == ConversationToolField::Error            ? MaiConversationToolField::Error
                                                                            : MaiConversationToolField::Output;
    if (read.field == MaiConversationToolField::Input) {
        if (tool->presentation.toolName == "commandExecution") read.maxBytes = 65536;
        if (tool->presentation.toolName == "fileChange") read.maxBytes = 32768;
    }
    read.cursor = tool->cursors.value(request.field);
    field->enabled = false;
    field->button = tr("读取中…");
    tool->pending.insert(request.field);
    refreshTool(key);
    const auto id = dispatch(std::move(read));
    if (!id.empty()) state_->toolRequests.insert(text(id), request);
}
void ConversationSourceView::closeApproval(const std::string& id) {
    const auto key = text(id);
    if (auto row = state_->approvalRows.take(key)) {
        if (state_->standaloneApprovals.remove(key))
            delete row;
        else {
            row->updatePermission(std::nullopt);
            // Restore ordinary field disclosure after a temporary live
            // approval replaced its actions. Retired sources stay detached.
            const auto parts = row->toolPartIds();
            if (state_->source && parts.size() == 1)
                bindRowActions(row, bytes(row->logicalMessageId()), bytes(parts.front()));
        }
    }
    for (auto it = state_->pendingApprovals.begin(); it != state_->pendingApprovals.end();)
        if (it.value() == key)
            it = state_->pendingApprovals.erase(it);
        else
            ++it;
    refreshLiveControls();
}
void ConversationSourceView::refreshLiveControls() {
    refreshComposer();
    if (!state_->standaloneApprovals.isEmpty())
        state_->controls->setMaximumHeight(qMin(UiZoom::s(280), state_->questions->sizeHint().height()));
    state_->controls->setVisible(!state_->standaloneApprovals.isEmpty());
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
    materializeTool(rowKey(approval.messageId, approval.partId));
    auto row = state_->rows.value(rowKey(approval.messageId, approval.partId));
    if (row && !row->toolPartIds().contains(text(approval.partId))) row = nullptr;
    if (row) {
        const auto toolKey = rowKey(approval.messageId, approval.partId);
        actions.loadToolField = [owner, scope](const ConversationToolFieldRequest& request) {
            if (owner && owner->state_->binding.accepts(scope)) owner->loadToolField(request);
        };
        actions.toolMemberExpansionChanged = [owner, scope, toolKey](const QString&, bool expanded) {
            if (owner && owner->state_->binding.accepts(scope))
                owner->state_->tools[toolKey].presentation.expanded = expanded;
        };
        row->updateActions(std::move(actions));  // Real permission composition change, not streamed metadata.
        row->updatePermission(std::move(permission));
    } else {
        // A live control is not another backend message. Empty message/fragment
        // IDs intentionally keep this outside timeline identity and forwarding.
        ConversationMessageView::Presentation presentation;
        presentation.message.id.clear();
        presentation.message.direction = RemoteIMMessageDirection::Incoming;
        presentation.permission = std::move(permission);
        const auto margins = state_->questions->contentsMargins();
        // Until first show the hidden viewport still has Qt's placeholder
        // width. Measure against the transcript to avoid a spurious tall first frame.
        const int width = state_->controls->isHidden() ? state_->controls->parentWidget()->width()
                                                       : state_->controls->viewport()->width();
        presentation.availableWidth = qMax(1, width - margins.left() - margins.right());
        row = new ConversationMessageView(std::move(presentation), std::move(actions));
        state_->standaloneApprovals.insert(id);
        state_->questions->addWidget(row);
    }
    state_->approvalRows.insert(id, row);
    refreshLiveControls();
}
void ConversationSourceView::showQuestion(const MaiConversationQuestion& question) {
    if (!state_->capabilities.questions || question.questionId.empty() || question.fields.empty()) return;
    for (const auto& live : state_->prompts)
        if (live.questionId == question.questionId) return;
    state_->prompts.append(question);
    if (state_->prompts.size() != 1) return;
    state_->savedDraft = state_->editor->toPlainText();
    presentQuestion();
}

void ConversationSourceView::questionLine(const QString& value, bool outgoing) {
    // Presentation-only lines. The original question ID is sent separately
    // and the reply never starts a second user turn.
    MaiConversationMessage line;
    line.id = std::string(outgoing ? "reply/" : "question/") +
        state_->prompts.front().questionId + "/" + std::to_string(state_->answers.size());
    if (outgoing) {
        line.role = MaiConversationRole::User;
        line.direction = MaiConversationDirection::Outgoing;
        line.delivery = MaiConversationDelivery::Sent;
    }
    line.createdMillis = line.completedMillis = QDateTime::currentMSecsSinceEpoch();
    line.parts.push_back({line.id, MaiConversationPartKind::Text, bytes(value)});
    upsert(line);
}

void ConversationSourceView::presentQuestion() {
    const auto& field = state_->prompts.front().fields.at(state_->answers.size());
    QString body = text(field.prompt);
    for (size_t i = 0; i < field.options.size(); ++i) {
        const auto& option = field.options[i];
        body += QStringLiteral("\n\n%1. %2").arg(i + 1).arg(text(option.label));
        if (!option.description.empty()) body += QStringLiteral(" — ") + text(option.description);
    }
    questionLine(body, false);
    state_->editor->clear();
    state_->editor->setPlaceholderText(field.options.empty() ? tr("输入回答…") : tr("输入回答或选项编号…"));
    state_->editor->setVisible(!field.secret);
    state_->secret->clear();
    state_->secret->setVisible(field.secret);
    state_->secret->setEnabled(true);
    if (field.secret) state_->secret->setFocus();
    else state_->editor->setFocus();
    refreshLiveControls();
    updateTurnNotice();
    state_->timeline->scrollToBottom();
}

void ConversationSourceView::answerQuestion() {
    if (state_->prompts.isEmpty() || !state_->pendingAnswer.empty() || !state_->source ||
        !state_->capabilities.questions) return;
    const auto& question = state_->prompts.front();
    const auto& field = question.fields.at(state_->answers.size());
    auto value = field.secret ? state_->secret->text() : state_->editor->toPlainText().trimmed();
    if (value.isEmpty()) return;
    bool number = false;
    const unsigned index = value.toUInt(&number);
    if (!field.secret && number && index && index <= field.options.size())
        value = text(field.options[index - 1].label);
    state_->status->clear();
    state_->status->hide();
    if (state_->answers.size() + 1 < question.fields.size()) {
        if (!field.secret) questionLine(value, true);
        state_->answers.push_back({bytes(value)});
        return presentQuestion();
    }
    MaiConversationQuestionAnswer response{question.questionId, state_->answers};
    response.answers.push_back({bytes(value)});
    state_->pendingAnswer = dispatch(std::move(response));
    state_->editor->setReadOnly(true);
    state_->secret->setEnabled(false);
    refreshComposer();
}

void ConversationSourceView::closeQuestion(const std::string& id) {
    for (qsizetype i = 0; i < state_->prompts.size(); ++i) {
        if (state_->prompts.at(i).questionId != id) continue;
        if (i) { state_->prompts.removeAt(i); return; }
        if (!state_->pendingAnswer.empty() && state_->secret->isHidden())
            questionLine(state_->editor->toPlainText(), true);
        state_->prompts.removeFirst();
        state_->answers.clear();
        state_->pendingAnswer.clear();
        state_->editor->setReadOnly(false);
        if (!state_->prompts.isEmpty()) return presentQuestion();
        state_->secret->clear();
        state_->secret->hide();
        state_->editor->show();
        state_->editor->setPlaceholderText(state_->placeholder);
        state_->editor->setPlainText(std::exchange(state_->savedDraft, QString()));
        state_->editor->moveCursor(QTextCursor::End);
        refreshLiveControls();
        return;
    }
}

void ConversationSourceView::readOlder() {
    if (!state_->source || !state_->pendingHistory.empty() || !state_->capabilities.history) return;
    if (state_->remainder.empty()) {
        dispatch(MaiConversationHistoryRead{state_->cursor, kHistorySlots});
        return;
    }
    // Keep the previous cursor and spill until the whole request succeeds,
    // so a failed continuation can be retried without skipping records.
    acceptHistory({{}, state_->remainder, state_->cursor, !state_->cursor.empty()});
}

bool ConversationSourceView::acceptHistory(MaiConversationHistoryResult page) {
    auto& batch = state_->history;
    bool lastWasTool = false;
    while (!page.messages.empty()) {
        auto& message = page.messages.back();
        if (state_->liveMessages.count(message.id) || !batch.ids.insert(message.id).second) {
            page.messages.pop_back();
            continue;
        }
        const auto key = historyGroup(message);
        if (!batch.counter.include(key)) break;
        lastWasTool = key.has_value();
        batch.newestFirst.push_back(std::move(message));
        page.messages.pop_back();
    }
    // A raw page can stop inside the last run. Read ahead through the
    // original opaque cursor and keep only the unused prefix for next time.
    if (!state_->restoringHistory && page.messages.empty() && page.hasMore &&
        (batch.counter.count() < kHistorySlots || lastWasTool)) {
        if (page.nextCursor.empty() || !batch.cursors.insert(page.nextCursor).second ||
            batch.cursors.size() > 64) {
            batch.reset();
            state_->older->setEnabled(true);
            state_->older->show();
            emit sourceError("history_cursor_invalid");
            return false;
        }
        dispatch(MaiConversationHistoryRead{page.nextCursor, kHistorySlots});
        return false;
    }

    state_->older->setEnabled(true);
    state_->older->hide();
    auto* bar = state_->timeline->verticalScrollBar();
    const int before = bar->maximum();
    const int offset = bar->value();
    const bool keepReading = !state_->order.isEmpty() && offset < before - 2;
    const auto anchor = state_->order.isEmpty() ? QString() : state_->order.front();
    QString readingKey;
    qreal readingTop = 0;
    if (state_->restoringHistory && keepReading) {
        for (const auto& key : std::as_const(state_->order)) {
            const auto rect = state_->timeline->itemRect(key);
            if (rect.isEmpty() || rect.bottom() <= offset) continue;
            readingKey = key;
            readingTop = rect.top();
            break;
        }
    }
    state_->timeline->beginBatchUpdates();
    const auto previousSize = state_->order.size();
    std::optional<std::string> previousGroup;
    for (auto it = batch.newestFirst.crbegin(); it != batch.newestFirst.crend(); ++it) {
        const auto group = historyGroup(*it);
        upsert(*it, true, group && group == previousGroup && it->parts.size() == 1);
        previousGroup = group;
    }
    if (state_->restoringHistory && previousSize) {
        // This is the newest page, not an upward scroll. Merge newly discovered
        // rows before their next retained neighbour, or before the first live
        // push of this activation. Preserve existing widget and selection IDs.
        QStringList merged = state_->order.mid(0, previousSize);
        auto at = merged.size();
        for (qsizetype i = 0; i < merged.size(); ++i) {
            if (!state_->restoredKeys.contains(merged[i])) { at = i; break; }
        }
        const QSet<QString> added(state_->order.cbegin() + previousSize, state_->order.cend());
        for (const auto& message : batch.newestFirst) {
            for (auto part = message.parts.crbegin(); part != message.parts.crend(); ++part) {
                const auto key = rowKey(message.id, part->id);
                if (added.contains(key)) {
                    merged.insert(at, key);
                } else if (state_->restoredKeys.contains(key)) {
                    const auto position = merged.indexOf(key);
                    if (position >= 0) at = position;
                }
            }
        }
        // Deferred tool members have no widget until expanded. Anchor only
        // against materialized rows, while retaining all keys in logical order.
        QString next;
        for (auto it = merged.crbegin(); it != merged.crend(); ++it) {
            if (!state_->rows.value(*it)) continue;
            if (added.contains(*it) && !next.isEmpty()) state_->timeline->moveItemBefore(*it, next);
            next = *it;
        }
        state_->order = std::move(merged);
    } else if (previousSize) {
        for (auto index = previousSize; index < state_->order.size(); ++index) {
            const auto& key = state_->order.at(index);
            if (state_->rows.value(key)) state_->timeline->moveItemBefore(key, anchor);
        }
        std::rotate(state_->order.begin(), state_->order.begin() + previousSize, state_->order.end());
    }
    // Commit group headers, row visibility and dividers in the same layout.
    // Use the position at delivery time, after any intervening wheel steps.
    refreshToolGroups();
    state_->timeline->endBatchUpdates();
    if (!readingKey.isEmpty())
        bar->setValue(offset + qRound(state_->timeline->itemRect(readingKey).top() - readingTop));
    else if (keepReading) bar->setValue(offset + bar->maximum() - before);
    state_->restoredKeys.clear();
    if (!state_->restoringHistory) {
        state_->remainder = std::move(page.messages);
        state_->cursor = page.hasMore ? std::move(page.nextCursor) : std::string{};
        state_->hasMore = !state_->remainder.empty() || !state_->cursor.empty();
    }
    batch.reset();
    state_->restoringHistory = false;
    // A resumed turn can publish activity before its first visible history page.
    if (state_->running) updateTurnNotice();
    return true;
}

void ConversationSourceView::receive(MaiConversationEvent event) {
    if (!state_->binding.deliver(event)) return;
    if (const auto* caps = std::get_if<MaiConversationCapabilities>(&event.body)) {
        const bool first = !state_->capabilities.history && caps->history;
        state_->capabilities = *caps;
        refreshComposer();
        if (state_->running) updateTurnNotice();
        if (first) dispatch(MaiConversationHistoryRead{{}, kHistorySlots});
    } else if (const auto* usage = std::get_if<MaiConversationUsage>(&event.body)) {
        showUsage(*usage);
    } else if (const auto* model = std::get_if<MaiConversationModelState>(&event.body)) {
        showModelState(*model);
        // Only an unchanged, explicitly submitted draft can cross the asynchronous
        // create boundary, and only after its original model has been confirmed.
        if (std::exchange(state_->firstSubmission,false)) {
            const bool submit = state_->submittedRevision == state_->attachmentRevision && state_->firstText == state_->editor->toPlainText() &&
                state_->firstModel == text(model->modelId) && state_->capabilities.send && !state_->running;
            state_->firstText.clear();
            if (submit) sendText();
        }
    } else if (const auto* policy = std::get_if<MaiConversationPermissionState>(&event.body)) {
        if (!state_->capabilities.permissionSettings ||
            (!state_->pendingPolicy.empty() && state_->pendingPolicy != policy->requestId)) return;
        // A fresh observation after rejection should leave the failure visible.
        // Only a successful retry dismisses the matching error.
        if (!state_->pendingPolicy.empty() && state_->status->text() == tr("权限未能切换，请检查会话状态或策略限制")) {
            state_->status->clear();
            state_->status->hide();
        }
        state_->pendingPolicy.clear();
        state_->currentPolicy = policy->policy;
        state_->hostPolicyKnown = state_->scope.identity.backendId == "host-codex";
        QString selected = state_->hostPolicyKnown ? tr("宿主自定义") : tr("当前策略不可调整");
        for (auto* option : state_->policyOptions->findChildren<QPushButton*>(QString(), Qt::FindDirectChildrenOnly)) {
            const auto value = static_cast<MaiConversationPermissionPolicy>(option->property("policy").toInt());
            option->setChecked(value == state_->currentPolicy);
            if (option->isChecked()) selected = option->text();
        }
        state_->policyValue->setText(selected);
        state_->policy->setAccessibleName(tr("操作权限，%1").arg(selected));
        state_->policy->setProperty("selectedValue", selected);
        refreshComposer();
    } else if (const auto* message = std::get_if<MaiConversationMessage>(&event.body)) {
        upsert(*message);
        if (state_->running && (message->turnId == state_->activeTurn ||
                               message->id == state_->promptRowId)) updateTurnNotice();
    } else if (const auto* removed = std::get_if<MaiConversationMessageRemoved>(&event.body)) {
        removeMessage(removed->messageId);
        if (state_->running) updateTurnNotice();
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
        if (state_->running && !state_->turnNotice && !state_->stop->isEnabled()) updateTurnNotice();
    } else if (const auto* page = std::get_if<MaiConversationHistoryResult>(&event.body)) {
        if (state_->pendingHistory.empty() || page->requestId != state_->pendingHistory) return;
        state_->pendingHistory.clear();
        if (!acceptHistory(std::move(std::get<MaiConversationHistoryResult>(event.body)))) return;
    } else if (const auto* page = std::get_if<MaiConversationToolPage>(&event.body)) {
        const auto request = state_->toolRequests.find(text(page->requestId));
        if (request == state_->toolRequests.end()) return;
        const auto target = *request;
        const auto expected = target.field == ConversationToolField::Input ? MaiConversationToolField::Input
                              : target.field == ConversationToolField::WorkingDirectory
                                  ? MaiConversationToolField::WorkingDirectory
                              : target.field == ConversationToolField::Error ? MaiConversationToolField::Error
                                                                             : MaiConversationToolField::Output;
        if (page->messageId != bytes(target.messageId) || page->partId != bytes(target.partId) ||
            page->field != expected)
            return;
        state_->toolRequests.erase(request);
        const auto key = rowKey(page->messageId, page->partId);
        auto tool = state_->tools.find(key);
        if (tool == state_->tools.end()) return;
        auto& field = tool->presentation.fields[target.field];
        tool->pending.remove(target.field);
        field.enabled = true;
        std::size_t preparedBytes = 0;
        for (const auto& value : state_->tools)
            for (const auto& prepared : value.presentation.fields)
                preparedBytes += std::size_t(prepared.text.toUtf8().size());
        if (std::size_t(field.text.toUtf8().size()) + page->text.size() > 256 * 1024 ||
            preparedBytes + page->text.size() > 4 * 1024 * 1024) {
            field.canLoad = false;
            field.button.clear();
            tool->presentation.note = tr("详情达到当前显示上限");
        } else {
            field.text += text(page->text);
            tool->cursors[target.field] = page->nextCursor;
            field.canLoad = page->hasMore;
            if (target.field == ConversationToolField::Error || tool->presentation.toolName == "commandExecution")
                field.visible = !field.text.isEmpty() || field.canLoad;
            field.button = page->hasMore ? tr("继续读取") : QString();
        }
        refreshTool(key);
    } else if (const auto* bound = std::get_if<MaiConversationInputTurn>(&event.body)) {
        if (state_->pendingInput.empty() || bound->requestId != state_->pendingInput ||
            bound->turnId.empty() || !state_->pendingInputTurn.empty()) return;
        state_->pendingInputTurn = bound->turnId;
        if (bound->turnId == state_->terminalBeforeBinding) {
            clearInputPreview();
            state_->pendingInput.clear();
            if (state_->turnNotice && state_->turnNotice->objectName() == "agentThinkingCard")
                updateTurnNotice();
            refreshComposer();
        }
        return;
    } else if (const auto* receipt = std::get_if<MaiConversationInputReceipt>(&event.body)) {
        if (!state_->pendingInput.empty() && receipt->requestId == state_->pendingInput) {
            if (!state_->inputPreviewKeys.isEmpty()) {
                // Even an identical string typed again is a new draft.
                clearInputPreview(receipt->messageId);
            } else if (state_->prompts.isEmpty()) {
                if (state_->editor->toPlainText() == state_->pendingDraft) state_->editor->clear();
            } else if (state_->savedDraft == state_->pendingDraft) state_->savedDraft.clear();
            state_->promptRowId = receipt->messageId;
            state_->pendingInput.clear();
            state_->status->clear();
            state_->status->hide();
            state_->running = true;
            updateTurnNotice();
            refreshComposer();
        }
    } else if (const auto* approval = std::get_if<MaiConversationApproval>(&event.body)) {
        showApproval(*approval);
    } else if (const auto* removed = std::get_if<MaiConversationApprovalRemoved>(&event.body)) {
        closeApproval(removed->permissionId);
    } else if (const auto* question = std::get_if<MaiConversationQuestion>(&event.body)) {
        showQuestion(*question);
    } else if (const auto* closed = std::get_if<MaiConversationQuestionRemoved>(&event.body)) {
        closeQuestion(closed->questionId);
    } else if (const auto* outcome = std::get_if<MaiConversationTurnOutcome>(&event.body)) {
        // A terminal event without a user item releases only its own submission.
        // Leave the editor untouched: there is no receipt proving it was stored.
        if (!state_->pendingInput.empty() && !outcome->turnId.empty()) {
            if (state_->pendingInputTurn == outcome->turnId) {
                clearInputPreview();
                state_->pendingInput.clear();
            } else if (state_->pendingInputTurn.empty()) state_->terminalBeforeBinding = outcome->turnId;
        }
        if (!state_->activeTurn.empty() && state_->activeTurn != outcome->turnId) {
            refreshComposer();
            return;
        }
        applyActivity({outcome->turnId, false});
        if (outcome->state == MaiConversationTurnState::Failed) {
            const auto& code = outcome->failureCode.empty() || outcome->failureCode == "model_request_failed"
                ? state_->modelFailure : outcome->failureCode;
            updateTurnNotice(modelFailureText(code));
        }
        emit turnFinished();
        return;
    } else if (const auto* failure = std::get_if<MaiConversationFailure>(&event.body)) {
        // Runtime events fan out to every subscriber on the thread. A
        // failed background read or another client's action is not a failed
        // composer submission. Keep terminal and resync errors authoritative.
        const auto& request = failure->requestId;
        const bool resync = failure->code == "source_resync_required";
        if (!resync && !request.empty() && request != state_->pendingInput &&
            request != state_->pendingModel && request != state_->pendingPolicy &&
            request != state_->pendingHistory && request != state_->pendingAnswer &&
            request != state_->pendingStop && !state_->pendingApprovals.contains(text(request)) &&
            !state_->toolRequests.contains(text(request))) return;
        state_->firstSubmission = false;
        state_->firstText.clear();
        if (failure->requestId.empty() && state_->running && failure->code != "source_resync_required") {
            // A later untyped event must not erase a specific rejection for this turn.
            if (!failure->code.empty() && failure->code != "model_request_failed")
                state_->modelFailure = failure->code;
            return; // The terminal event ends this turn; never end it on a warning.
        }
        const bool policyFailed = !state_->pendingPolicy.empty() && state_->pendingPolicy == failure->requestId;
        if (policyFailed) {
            state_->pendingPolicy.clear();
            refreshComposer();
        }
        const bool modelFailed = !request.empty() && request == state_->pendingModel;
        const bool stopFailed = !request.empty() && request == state_->pendingStop;
        const bool historyFailed = !request.empty() && request == state_->pendingHistory;
        const bool detailFailed = state_->toolRequests.contains(text(request));
        if (stopFailed) state_->pendingStop.clear();
        if (modelFailed) {
            state_->pendingModel.clear();
            showModelState(state_->modelState);
        }
        const auto toolRequest = state_->toolRequests.find(text(failure->requestId));
        if (toolRequest != state_->toolRequests.end()) {
            const auto target = *toolRequest;
            state_->toolRequests.erase(toolRequest);
            const auto key = rowKey(bytes(target.messageId), bytes(target.partId));
            if (auto tool = state_->tools.find(key); tool != state_->tools.end()) {
                tool->pending.remove(target.field);
                tool->cursors.remove(target.field);
                auto& field = tool->presentation.fields[target.field];
                field.text.clear();
                field.enabled = true;
                field.canLoad = true;
                field.button = tr("重新读取");
                refreshTool(key);
            }
        }
        const auto approval = state_->pendingApprovals.take(text(failure->requestId));
        if (auto row = state_->approvalRows.value(approval))
            row->setPermissionState(ConversationMessageView::ApprovalState::Available);
        if (!state_->pendingHistory.empty() && failure->requestId == state_->pendingHistory) {
            state_->pendingHistory.clear();
            state_->history.reset();
            state_->restoringHistory = false;
            state_->older->setEnabled(true);
            state_->older->show();
        }
        const bool answerFailed = !request.empty() && request == state_->pendingAnswer;
        if (answerFailed) {
            state_->pendingAnswer.clear();
            state_->editor->setReadOnly(false);
            state_->secret->setEnabled(true);
            refreshComposer();
        }
        if (failure->code == "source_resync_required") {
            clearInputPreview();
            state_->pendingInput.clear();
            state_->capabilities.send = false;
            refreshComposer();
            state_->send->setEnabled(false);
            // A lost transcript must still permit an explicit session Stop.
            // No completion is inferred from successfully queuing that request.
            state_->stop->setEnabled(state_->capabilities.interrupt);
            const bool connector = state_->scope.identity.backendId == "host-codex";
            state_->stop->setVisible(state_->capabilities.interrupt && !connector);
            if (connector) refreshComposer();
        }
        const bool inputFailed = !request.empty() && request == state_->pendingInput;
        if (inputFailed) {
            state_->awaitingPromptRow = false;
            clearInputPreview({}, true);
            state_->pendingInput.clear();
            refreshComposer();
        }
        if (resync) {
            if (state_->turnNotice) {
                state_->timeline->removeItem("creator-turn-notice");
                state_->turnNotice = nullptr;
            }
        } else updateTurnNotice();
        state_->status->setText(failure->code == "image_unavailable" ? tr("无法保存图片，请检查会话工作目录") :
                                failure->code == "image_cancelled" ? tr("已取消图片发送") :
                                resync ? tr("会话同步中断，请重新打开对话") :
                                answerFailed ? tr("回答未提交，请重试") :
                                inputFailed ? tr("消息未发送，请重试") :
                                policyFailed ? tr("权限未能切换，请检查会话状态或策略限制") :
                                modelFailed ? tr("模型设置未生效，请重试") :
                                stopFailed ? tr("未能停止当前任务") :
                                historyFailed ? tr("未能载入历史消息") :
                                detailFailed ? tr("未能读取工具详情") :
                                !approval.isEmpty() ? tr("审批未提交，请重试") : tr("会话状态异常，请重新打开对话"));
        state_->status->show();
        if (state_->welcome) state_->welcome->hide();
        emit sourceError(text(failure->code));
        return;
    }
    if (state_->running && (std::holds_alternative<MaiConversationApproval>(event.body) ||
        std::holds_alternative<MaiConversationApprovalRemoved>(event.body) ||
        std::holds_alternative<MaiConversationQuestion>(event.body) ||
        std::holds_alternative<MaiConversationQuestionRemoved>(event.body))) updateTurnNotice();
    // Pure text deltas and detail pages cannot change tool membership.
    if (std::holds_alternative<MaiConversationMessage>(event.body) ||
        std::holds_alternative<MaiConversationMessageRemoved>(event.body) ||
        std::holds_alternative<MaiConversationLiveSnapshot>(event.body) ||
        std::holds_alternative<MaiConversationApproval>(event.body) ||
        std::holds_alternative<MaiConversationApprovalRemoved>(event.body))
        refreshToolGroups();
    if (state_->welcome) {
        const bool empty = !state_->turnNotice && state_->capabilities.send && state_->pendingInput.empty() && state_->rows.isEmpty() && !state_->running && state_->pendingHistory.empty() &&
            state_->prompts.isEmpty() && state_->approvalRows.isEmpty() && state_->status->text().isEmpty();
        state_->welcome->setVisible(empty);
        if (empty) state_->welcome->raise();
    }
}

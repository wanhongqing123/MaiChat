#include "ui/ConversationProtocolPresentation.h"
#include "model/ConversationAttachment.h"
#include "agent/DesktopAccountModelClient.h"
// 文件作用：呈现远端 Session 的可见记录；普通输入按原问题或任务投递，权限决定独立发往所属设备。
#include "ui/UiPalette.h"
#include "ui/DraftAttachmentStrip.h"
#include "ui/MessageImageLoader.h"
#include "agent/RemoteAgentPanel.h"
#include "agent/AgentTaskButton.h"
#include "ui/MessageContextMenu.h"
#include "ui/ConversationHistoryTrigger.h"

#include "MaiCloudDriveClient.h"
#include "MaiCloudModelCatalog.h"
#include "MaiSessionRecordCodec.h"
#include "MaiSessionTaskManagement.h"
#include "agent/AgentContextUsagePresentation.h"
#include "agent/AgentSessionTaskDialog.h"

#include "../../../History/MaiReceivedCommand.h"
#include <QCache>
#include <QDateTime>
#include <QCoreApplication>
#include <QCryptographicHash>
#include <QEvent>
#include <QDir>
#include <QFileDialog>
#include <QFileInfo>
#include <QFile>
#include <QFrame>
#include <QFutureWatcher>
#include <QSaveFile>
#include <QScreen>
#include <QScrollBar>
#include <QGuiApplication>
#include <QStandardPaths>
#include <QJsonDocument>
#include <QHBoxLayout>
#include <QIcon>
#include <QImage>
#include <QJsonArray>
#include <QKeyEvent>
#include <QLabel>
#include <QList>
#include <QMap>
#include <QMimeData>
#include <QMouseEvent>
#include <QPainter>
#include <QPixmap>
#include <QPointer>
#include <QPushButton>
#include <QProgressBar>
#include <QRegularExpression>
#include <QSet>
#include <QStringList>
#include <QStringConverter>
#include <QTimer>
#include <QUuid>
#include <QUrl>
#include <QVBoxLayout>
#include <QtConcurrent/QtConcurrentRun>
#include <limits>

#include <algorithm>
#include <atomic>
#include <cmath>

#include "agent/AgentToolGroupWidget.h"
#include "agent/AgentToolDetailRow.h"
#include "markdown/MarkdownView.h"
#include "ui/ComposerTextEdit.h"
#include "ui/ComposerDictation.h"
#include "ui/WorkModePicker.h"
#include <QScrollArea>
#include "ui/ConnectorCommandButton.h"
#include "ui/ConversationActivityLine.h"
#include "ui/CreatorSurface.h"
#include "ui/ComposerResizeSplitter.h"
#include "ui/UiZoom.h"
#include "ui/ComposerQuote.h"
#include "ui/DesktopRasterImage.h"
#include "agent/DesktopSessionAttachments.h"

namespace {

// Eight complete 95 KiB messages plus bounded control state fit the shared
// 1 MiB response receiver. Requests and end-of-history detection must agree.
constexpr int kRemoteHistoryPageSize = 8;

bool taskInteger(const QJsonValue& value, qint64 minimum, qint64 maximum) {
    if (!value.isDouble()) return false;
    const double number = value.toDouble();
    return std::isfinite(number) && std::floor(number) == number && number >= double(minimum) &&
           number <= double(maximum);
}

bool taskSummary(const QJsonObject& task) {
    return task.value(QStringLiteral("task_id")).isString() &&
           maiIsSessionTaskManagementIdentity(task.value(QStringLiteral("task_id")).toString().toStdString()) &&
           task.value(QStringLiteral("title")).isString() &&
           task.value(QStringLiteral("title")).toString().toUtf8().size() <= 240 &&
           task.value(QStringLiteral("status")).isString() &&
           task.value(QStringLiteral("status")).toString().size() <= 32 &&
           taskInteger(task.value(QStringLiteral("revision")), 1, 9007199254740991LL) &&
           taskInteger(task.value(QStringLiteral("execute_at_utc_ms")), 1, 9007199254740991LL);
}

struct ImageCancellation {
    std::atomic_bool canceled{false};
    MaiCloudDriveCancel* transfer = mai_cloud_drive_cancel_create();
    ~ImageCancellation() { mai_cloud_drive_cancel_destroy(transfer); }
    void cancel() {
        canceled = true;
        mai_cloud_drive_cancel_request(transfer);
    }
};

QString sessionKey(const QJsonObject& value) {
    return value.value(QStringLiteral("device_slot")).toString() + QLatin1Char(':') +
           value.value(QStringLiteral("login_session_id")).toString() + QLatin1Char(':') +
           value.value(QStringLiteral("id")).toString();
}

// Same owner and revision tuple as the mobile receivers. Never key local
// command data by a visible label or by the currently selected widget.
QByteArray receivedIdentity(const QString& account,const QJsonObject& room,const QJsonObject& tool) {
    if (account.isEmpty() || !tool["detailsAvailable"].toBool() ||
        (!room["account_id"].toString().isEmpty() && room["account_id"]!=account)) return {};
    const auto epoch=room["invoke_epoch"].toString();
    const auto name=tool["tool"].toString();
    if (epoch.isEmpty() || !QStringList{"commandExecution","exec_command","shell","shell_input","write_stdin"}.contains(name) ||
        !QStringList{"completed","error","declined","canceled","failed"}.contains(tool["state"].toString())) return {};
    const QJsonArray fields{account,room["device_slot"],room["login_session_id"],room["id"],epoch,
        tool["messageId"],tool["id"],tool["detailRevision"],name,tool["callId"].toString(),tool["state"]};
    return QJsonDocument(fields).toJson(QJsonDocument::Compact);
}

QByteArray commandDatabase() {
    const auto dir=QStandardPaths::writableLocation(QStandardPaths::AppLocalDataLocation);
    if (dir.isEmpty() || !QDir().mkpath(dir)) return {};
    return (dir+"/received-commands.sqlite").toUtf8();
}

const QStringList& sessionModelChoices() {
    static const auto models = DesktopAccountModelClient::supportedModels();
    return models;
}

bool validModelOwner(const QJsonObject& value) {
    return !value.value(QStringLiteral("id")).toString().isEmpty() &&
           !value.value(QStringLiteral("device_slot")).toString().isEmpty() &&
           !value.value(QStringLiteral("login_session_id")).toString().isEmpty();
}

bool sameModelRoom(const QJsonObject& first, const QJsonObject& second) {
    return first.value(QStringLiteral("id")) == second.value(QStringLiteral("id")) &&
           first.value(QStringLiteral("device_slot")) == second.value(QStringLiteral("device_slot"));
}

QString sessionEffortTitle(const QString& effort) {
    if (effort == QStringLiteral("low")) return QStringLiteral("低");
    if (effort == QStringLiteral("medium")) return QStringLiteral("中");
    if (effort == QStringLiteral("high")) return QStringLiteral("高");
    if (effort == QStringLiteral("xhigh")) return QStringLiteral("超高");
    if (effort == QStringLiteral("max")) return QStringLiteral("最高");
    if (effort.isEmpty()) return QStringLiteral("跟随默认");
    return effort;
}

QString questionText(const QJsonObject& input) {
    QString text = input.value(QStringLiteral("question")).toString();
    if (text.isEmpty()) return {};
    int index = 0;
    for (const QJsonValue& option : input.value(QStringLiteral("options")).toArray())
        text += QStringLiteral("\n%1. %2").arg(++index).arg(option.toString());
    return text;
}

QString questionPartText(const QJsonObject& part) {
    if (part.value(QStringLiteral("kind")) != QStringLiteral("tool") ||
        part.value(QStringLiteral("tool")) != QStringLiteral("question"))
        return {};
    const QJsonValue input = part.value(QStringLiteral("input"));
    return questionText(input.isObject() ? input.toObject()
                                         : QJsonDocument::fromJson(input.toString().toUtf8()).object());
}

QString questionPartId(const QJsonObject& question) {
    const QString part = question.value(QStringLiteral("partId")).toString();
    return part.isEmpty() ? QStringLiteral("question-part:") + question.value(QStringLiteral("id")).toString() : part;
}

QJsonObject questionMessage(const QJsonObject& question) {
    const QString input = QString::fromUtf8(
        QJsonDocument(QJsonObject{{QStringLiteral("question"), question.value(QStringLiteral("question"))},
                                  {QStringLiteral("options"), question.value(QStringLiteral("options"))}})
            .toJson(QJsonDocument::Compact));
    return {
        {QStringLiteral("id"), QStringLiteral("pending-question:") + question.value(QStringLiteral("id")).toString()},
        {QStringLiteral("role"), QStringLiteral("assistant")},
        {QStringLiteral("created"), question.value(QStringLiteral("asked"))},
        {QStringLiteral("questionProjection"), true},
        {QStringLiteral("parts"), QJsonArray{QJsonObject{{QStringLiteral("id"), questionPartId(question)},
                                                         {QStringLiteral("kind"), QStringLiteral("tool")},
                                                         {QStringLiteral("tool"), QStringLiteral("question")},
                                                         {QStringLiteral("state"), QStringLiteral("running")},
                                                         {QStringLiteral("input"), input}}}}};
}

double coreIdTime(const QString& id) {
    if ((!id.startsWith(QStringLiteral("prt_")) && !id.startsWith(QStringLiteral("msg_"))) || id.size() < 14) return 0;
    const QString alphabet = QStringLiteral("0123456789ABCDEFGHJKMNPQRSTVWXYZ");
    quint64 value = 0;
    for (const QChar ch : id.mid(4, 10)) {
        const int index = alphabet.indexOf(ch);
        if (index < 0) return 0;
        value = value * 32 + quint64(index);
    }
    return double(value);
}

QList<QJsonObject> questionDisplayTimeline(const QMap<QString, QJsonObject>& source,
                                          const QStringList& localOrder, double& latestTime) {
    // Equal timestamps retain the local submission order across late ACKs.
    QHash<QString, int> ordinal;
    for (int i = 0; i < localOrder.size(); ++i) ordinal.insert(localOrder[i], i);
    struct Unit {
        QJsonObject message;
        QJsonArray parts;
        double time;
        QString order;
        int localIndex = -1;
    };
    QVector<Unit> units;
    for (const QJsonObject& message : source) {
        const QString id = message.value(QStringLiteral("id")).toString();
        const QJsonArray parts = message.value(QStringLiteral("parts")).toArray();
        double previous = message.value(QStringLiteral("created")).toDouble();
        if (message.value(QStringLiteral("role")) == QStringLiteral("user") || parts.isEmpty()) {
            const int index = ordinal.value(id, -1);
            // A still-unconfirmed local preview follows what was already
            // on screen at capture, even if the owner's clock is ahead.
            if (index >= 0) previous = qMax(previous, message.value("localDisplayFloor").toDouble());
            units.append({message, parts, previous, coreIdTime(id) > 0 ? id.mid(4) : id, index});
            continue;
        }
        for (int index = 0; index < parts.size(); ++index) {
            const QJsonObject part = parts[index].toObject();
            if (part.value(QStringLiteral("kind")) == QStringLiteral("reasoning")) continue;
            const QString partId = part.value(QStringLiteral("id")).toString();
            double time = part.value(QStringLiteral("created")).toDouble();
            if (time <= 0) time = coreIdTime(partId);
            previous = qMax(previous, time);
            const QString order =
                coreIdTime(partId) > 0 ? partId.mid(4) : id + QStringLiteral(":%1").arg(index, 6, 10, QLatin1Char('0'));
            units.append({message, QJsonArray{part}, previous, order});
        }
    }
    std::stable_sort(units.begin(), units.end(), [](const Unit& a, const Unit& b) {
        if (a.time != b.time) return a.time < b.time;
        if (a.localIndex != b.localIndex) return a.localIndex < b.localIndex;
        return a.order < b.order;
    });
    latestTime = units.isEmpty() ? 0 : units.last().time;
    QList<QJsonObject> result;
    QHash<QString, int> occurrences;
    for (const Unit& unit : units) {
        const QString sourceId = unit.message.value(QStringLiteral("source_message_id"))
                                     .toString(unit.message.value(QStringLiteral("id")).toString());
        if (!result.isEmpty() && result.last().value(QStringLiteral("source_message_id")).toString() == sourceId &&
            unit.message.value(QStringLiteral("role")) != QStringLiteral("user")) {
            QJsonArray parts = result.last().value(QStringLiteral("parts")).toArray();
            for (const auto& part : unit.parts) parts.append(part);
            result.last().insert(QStringLiteral("parts"), parts);
        } else {
            QJsonObject fragment = unit.message;
            fragment.insert(QStringLiteral("source_message_id"), sourceId);
            fragment.insert(QStringLiteral("parts"), unit.parts);
            if (occurrences.value(sourceId) > 0) {
                const QString part = unit.parts.isEmpty() ? QStringLiteral("empty")
                                                          : unit.parts.first()
                                                                .toObject()
                                                                .value(QStringLiteral("id"))
                                                                .toString(QString::number(occurrences.value(sourceId)));
                fragment.insert(QStringLiteral("id"), sourceId + QStringLiteral(":segment:") + part);
            }
            ++occurrences[sourceId];
            result.append(fragment);
        }
    }
    return result;
}

QString messageText(const QJsonObject& message) {
    QStringList text;
    for (const QJsonValue& value : message.value(QStringLiteral("parts")).toArray()) {
        const QJsonObject part = value.toObject();
        const QString kind = part.value(QStringLiteral("kind")).toString();
        if (kind == QStringLiteral("text"))
            text.append(part.value(QStringLiteral("text")).toString());
        else if (kind == QStringLiteral("tool")) {
            const QString question = questionPartText(part);
            if (!question.isEmpty()) {
                text.append(question);
                continue;
            }
        } else if (!part.value(QStringLiteral("attachment_id")).toString().isEmpty()) {
            const QString id = part.value(QStringLiteral("attachment_id")).toString();
            QString name = part.value(QStringLiteral("name")).toString(QStringLiteral("附件"));
            name.replace(QLatin1Char('['), QLatin1Char(' '));
            name.replace(QLatin1Char(']'), QLatin1Char(' '));
            name.replace(QLatin1Char('\n'), QLatin1Char(' '));
            text.append(QStringLiteral("[下载%1 · %2](maichat-attachment:%3)")
                            .arg(kind == QStringLiteral("image")   ? QStringLiteral("图片")
                                 : kind == QStringLiteral("video") ? QStringLiteral("视频")
                                 : kind == QStringLiteral("audio") ? QStringLiteral("音频")
                                                                   : QStringLiteral("文件"),
                                 name, id));
        } else if (kind == QStringLiteral("image") || kind == QStringLiteral("video")) {
            text.append(kind == QStringLiteral("image") ? QStringLiteral("[图片在所属设备，暂不可跨设备预览]")
                                                        : QStringLiteral("[视频在所属设备，暂不可跨设备预览]"));
        }
    }
    return text.join(QStringLiteral("\n\n"));
}

bool hasVisibleActivity(const QJsonObject& message) {
    if (!messageText(message).trimmed().isEmpty()) return true;
    // Ordinary tools are now embedded widgets rather than answer text. They
    // still acknowledge the prompt even while the execution clock is running.
    for (const auto& value : message.value(QStringLiteral("parts")).toArray())
        if (value.toObject().value(QStringLiteral("kind")) == QStringLiteral("tool")) return true;
    return false;
}

QString toolDetailKey(const QJsonObject& tool) {
    return AgentToolDetailRow::detailKey(tool);
}

bool validDetailRevision(const QString& revision) {
    static const QRegularExpression expression(QStringLiteral("^[0-9a-f]{64}$"));
    return expression.match(revision).hasMatch();
}

const QStringList& toolDetailFields() {
    return AgentToolDetailRow::fields();
}

class RemotePromptEdit final : public ComposerTextEdit {
public:
    explicit RemotePromptEdit(QWidget* parent) : ComposerTextEdit(parent) {}
    std::function<void()> submit;

protected:
    void keyPressEvent(QKeyEvent* event) override {
        const bool enter = event->key() == Qt::Key_Return || event->key() == Qt::Key_Enter;
        if (enter && !(event->modifiers() & Qt::ShiftModifier)) {
            if (submit) submit();
            return;
        }
        ComposerTextEdit::keyPressEvent(event);
    }
};

}  // namespace

struct RemoteAgentPanel::Runtime {
    struct TaskRequest {
        QJsonObject owner;
        QJsonObject command;
        QString account;
        quint64 accountGeneration = 0;
        quint64 generation = 0;
        quint64 attempt = 0;
        std::function<void(const QJsonObject&)> completion;
    };
    AgentTaskButton* tasks = nullptr;
    QPointer<AgentSessionTaskDialog> taskDialog;
    QHash<QString, TaskRequest> taskRequests;
    quint64 taskGeneration = 0;
    quint64 taskAttempt = 0;
    struct ToolField {
        QString text;
        QByteArray raw;
        QString pendingId;
        QString error;
        qint64 nextOffset = 0;
        qint64 totalBytes = 0;
        bool loaded = false;
        bool hasMore = false;
        bool invalidUtf8 = false;
    };
    struct ToolDetail {
        QByteArray receivedKey;
        QJsonObject metadata;
        QHash<QString, ToolField> fields;
        QString revision;
        QString state;
        bool expanded = false;
        bool restartRequired = false;
        // Only an explicit Busy->user restart may learn a changed state before
        // its snapshot. The first fully validated page locks all three fields.
        bool busyIdentityPending = false;
    };
    struct ToolRead {
        QJsonObject owner;
        QJsonObject command;
        QString key;
        QString account;
        quint64 accountGeneration = 0;
        quint64 generation = 0;
    };
    struct HistoryLiveTool {
        QString messageId;
        QJsonObject part;
    };
    QString detailAccount;
    quint64 detailAccountGeneration = 0;
    quint64 detailGeneration = 0;
    QHash<QString, ToolDetail> toolDetails;
    QHash<QString, ToolRead> toolReads;
    QSet<QString> toolRefresh;
    QStringList commandQueue;
    // Only the latest part observed while this single history request was in
    // flight is retained. A fresh request clears the guard; hashes are unordered.
    quint64 historyToolGeneration = 0;
    QHash<QString, HistoryLiveTool> historyLiveTools;
    struct ModelConfiguration {
        QJsonObject owner;
        QJsonObject value;
    };
    struct ModelRequest {
        QJsonObject owner;
        QJsonObject command;
    };
    QJsonObject session;
    // Discovery/catalog rows are never a model database. Only exact owner ACKs
    // enter this bounded, login-scoped cache; drafts/outbox remain independent.
    QHash<QString, ModelConfiguration> modelConfigurations;
    QStringList modelConfigurationOrder;
    QHash<QString, ModelRequest> modelRequests;
    QHash<QString, QString> modelRequestByOwner;
    QString modelStatus;
    QString modelStatusOwner;
    QLabel* sessionOrigin = nullptr;
    QLabel* contextSize = nullptr;
    QProgressBar* contextUsageBar = nullptr;
    // A scope/login replacement cannot adopt old room-state or command replies.
    bool contextScopeCurrent = false;
    bool contextOwnerBusy = false;
    bool contextRefreshPending = false;
    bool contextModelChanging = false;
    QHash<QString, QByteArray> contextCompletedTools;
    QStringList contextCompletedToolOrder;
    QPushButton* more = nullptr;
    QFrame* actionPanel = nullptr;
    QPushButton* modelSection = nullptr;
    QPushButton* effortSection = nullptr;
    QLabel* modelValue = nullptr;
    QLabel* effortValue = nullptr;
    WorkModePicker workMode;
    QPushButton* modeSection = nullptr;
    QLabel* modeValue = nullptr;
    QWidget* modeOptions = nullptr;
    QScrollArea* modelScroll = nullptr;
    QWidget* modelOptions = nullptr;
    QJsonArray catalog;
    QStringList levels;
    bool connectorCatalog = false;
    QWidget* effortOptions = nullptr;
    QList<QPushButton*> modelButtons;
    QList<QPushButton*> effortButtons;
    QLabel* status = nullptr;
    ConversationActivityLine* thinking = nullptr;
    QString timedTurn;
    qint64 taskStarted = 0;
    MarkdownView* view = nullptr;
    ConversationHistoryTrigger* historyTrigger = nullptr;
    RemotePromptEdit* editor = nullptr;
    QWidget* quoteStrip = nullptr;
    QLabel* quoteLabel = nullptr;
    QString quoteMessageId;
    QString quotePreview;
    quint64 replyScopeRevision = 0;
    quint64 bindingsValidatedRevision = 0;
    struct MessageRow {
        QPointer<ConversationMessageView> row;
        QString messageId;
        QStringList partIds;
        bool ordinary = false;
        bool tool = false;
        QJsonObject attachmentPart;
        RemoteIMMessage attachment;
        ConversationMessageView::AttachmentState attachmentState =
            ConversationMessageView::AttachmentState::Pending;
        quint64 boundScopeRevision = quint64(-1);
        // One visible run can span several native messages. Keep each
        // member's real owner for detail reads and subsequent pages.
        QHash<QString, QString> toolOwners;
    };
    QHash<QString, MessageRow> messageRows;
    QHash<QString, bool> toolRunExpanded;
    QPushButton* send = nullptr;
    QPushButton* stop = nullptr;
    QPushButton* recover = nullptr;
    QString outboxFile;
    QJsonArray outbox;
    QHash<QString, QString> controlRequests;
    QHash<QString, QPointer<ConversationMessageView>> permissionRows;
    QHash<QString, QJsonObject> permissionSources;
    QHash<QString, QString> permissionCommands;
    QHash<QString, quint64> permissionCommandScopes;
    QSet<QString> permissionsInFlight;
    QHash<QString, QJsonObject> owners;
    bool restoringDraft = false;
    bool storageUsable = true;
    ConnectorCommandButton* commands = nullptr;
    ComposerDictation dictation;
    struct CommandRead {
        QString owner;
        ConnectorCommandButton::Reply reply;
    };
    QHash<QString, CommandRead> connectorReplies;
    DraftAttachmentStrip* attachmentStrip = nullptr;
    QWidget* requests = nullptr;
    QVBoxLayout* requestsLayout = nullptr;
    QTimer historyTimeout;
    QMap<QString, QJsonObject> messages;
    QMap<QString, QJsonObject> windowUpdates;
    QStringList windowUpdateOrder;
    QSet<QString> historyMessageIds;
    void retainWindowUpdate(const QString& id, const QJsonObject& message) {
        windowUpdates.insert(id, message);
        windowUpdateOrder.removeAll(id);
        windowUpdateOrder.append(id);
        while (windowUpdateOrder.size() > 20) windowUpdates.remove(windowUpdateOrder.takeFirst());
    }
    QMap<QString, QJsonObject> questionMessages;
    QJsonArray questions;
    // ACK precedes the next canonical tool snapshot. These are display echoes,
    // never invented Core user rows or remote user_message_id receipts.
    QHash<QString, QJsonObject> acceptedAnswerEchoes;
    QStringList acceptedAnswerOrder;
    QSet<QString> reservedQuestions;
    QStringList reservedQuestionOrder;
    void reserveQuestion(const QString& key) {
        if (reservedQuestions.contains(key)) return;
        reservedQuestions.insert(key);
        reservedQuestionOrder.append(key);
        while (reservedQuestionOrder.size() > 128) reservedQuestions.remove(reservedQuestionOrder.takeFirst());
    }
    void acceptAnswerEcho(const QString& key, const QJsonObject& entry) {
        acceptedAnswerEchoes.insert(key, entry);
        acceptedAnswerOrder.removeAll(key);
        acceptedAnswerOrder.append(key);
        while (acceptedAnswerOrder.size() > 64) acceptedAnswerEchoes.remove(acceptedAnswerOrder.takeFirst());
    }
    QMap<QString, QString> rendered;
    ImageAccessProvider imageAccess;
    quint64 imageGeneration = 0;
    QString imageAccount;
    QHash<QString, std::shared_ptr<ImageCancellation>> imageTransfers;
    QSet<QString> optimisticMessages;
    // Local sends have no owner timestamp until the corresponding published
    // row arrives. Preserve submission order even if receipts arrive backwards.
    QStringList localTail;
    double latestDisplayTime = 0;
    // Only this panel's durable draft may supply a local path. Incoming JSON
    // cannot request access to a file on the viewer's computer.
    QHash<QString, QStringList> localImages;
    // Bounded, session-local cache of files we just uploaded. Reconcile
    // pushes by the server attachment ID, never by text or timestamp.
    QCache<QString, QString> uploadedImages{100};
    QHash<QString, QString> drafts;
    // A quote targets a live binding. Keep it across page switches only,
    // never across a transport/account replacement or a cleared session.
    QHash<QString, QPair<QString, QString>> draftQuotes;
    QHash<QString, QStringList> attachmentDrafts;
    QHash<QString, QString> copiedUnknownRequests;
    QHash<QString, QJsonObject> recoveredQuestions;
    QStringList attachments;
    QString oldest;
    bool hasEarlierHistory = false;
    QString historyBefore;
    quint64 historyScrollRevision = 0;
    bool pendingCommand = false;
    bool historyInFlight = false;
    quint64 historyGeneration = 0;
    bool awaitingResponse = false;
    // A receipt may arrive after the final room update. Keep a bounded
    // record of finished turns in this login/session, independent of clocks.
    QStringList finishedTurns;
    void finishTurn(const QString& turn) {
        if (turn.isEmpty() || finishedTurns.contains(turn)) return;
        finishedTurns.append(turn);
        if (finishedTurns.size() > 128) finishedTurns.removeFirst();
    }
    qint64 commandSentAt = 0;
    CommandHandler command;
    ConversationMessageView::HostBinder hostBinder;
    HistoryHandler history;
    std::function<void(const QJsonObject&,bool)> watch;
    DownloadHandler download;
};

RemoteAgentPanel::RemoteAgentPanel(QWidget* parent, const QString& outboxFile)
    : QWidget(parent), runtime_(std::make_unique<Runtime>()) {
    runtime_->outboxFile = outboxFile.isEmpty()
                               ? QDir(QStandardPaths::writableLocation(QStandardPaths::AppLocalDataLocation))
                                     .filePath(QStringLiteral("remote-agent-outbox.json"))
                               : outboxFile;
    QFile saved(runtime_->outboxFile);
    if (saved.exists() && (!saved.open(QIODevice::ReadOnly) || saved.size() > 4 * 1024 * 1024))
        runtime_->storageUsable = false;
    if (saved.isOpen() && runtime_->storageUsable) {
        QJsonParseError parse;
        const QJsonDocument document = QJsonDocument::fromJson(saved.readAll(), &parse);
        runtime_->storageUsable = parse.error == QJsonParseError::NoError && document.isObject();
        const QJsonObject state = document.object();
        // A process restart cannot prove delivery. Retain original identities and
        // require explicit draft recovery instead of replaying an old turn.
        for (const QJsonValue& value : state.value(QStringLiteral("outbox")).toArray()) {
            QJsonObject entry = value.toObject();
            if (entry.value(QStringLiteral("requestId")).toString().isEmpty() ||
                entry.value(QStringLiteral("owner")).toObject().isEmpty())
                continue;
            const QString state = entry.value(QStringLiteral("state")).toString();
            entry.insert(QStringLiteral("state"), state == QStringLiteral("sending") ||
                                                          state == QStringLiteral("forwarded") ||
                                                          state == QStringLiteral("unknown")
                                                      ? QStringLiteral("unknown")
                                                      : QStringLiteral("held"));
            runtime_->outbox.append(entry);
        }
        const QJsonObject drafts = state.value(QStringLiteral("drafts")).toObject();
        for (auto it = drafts.begin(); it != drafts.end(); ++it) {
            runtime_->drafts.insert(it.key(), it.value().toObject().value(QStringLiteral("text")).toString());
            const QString copied = it.value().toObject().value(QStringLiteral("copied_unknown_request")).toString();
            if (!copied.isEmpty()) runtime_->copiedUnknownRequests.insert(it.key(), copied);
            const QJsonObject question = it.value().toObject().value(QStringLiteral("answer_question")).toObject();
            if (!question.isEmpty()) runtime_->recoveredQuestions.insert(it.key(), question);
            QStringList paths;
            for (const QJsonValue& path : it.value().toObject().value(QStringLiteral("files")).toArray())
                paths.append(path.toString());
            runtime_->attachmentDrafts.insert(it.key(), paths);
        }
    }
    setObjectName(QStringLiteral("remoteAgentPanel"));
    // Paint the existing themed canvas through the composer margins.
    setAttribute(Qt::WA_StyledBackground);
    // The host page must not override shared tool-detail child backgrounds.
    UiPalette::setStyleSheet(this, QStringLiteral("QWidget#remoteAgentPanel{background:#ffffff;}"));
    auto* layout = new QVBoxLayout(this);
    layout->setContentsMargins(0, 0, 0, 0);
    layout->setSpacing(0);
    auto* header = new QWidget(this);
    header->setObjectName(QStringLiteral("remoteAgentHeader"));
    auto* divider = CreatorSurface::headerDivider(this, QStringLiteral("remoteAgentHeaderDivider"));
    header->setFixedHeight(CreatorSurface::headerHeight() - divider->height());
    auto* headerLayout = new QHBoxLayout(header);
    headerLayout->setContentsMargins(UiZoom::s(16), 0, UiZoom::s(16), 0);
    headerLayout->addSpacing(UiZoom::s(34));
    // The static page heading was removed at the user's request. Dynamic
    // context/usage information and the task/more controls keep their slots.
    header->setAccessibleName(QStringLiteral("远程创作会话工具栏"));
    headerLayout->addStretch(1);
    runtime_->sessionOrigin = new QLabel(header);
    runtime_->sessionOrigin->hide();
    headerLayout->addWidget(runtime_->sessionOrigin);
    runtime_->contextUsageBar = new QProgressBar(header);
    runtime_->contextUsageBar->setObjectName(QStringLiteral("remoteAgentContextUsageBar"));
    runtime_->contextUsageBar->setRange(0, 100);
    runtime_->contextUsageBar->setTextVisible(false);
    runtime_->contextUsageBar->setFixedSize(UiZoom::s(80), UiZoom::s(5));
    runtime_->contextUsageBar->hide();
    headerLayout->addWidget(runtime_->contextUsageBar);
    runtime_->contextSize = new QLabel(header);
    runtime_->contextSize->setObjectName(QStringLiteral("remoteAgentContextSize"));
    UiZoom::setFont(runtime_->contextSize, UiZoom::TextRole::Metadata, runtime_->contextSize->font());
    UiPalette::setStyleSheet(runtime_->contextSize, QStringLiteral("color:#737373;"));
    runtime_->contextSize->hide();
    headerLayout->addWidget(runtime_->contextSize);
    runtime_->tasks = new AgentTaskButton(header);
    runtime_->tasks->setObjectName(QStringLiteral("remoteAgentTasksButton"));
    runtime_->tasks->setAccessibleName(QStringLiteral("定时任务管理"));
    runtime_->tasks->setToolTip(QStringLiteral("查看和管理会话定时任务"));
    headerLayout->addWidget(runtime_->tasks);
    connect(runtime_->tasks, &QPushButton::clicked, this, &RemoteAgentPanel::openSessionTasks);
    runtime_->more = new QPushButton(QStringLiteral("⋯"), header);
    runtime_->more->setObjectName(QStringLiteral("remoteAgentMoreActions"));
    runtime_->more->setAccessibleName(QStringLiteral("更多"));
    runtime_->more->setCursor(Qt::PointingHandCursor);
    runtime_->more->setFixedSize(UiZoom::s(34), UiZoom::s(34));
    UiZoom::setStyle(runtime_->more, QStringLiteral(
        "QPushButton{background:transparent;border:0;color:#171717;font-size:@heading2;border-radius:8px;}"
        "QPushButton:hover{background:#f5f5f5;}"));
    headerLayout->addWidget(runtime_->more);
    layout->addWidget(header);
    layout->addWidget(divider);
    // Match the local creation panel's expandable model/effort rows. Choices are
    // controls sent to the owner; clicking never changes the confirmed selection.
    runtime_->actionPanel = new QFrame(this, Qt::Popup | Qt::FramelessWindowHint);
    runtime_->actionPanel->setObjectName(QStringLiteral("remoteAgentActionPanel"));
    runtime_->actionPanel->setProperty("maichatPopupSurface", true);
    runtime_->actionPanel->setProperty("maichatPopupRole", QStringLiteral("message"));
    runtime_->actionPanel->setFixedWidth(UiZoom::s(288));
    UiZoom::setStyle(runtime_->actionPanel, QStringLiteral(
        "QFrame#remoteAgentActionPanel{background:#ffffff;border:1px solid #dedede;border-radius:12px;}"
        "QFrame#remoteAgentActionPanel QPushButton{background:transparent;border:0;color:#171717;"
        "text-align:left;padding:0 12px;font-size:@detail;border-radius:8px;}"
        "QFrame#remoteAgentActionPanel QPushButton:hover{background:#f5f5f5;}"
        "QFrame#remoteAgentActionPanel QPushButton:checked{background:#f0f0f0;color:#171717;font-weight:600;}"
        "QFrame#remoteAgentActionPanel QPushButton:disabled{color:#a3a3a3;}"));
    auto* actionLayout = new QVBoxLayout(runtime_->actionPanel);
    actionLayout->setContentsMargins(UiZoom::s(8), UiZoom::s(8), UiZoom::s(8), UiZoom::s(8));
    actionLayout->setSpacing(UiZoom::s(2));
    const auto summary = [this](const QString& name, const QString& title, const QString& valueName,
                                QLabel*& value) {
        auto* row = new QPushButton(runtime_->actionPanel);
        row->setObjectName(name);
        row->setCursor(Qt::PointingHandCursor);
        row->setFixedHeight(UiZoom::s(54));
        auto* rowLayout = new QHBoxLayout(row);
        rowLayout->setContentsMargins(UiZoom::s(12), 0, UiZoom::s(12), 0);
        auto* column = new QVBoxLayout;
        column->setContentsMargins(0, 0, 0, 0);
        column->setSpacing(UiZoom::s(2));
        auto* label = new QLabel(title, row);
        label->setAttribute(Qt::WA_TransparentForMouseEvents);
        UiZoom::setStyle(label, QStringLiteral("QLabel{border:0;background:transparent;color:#171717;"
                                              "font-size:@detail;font-weight:600;}"));
        column->addWidget(label);
        value = new QLabel(QStringLiteral("未确认"), row);
        value->setObjectName(valueName);
        value->setTextFormat(Qt::PlainText);
        value->setAttribute(Qt::WA_TransparentForMouseEvents);
        UiZoom::setStyle(value, QStringLiteral("QLabel{border:0;background:transparent;color:#737373;"
                                              "font-size:@metadata;}"));
        column->addWidget(value);
        rowLayout->addLayout(column, 1);
        auto* arrow = new QLabel(QStringLiteral("›"), row);
        arrow->setAttribute(Qt::WA_TransparentForMouseEvents);
        UiZoom::setStyle(arrow, QStringLiteral("QLabel{border:0;background:transparent;color:#a3a3a3;"
                                              "font-size:@heading3;}"));
        rowLayout->addWidget(arrow);
        return row;
    };
    runtime_->modelSection = summary(QStringLiteral("remoteAgentModelSection"), QStringLiteral("主模型"),
                                     QStringLiteral("remoteAgentModelValue"), runtime_->modelValue);
    actionLayout->addWidget(runtime_->modelSection);
    runtime_->modelOptions = new QWidget(runtime_->actionPanel);
    auto* modelOptionsLayout = new QVBoxLayout(runtime_->modelOptions);
    modelOptionsLayout->setContentsMargins(0, UiZoom::s(4), 0, UiZoom::s(4));
    modelOptionsLayout->setSpacing(0);
    runtime_->modelScroll = new QScrollArea(runtime_->actionPanel);
    runtime_->modelScroll->setWidgetResizable(true);
    runtime_->modelScroll->setFrameShape(QFrame::NoFrame);
    runtime_->modelScroll->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    runtime_->modelScroll->setWidget(runtime_->modelOptions);
    runtime_->modelScroll->setStyleSheet("QScrollArea, QScrollArea > QWidget > QWidget {background:white;}");
    actionLayout->addWidget(runtime_->modelScroll);
    runtime_->modelScroll->hide();
    runtime_->effortSection = summary(QStringLiteral("remoteAgentEffortSection"), QStringLiteral("思考强度"),
                                      QStringLiteral("remoteAgentEffortValue"), runtime_->effortValue);
    actionLayout->addWidget(runtime_->effortSection);
    runtime_->effortOptions = new QWidget(runtime_->actionPanel);
    auto* effortOptionsLayout = new QVBoxLayout(runtime_->effortOptions);
    effortOptionsLayout->setContentsMargins(0, UiZoom::s(4), 0, UiZoom::s(4));
    effortOptionsLayout->setSpacing(0);
    actionLayout->addWidget(runtime_->effortOptions);
    runtime_->effortOptions->hide();
    runtime_->modeSection = summary("remoteAgentModeSection", tr("工作模式"), "remoteAgentModeValue", runtime_->modeValue);
    actionLayout->addWidget(runtime_->modeSection);
    runtime_->modeOptions = new QWidget(runtime_->actionPanel);
    auto* modeLayout = new QVBoxLayout(runtime_->modeOptions);
    modeLayout->setContentsMargins(0, UiZoom::s(4), 0, UiZoom::s(4));
    modeLayout->setSpacing(0);
    actionLayout->addWidget(runtime_->modeOptions);
    runtime_->modeSection->hide();
    runtime_->modeOptions->hide();
    const auto expand = [this](QPushButton* button, QWidget* list) {
        connect(button, &QPushButton::clicked, this, [this, list] {
            const bool opening = list->isHidden();
            runtime_->modeOptions->hide();
            runtime_->modelScroll->hide();
            runtime_->effortOptions->hide();
            list->setVisible(opening);
            positionActionPanel();
        });
    };
    expand(runtime_->modelSection, runtime_->modelScroll);
    expand(runtime_->effortSection, runtime_->effortOptions);
    expand(runtime_->modeSection, runtime_->modeOptions);
    connect(runtime_->more, &QPushButton::clicked, this, [this] {
        if (runtime_->actionPanel->isVisible()) return runtime_->actionPanel->hide();
        runtime_->modelScroll->hide();
        runtime_->effortOptions->hide();
        runtime_->modeOptions->hide();
        const auto& owner = runtime_->session;
        const bool connector = owner["id"].toString().startsWith("hcx_");
        if (connector || !runtime_->modelConfigurations.contains(sessionKey(owner))) requestSessionModel();
        if (owner["online"].toBool() && (owner["device_slot"] == "windows" || owner["device_slot"] == "mac")) {
            runtime_->workMode.read(runtime_->commands, runtime_->modeSection, runtime_->modeValue,
                runtime_->modeOptions, runtime_->actionPanel, [this](QString error) {
                    if (!error.isEmpty()) showStatus(error, true);
                    updateSessionModelControls();
                    if (runtime_->actionPanel->isVisible()) positionActionPanel();
                });
        }
        positionActionPanel();
        runtime_->actionPanel->show();
        runtime_->actionPanel->raise();
    });

    // Remote Agent and connector rooms share the same resize surface as local
    // conversations. Keep the toolbar outside it and leave room for history.
    auto* transcript = new QWidget(this);
    auto* column = new QVBoxLayout(transcript);
    column->setContentsMargins(0, 0, 0, 0);
    column->setSpacing(0);
    runtime_->view = new MarkdownView(transcript);
    runtime_->view->setMinimumHeight(UiZoom::s(96));
    ConversationMessageView::bindTimelineDividers(*runtime_->view);
    runtime_->view->viewport()->installEventFilter(this);
    auto* historyBar = runtime_->view->verticalScrollBar();
    // Pixel-restore intent is host state; this never schedules a history read.
    connect(historyBar, &QAbstractSlider::actionTriggered, this, [this](int) {
        ++runtime_->historyScrollRevision;
    });
    runtime_->historyTrigger = new ConversationHistoryTrigger(runtime_->view, this,
        [this] {
            return runtime_->history && runtime_->session.value(QStringLiteral("online")).toBool() &&
                !runtime_->historyInFlight && runtime_->hasEarlierHistory && !runtime_->oldest.isEmpty();
        },
        [this] { requestHistory(runtime_->oldest, kRemoteHistoryPageSize); },
        [this] { ++runtime_->historyScrollRevision; });
    runtime_->view->setContextMenuPresentation(MessageContextMenu::presentMarkdownMenu);
    MarkdownTheme conversationTheme = MarkdownTheme::standard(UiZoom::markdownScale(), UiZoom::fontFamilies().first());
    conversationTheme.viewMargin = ConversationMessageView::timelineHorizontalInset();
    runtime_->view->setTheme(conversationTheme);
    column->addWidget(runtime_->view, 1);
    runtime_->requests = new QWidget(transcript);
    runtime_->requestsLayout = new QVBoxLayout(runtime_->requests);
    runtime_->requestsLayout->setContentsMargins(UiZoom::s(16), 0, UiZoom::s(16), 0);
    runtime_->requests->hide();
    column->addWidget(runtime_->requests);
    runtime_->status = new QLabel(transcript);
    runtime_->status->setObjectName(QStringLiteral("remoteAgentStatus"));
    runtime_->status->setWordWrap(true);
    runtime_->status->setContentsMargins(UiZoom::s(16), UiZoom::s(6), UiZoom::s(16), UiZoom::s(6));
    runtime_->status->hide();
    column->addWidget(runtime_->status);
    // Keep the handle adjacent to the editor even while a quote or thumbnail
    // is visible. Adding an attachment must not consume the chosen typing height.
    auto* draftRows = new QVBoxLayout;
    draftRows->setContentsMargins(UiZoom::s(12), 0, UiZoom::s(12), 0);
    column->addLayout(draftRows);
    auto* composer = new QWidget(this);
    composer->setObjectName(QStringLiteral("remoteAgentComposerPanel"));
    auto* composerLayout = new QVBoxLayout(composer);
    // Qt extends a thin splitter handle into both neighbours. Leave the top
    // margin at zero so the painted editor border is itself a drag target.
    composerLayout->setContentsMargins(UiZoom::s(12), 0, UiZoom::s(12), UiZoom::s(8));
    runtime_->quoteStrip = new QWidget(transcript);
    runtime_->quoteStrip->setObjectName(QStringLiteral("remoteAgentQuoteStrip"));
    UiZoom::setStyle(runtime_->quoteStrip, QStringLiteral(
        "QWidget#remoteAgentQuoteStrip{background:#f5f5f5;border-left:3px solid #d4d4d4;border-radius:6px;}"));
    auto* quoteRow = new QHBoxLayout(runtime_->quoteStrip);
    quoteRow->setContentsMargins(UiZoom::s(10), UiZoom::s(6), UiZoom::s(6), UiZoom::s(6));
    runtime_->quoteLabel = new QLabel(runtime_->quoteStrip);
    runtime_->quoteLabel->setTextFormat(Qt::PlainText);
    runtime_->quoteLabel->setWordWrap(true);
    UiZoom::setFont(runtime_->quoteLabel, UiZoom::TextRole::Metadata, runtime_->quoteLabel->font());
    quoteRow->addWidget(runtime_->quoteLabel, 1);
    auto* cancelReply = new QPushButton(QStringLiteral("×"), runtime_->quoteStrip);
    cancelReply->setObjectName(QStringLiteral("remoteAgentQuoteCancel"));
    cancelReply->setAccessibleName(QStringLiteral("取消引用"));
    cancelReply->setToolTip(QStringLiteral("取消引用"));
    cancelReply->setFixedSize(UiZoom::s(28), UiZoom::s(28));
    UiZoom::setStyle(cancelReply, QStringLiteral(
        "QPushButton{border:0;background:transparent;color:#737373;border-radius:6px;}"
        "QPushButton:hover{background:#ededed;}"));
    connect(cancelReply, &QPushButton::clicked, this, &RemoteAgentPanel::clearReply);
    runtime_->quoteStrip->hide();
    draftRows->addWidget(runtime_->quoteStrip);
    runtime_->editor = new RemotePromptEdit(composer);
    runtime_->editor->setObjectName(QStringLiteral("remoteAgentComposer"));
    runtime_->editor->setAcceptRichText(false);
    CreatorSurface::editor(runtime_->editor);
    composer->setMinimumHeight(UiZoom::s(112));
    runtime_->editor->setMimeHandler([this](const QMimeData* mime) { return insertComposerMimeData(mime); });
    runtime_->editor->submit = [this] { sendOrStop(); };
    // IM-style terminal button; do not tie paste/drop to a visible picker.
    auto* pick = new QAction(tr("添加会话附件"),runtime_->editor);
    pick->setShortcut(QKeySequence::Open);
    pick->setShortcutContext(Qt::WidgetWithChildrenShortcut);
    runtime_->editor->addAction(pick);
    connect(pick, &QAction::triggered, this, [this] {
        const auto owner = sessionKey(runtime_->session);
        const QPointer<RemoteAgentPanel> guard(this);
        const auto paths = QFileDialog::getOpenFileNames(this, tr("选择会话附件"), QDir::homePath());
        if (guard && owner == sessionKey(runtime_->session) && !paths.isEmpty()) addComposerAttachments(paths);
    });
    runtime_->commands = new ConnectorCommandButton(runtime_->editor, runtime_->view);
    runtime_->stop = new QPushButton(runtime_->editor);
    runtime_->stop->setObjectName(QStringLiteral("remoteAgentStopButton"));
    runtime_->stop->setEnabled(false);
    runtime_->stop->hide();
    CreatorSurface::stop(runtime_->stop);
    runtime_->editor->setSecondaryLeadingAction(runtime_->stop);
    connect(runtime_->stop, &QPushButton::clicked, this, [this] {
        const QString turn = runtime_->session.value(QStringLiteral("turnId")).toString();
        if (turn.isEmpty()) {
            showStatus(
                QStringLiteral("\u5f53\u524d\u4efb\u52a1\u5df2\u53d8\u5316\uff0c\u8bf7\u5237\u65b0\u540e\u91cd\u8bd5"),
                true);
            return;
        }
        // Stop has its own receipt and bypasses attachment/message FIFO. Never
        // consume or clear the editor, queued supplement or its pending receipt.
        sendAction({{QStringLiteral("action"), QStringLiteral("stop")}, {QStringLiteral("turnId"), turn}}, false);
        for (int i = 0; i < runtime_->outbox.size(); ++i) {
            QJsonObject entry = runtime_->outbox[i].toObject();
            if (sessionKey(entry.value(QStringLiteral("owner")).toObject()) == sessionKey(runtime_->session) &&
                entry.value(QStringLiteral("state")) == QStringLiteral("queued")) {
                entry.insert(QStringLiteral("state"), QStringLiteral("held"));
                runtime_->outbox[i] = entry;
            }
        }
        persistOutbox();
        updateControls();
    });
    runtime_->attachmentStrip = new DraftAttachmentStrip(transcript);
    draftRows->addWidget(runtime_->attachmentStrip);
    composerLayout->addWidget(runtime_->editor, 1);
    runtime_->recover = new QPushButton(QStringLiteral("\u53d6\u56de\u5f85\u53d1\u8349\u7a3f"), composer);
    runtime_->recover->setObjectName(QStringLiteral("remoteAgentRecoverDraftButton"));
    runtime_->recover->hide();
    composerLayout->addWidget(runtime_->recover);
    connect(runtime_->recover, &QPushButton::clicked, this, [this] { recoverQueuedDraft(); });
    runtime_->send = new QPushButton(runtime_->editor);
    runtime_->send->setObjectName(QStringLiteral("remoteAgentSendButton"));
    CreatorSurface::send(runtime_->send);
    runtime_->editor->setCornerAction(runtime_->send);
    auto* splitter = CreatorSurface::splitter(this, transcript, composer);
    splitter->setObjectName(QStringLiteral("remoteAgentMessageComposerSplitter"));
    layout->addWidget(splitter, 1);
    connect(runtime_->send, &QPushButton::clicked, this, [this] {
        if (CreatorSurface::isCornerStop(runtime_->send)) runtime_->stop->click();
        else sendOrStop();
    });
    connect(runtime_->editor, &QTextEdit::textChanged, this, [this] {
        if (!runtime_->restoringDraft && !runtime_->session.isEmpty())
            runtime_->drafts.insert(sessionKey(runtime_->session), runtime_->editor->toPlainText());
        if (!runtime_->restoringDraft && runtime_->editor->toPlainText().isEmpty()) {
            runtime_->copiedUnknownRequests.remove(sessionKey(runtime_->session));
            runtime_->recoveredQuestions.remove(sessionKey(runtime_->session));
        }
        updateControls();
    });
    runtime_->historyTimeout.setSingleShot(true);
    runtime_->historyTimeout.setInterval(30'000);
    connect(&runtime_->historyTimeout, &QTimer::timeout, this, [this] {
        if (!runtime_->historyInFlight) return;
        runtime_->historyInFlight = false;
        runtime_->historyLiveTools.clear();
        if (runtime_->messages.isEmpty()) {
            showStatus(QStringLiteral("会话读取超时，可重新进入会话重试"), true);
        }
    });
    updateControls();
}

RemoteAgentPanel::~RemoteAgentPanel() {
    // Retained-page teardown deletes widgets parented to this viewport and
    // sends ChildRemoved events. Stop filtering before Runtime is destroyed.
    if (runtime_->view) runtime_->view->viewport()->removeEventFilter(this);
    invalidateSessionTasks();
    for (const auto& transfer : runtime_->imageTransfers) transfer->cancel();
    if (!runtime_->session.isEmpty()) {
        runtime_->drafts.insert(sessionKey(runtime_->session), runtime_->editor->toPlainText());
        runtime_->attachmentDrafts.insert(sessionKey(runtime_->session), runtime_->attachments);
    }
    persistOutbox();
}

void RemoteAgentPanel::setCommandHandler(CommandHandler handler) {
    const bool validatedAccount = runtime_->bindingsValidatedRevision == runtime_->replyScopeRevision;
    runtime_->workMode.reset();
    runtime_->modeSection->hide();
    runtime_->modeOptions->hide();
    runtime_->dictation.reset();
    ++runtime_->replyScopeRevision;
    runtime_->draftQuotes.clear();
    clearReply();
    invalidateSessionTasks();
    runtime_->connectorReplies.clear();
    // A replacement transport may represent another authenticated connection.
    // Outstanding reads must not be adopted by its eventual receipts.
    invalidateToolDetailRequests(true);
    runtime_->modelRequests.clear();
    runtime_->modelRequestByOwner.clear();
    runtime_->contextModelChanging = false;
    runtime_->contextRefreshPending = false;
    updateContextUsage();
    runtime_->command = std::move(handler);
    if (validatedAccount) {
        runtime_->bindingsValidatedRevision = runtime_->replyScopeRevision;
        rebindSharedMessageRows(); // explicit transport activation, never ordinary warm metadata
    }
    runtime_->tasks->setEnabled(sessionTasksAvailable());
    refreshTaskEntry();
    requestSessionModel();
}

void RemoteAgentPanel::setConversationHostBinder(ConversationMessageView::HostBinder binder) {
    runtime_->hostBinder = std::move(binder);
    rebindSharedMessageRows();
}
void RemoteAgentPanel::setToolDetailScope(const QString& accountId, quint64 generation) {
    if (runtime_->detailAccount == accountId && runtime_->detailAccountGeneration == generation) return;
    runtime_->historyTrigger->reset();
    ++runtime_->historyScrollRevision;
    runtime_->workMode.reset();
    runtime_->modeSection->hide();
    runtime_->modeOptions->hide();
    runtime_->dictation.reset();
    ++runtime_->replyScopeRevision;
    runtime_->draftQuotes.clear();
    clearReply();
    invalidateSessionTasks();
    runtime_->uploadedImages.clear();
    runtime_->detailAccount = accountId;
    runtime_->detailAccountGeneration = generation;
    invalidateToolDetailRequests(true);
    runtime_->contextScopeCurrent = false;
    runtime_->contextRefreshPending = false;
    runtime_->contextModelChanging = false;
    runtime_->modelRequests.clear();
    runtime_->modelRequestByOwner.clear();
    runtime_->modelConfigurations.clear();
    runtime_->modelConfigurationOrder.clear();
    updateContextUsage();
    runtime_->tasks->setEnabled(sessionTasksAvailable());
}

bool RemoteAgentPanel::sessionTasksAvailable() const {
    if (!runtime_->command || runtime_->detailAccount.isEmpty() || !runtime_->contextScopeCurrent ||
        !runtime_->session.value(QStringLiteral("online")).toBool())
        return false;
    for (const auto* field : {"id", "device_slot", "login_session_id"}) {
        const auto value = runtime_->session.value(QLatin1String(field));
        if (!value.isString() || !maiIsSessionTaskManagementIdentity(value.toString().toStdString())) return false;
    }
    return true;
}

void RemoteAgentPanel::setWatchHandler(std::function<void(const QJsonObject&,bool)> handler) {
    runtime_->watch = std::move(handler);
}

void RemoteAgentPanel::hideEvent(QHideEvent* event) {
    if (runtime_->watch) runtime_->watch(runtime_->session,false);
    QWidget::hideEvent(event);
}

void RemoteAgentPanel::showEvent(QShowEvent* event) {
    if (runtime_->watch) runtime_->watch(runtime_->session,true);
    QWidget::showEvent(event);
    refreshTaskEntry();
}

void RemoteAgentPanel::refreshTaskEntry() {
    if (!isVisible() || !sessionTasksAvailable()) return;
    runtime_->tasks->refreshTasks([this](const QJsonObject& request, AgentSessionTaskDialog::Completion done) {
        manageSessionTasks(request, std::move(done));
    });
}

void RemoteAgentPanel::invalidateSessionTasks() {
    runtime_->tasks->forgetTasks();
    ++runtime_->taskGeneration;
    runtime_->taskRequests.clear();
    const auto dialog = runtime_->taskDialog;
    runtime_->taskDialog.clear();
    if (dialog) dialog->close();
}

void RemoteAgentPanel::openSessionTasks() {
    if (!sessionTasksAvailable()) return;
    if (runtime_->taskDialog && runtime_->taskDialog->isVisible()) {
        runtime_->taskDialog->openAnchored(runtime_->tasks);
        return;
    }
    const auto owner = runtime_->session;
    ++runtime_->taskGeneration;
    runtime_->taskRequests.clear();
    const auto generation = runtime_->taskGeneration;
    const QPointer<RemoteAgentPanel> guard(this);
    auto* dialog = new AgentSessionTaskDialog(
        owner.value(QStringLiteral("device_name")).toString(QStringLiteral("所属设备")).left(120),
        [guard, owner, generation](const QJsonObject& command, AgentSessionTaskDialog::Completion completion) {
            if (!guard || generation != guard->runtime_->taskGeneration ||
                sessionKey(owner) != sessionKey(guard->runtime_->session))
                return;
            guard->manageSessionTasks(command, std::move(completion));
        },
        this);
    dialog->setAttribute(Qt::WA_DeleteOnClose);
    runtime_->taskDialog = dialog;
    connect(dialog, &QDialog::finished, this, [this, dialog](int result) {
        if (runtime_->taskDialog != dialog) return;
        if (result == AgentSessionTaskDialog::EmptyList) runtime_->tasks->forgetTasks();
        runtime_->taskDialog.clear();
        ++runtime_->taskGeneration;
        runtime_->taskRequests.clear();
    });
    dialog->openAnchored(runtime_->tasks);
}

void RemoteAgentPanel::manageSessionTasks(const QJsonObject& request,
                                          std::function<void(const QJsonObject&)> completion) {
    if (!completion) return;
    const auto owner = runtime_->session;
    const auto requestValue = request.value(QStringLiteral("requestId"));
    const auto requestId = requestValue.toString();
    const bool validRequest = requestValue.isString() && maiIsSessionTaskManagementIdentity(requestId.toStdString());
    const auto failure = [owner, requestId, validRequest](const QString& code, const QString& error) {
        return QJsonObject{
            {QStringLiteral("ok"), false},
            {QStringLiteral("requestId"), validRequest ? requestId : QString()},
            {QStringLiteral("session_id"),
             maiIsSessionTaskManagementIdentity(owner.value(QStringLiteral("id")).toString().toStdString())
                 ? owner.value(QStringLiteral("id")).toString()
                 : QString()},
            {QStringLiteral("errorCode"), code},
            {QStringLiteral("error"), error.left(240)}};
    };
    if (!validRequest || !request.value(QStringLiteral("action")).isString() ||
        !maiIsSessionTaskManagementOperation(request.value(QStringLiteral("action")).toString().toStdString()) ||
        request.contains(QStringLiteral("session")) || request.contains(QStringLiteral("op")) ||
        QJsonDocument(request).toJson(QJsonDocument::Compact).size() >= 64 * 1024) {
        completion(failure(QStringLiteral("invalid_input"), QStringLiteral("任务管理参数无效，原草稿保留")));
        return;
    }
    if (!sessionTasksAvailable()) {
        completion(failure(QStringLiteral("not_configured"), QStringLiteral("所属设备不可达或账号已改变，原草稿保留")));
        return;
    }
    const auto previous = runtime_->taskRequests.constFind(requestId);
    if (previous != runtime_->taskRequests.cend() && previous->command != request) {
        completion(
            failure(QStringLiteral("invalid_input"), QStringLiteral("同一任务请求编号的内容已改变，原草稿保留")));
        return;
    }
    if (previous == runtime_->taskRequests.cend() && runtime_->taskRequests.size() >= 64) {
        completion(failure(QStringLiteral("busy"), QStringLiteral("等待所属设备确认的任务操作过多，请稍后重试")));
        return;
    }
    const auto attempt = ++runtime_->taskAttempt;
    runtime_->taskRequests.insert(requestId,
                                  {owner, request, runtime_->detailAccount, runtime_->detailAccountGeneration,
                                   runtime_->taskGeneration, attempt, std::move(completion)});
    const QPointer<RemoteAgentPanel> guard(this);
    const auto fail = [guard, requestId, attempt, failure](const QString& code, const QString& message) {
        if (!guard) return;
        const auto found = guard->runtime_->taskRequests.find(requestId);
        if (found == guard->runtime_->taskRequests.end() || found->attempt != attempt) return;
        const auto pending = found.value();
        guard->runtime_->taskRequests.erase(found);
        // Attempts may reuse their persisted identity after an unknown outcome.
        // An older transport failure/timeout must never clear a later retry.
        if (pending.account == guard->runtime_->detailAccount &&
            pending.accountGeneration == guard->runtime_->detailAccountGeneration &&
            pending.generation == guard->runtime_->taskGeneration &&
            sessionKey(pending.owner) == sessionKey(guard->runtime_->session) && guard->sessionTasksAvailable())
            pending.completion(failure(code, message));
    };
    QTimer::singleShot(30000, this, [fail] {
        fail(QStringLiteral("timeout"), QStringLiteral("等待所属设备确认超时，请刷新任务后重试；原草稿保留"));
    });
    const auto handler = runtime_->command;
    handler(owner, request, [fail](const QString& error) {
        if (!error.isEmpty()) fail(QStringLiteral("unavailable"), error);
    });
}

bool RemoteAgentPanel::receiveSessionTaskResult(const QJsonObject& owner, const QJsonObject& payload) {
    const auto idValue = payload.value(QStringLiteral("command_id"));
    if (!idValue.isString()) return false;
    const auto id = idValue.toString();
    const auto found = runtime_->taskRequests.constFind(id);
    if (found == runtime_->taskRequests.cend()) return false;
    const auto pending = found.value();
    const auto result = payload.value(QStringLiteral("result")).toObject();
    if (!sessionTasksAvailable() || sessionKey(owner) != sessionKey(pending.owner) ||
        sessionKey(runtime_->session) != sessionKey(pending.owner) || pending.account != runtime_->detailAccount ||
        pending.accountGeneration != runtime_->detailAccountGeneration ||
        pending.generation != runtime_->taskGeneration ||
        (payload.contains(QStringLiteral("request_id")) && payload.value(QStringLiteral("request_id")) != idValue) ||
        !result.value(QStringLiteral("ok")).isBool() || result.value(QStringLiteral("requestId")) != idValue ||
        result.value(QStringLiteral("session_id")) != pending.owner.value(QStringLiteral("id")) ||
        QJsonDocument(result).toJson(QJsonDocument::Compact).size() >= 48 * 1024)
        return true;
    if (result.value(QStringLiteral("ok")).toBool()) {
        const auto action = pending.command.value(QStringLiteral("action")).toString();
        if (action == QStringLiteral("session_task_list")) {
            if (!result.value(QStringLiteral("tasks")).isArray() ||
                result.value(QStringLiteral("tasks")).toArray().size() > 50 ||
                !result.value(QStringLiteral("has_more")).isBool() ||
                !taskInteger(result.value(QStringLiteral("next_offset")), 0, 200))
                return true;
            const auto next = result.value(QStringLiteral("next_offset")).toInteger();
            if (result.value(QStringLiteral("has_more")).toBool()
                    ? next <= pending.command.value(QStringLiteral("offset")).toInteger()
                    : next != 0)
                return true;
            for (const auto& value : result.value(QStringLiteral("tasks")).toArray())
                if (!value.isObject() || !taskSummary(value.toObject())) return true;
        } else if (action == QStringLiteral("session_task_cancel")) {
            if (result.value(QStringLiteral("task_id")) != pending.command.value(QStringLiteral("task_id")) ||
                result.value(QStringLiteral("status")) != QStringLiteral("canceled"))
                return true;
        } else {
            const auto task = result.value(QStringLiteral("task")).toObject();
            if (!taskSummary(task) ||
                (action != QStringLiteral("session_task_create") &&
                 task.value(QStringLiteral("task_id")) != pending.command.value(QStringLiteral("task_id"))))
                return true;
            if (action == QStringLiteral("session_task_get")) {
                if (!result.value(QStringLiteral("instruction_base64")).isString() ||
                    result.value(QStringLiteral("instruction_base64")).toString().size() > 5464 ||
                    !taskInteger(result.value(QStringLiteral("instruction_total_bytes")), 0, 16384) ||
                    !taskInteger(result.value(QStringLiteral("next_offset_bytes")), 0, 16384) ||
                    !result.value(QStringLiteral("complete")).isBool() ||
                    (pending.command.contains(QStringLiteral("expected_revision")) &&
                     pending.command.value(QStringLiteral("expected_revision")) !=
                         task.value(QStringLiteral("revision"))))
                    return true;
                const auto bytes = QByteArray::fromBase64Encoding(
                    result.value(QStringLiteral("instruction_base64")).toString().toLatin1(),
                    QByteArray::AbortOnBase64DecodingErrors);
                const auto offset = pending.command.value(QStringLiteral("instruction_offset_bytes")).toInteger();
                const auto total = result.value(QStringLiteral("instruction_total_bytes")).toInteger();
                const auto next = result.value(QStringLiteral("next_offset_bytes")).toInteger();
                const auto limit = pending.command.value(QStringLiteral("instruction_limit_bytes")).toInteger(4096);
                if (!bytes || bytes.decoded.size() > limit || offset + bytes.decoded.size() > total ||
                    result.value(QStringLiteral("instruction_offset_bytes")).toInteger(-1) != offset ||
                    (result.value(QStringLiteral("complete")).toBool()
                         ? offset + bytes.decoded.size() != total || next != 0
                         : bytes.decoded.isEmpty() || next != offset + bytes.decoded.size() || next >= total))
                    return true;
            }
        }
    } else if (!result.value(QStringLiteral("error")).isString())
        return true;
    runtime_->taskRequests.remove(id);
    pending.completion(result);
    return true;
}

void RemoteAgentPanel::invalidateToolDetailRequests(bool clearCache) {
    ++runtime_->detailGeneration;
    runtime_->toolReads.clear();
    runtime_->toolRefresh.clear();
    runtime_->commandQueue.clear();
    runtime_->historyLiveTools.clear();
    if (clearCache) {
        runtime_->toolDetails.clear();
    } else {
        for (auto& detail : runtime_->toolDetails)
            for (auto& field : detail.fields)
                if (!field.pendingId.isEmpty()) {
                    field.pendingId.clear();
                    field.error = QStringLiteral("读取已中断，请重试");
                }
    }
    refreshToolDetailViews();
}

void RemoteAgentPanel::syncToolDetailMetadata(const QJsonObject& tool) {
    const QString key = toolDetailKey(tool);
    auto& detail = runtime_->toolDetails[key];
    const bool existed = !detail.metadata.isEmpty();
    const auto receivedKey=receivedIdentity(runtime_->detailAccount,runtime_->session,tool);
    const bool changed = existed &&
        (detail.receivedKey!=receivedKey || detail.metadata.value(QStringLiteral("detailRevision")) != tool.value(QStringLiteral("detailRevision")) ||
         detail.metadata.value(QStringLiteral("state")) != tool.value(QStringLiteral("state")) ||
         detail.metadata.value(QStringLiteral("callId")) != tool.value(QStringLiteral("callId")) ||
         detail.metadata.value(QStringLiteral("tool")) != tool.value(QStringLiteral("tool")) ||
         detail.metadata.value(QStringLiteral("detailsAvailable")) != tool.value(QStringLiteral("detailsAvailable")));
    if (changed) {
        for (auto it = runtime_->toolReads.begin(); it != runtime_->toolReads.end();)
            it = it->key == key ? runtime_->toolReads.erase(it) : ++it;
        detail.fields.clear();
        detail.restartRequired = false;
        detail.busyIdentityPending = false;
    }
    detail.metadata = tool;
    if (!existed || changed) {
        detail.revision = tool.value(QStringLiteral("detailRevision")).toString();
        detail.state = tool.value(QStringLiteral("state")).toString();
        detail.receivedKey=receivedKey;
        if (!receivedKey.isEmpty()) {
            const auto path=commandDatabase();
            for (const auto& name:toolDetailFields()) {
                auto* raw=mai_received_command_read(path,receivedKey,name.toUtf8());
                if (!raw) continue;
                const auto page=QJsonDocument::fromJson(raw).object();
                mai_received_command_free(raw);
                auto& field=detail.fields[name];
                field.text=page["text"].toString();
                field.raw=field.text.toUtf8();
                field.loaded=true;
                field.totalBytes=page["total"].toInteger();
                field.nextOffset=page["next"].toInteger();
                field.hasMore=field.nextOffset!=0;
            }
            if (runtime_->session["online"].toBool()) runtime_->toolRefresh.insert(key);
        }
    }
    if (!tool.value(QStringLiteral("detailsAvailable")).toBool()) {
        // Old owners may have sent inline data. Display exactly what they did
        // provide without claiming absent fields are empty or complete.
        for (const QString& name : toolDetailFields()) {
            const QJsonValue value = tool.value(name);
            if (!value.isString() && !value.isObject() && !value.isArray()) continue;
            auto& field = detail.fields[name];
            field.text = value.isString() ? value.toString()
                         : QString::fromUtf8((value.isObject() ? QJsonDocument(value.toObject())
                                                               : QJsonDocument(value.toArray())).toJson(QJsonDocument::Indented));
            field.loaded = true;
        }
    }
    if (changed && detail.expanded) runtime_->toolRefresh.insert(key);
}

QJsonObject RemoteAgentPanel::toolDetailPresentation(const QJsonObject& tool) const {
    const auto detail = runtime_->toolDetails.value(toolDetailKey(tool));
    const bool available = detail.metadata.value(QStringLiteral("detailsAvailable")).toBool() &&
                           validDetailRevision(detail.metadata.value(QStringLiteral("detailRevision")).toString());
    const bool online = runtime_->session.value(QStringLiteral("online")).toBool() && bool(runtime_->command);
    QJsonObject presentation{{QStringLiteral("expanded"), detail.expanded},
                              {QStringLiteral("state"), detail.state.isEmpty()
                                   ? tool.value(QStringLiteral("state")).toString() : detail.state}};
    if (!available)
        presentation.insert(QStringLiteral("note"), QStringLiteral("所属设备未提供分页详情；仅显示已有内嵌内容"));
    else if (detail.restartRequired)
        presentation.insert(QStringLiteral("note"), QStringLiteral("详情已更新，请重读；旧页不会拼入新版结果"));
    else if (!online)
        presentation.insert(QStringLiteral("note"), QStringLiteral("所属设备不可达；已缓存内容仍可查看，未读内容可在恢复连接后重试"));
    for (const QString& name : toolDetailFields()) {
        const auto field = detail.fields.value(name);
        QString text = field.text;
        if (!field.loaded) text = !field.pendingId.isEmpty() ? QStringLiteral("正在读取…")
                                       : !field.error.isEmpty() ? field.error
                                       : available ? QStringLiteral("尚未读取") : QStringLiteral("所属设备未提供此字段");
        else if (!field.error.isEmpty()) text += QStringLiteral("\n\n") + field.error;
        const bool canLoad = available && (detail.restartRequired || !field.loaded || field.hasMore || !field.error.isEmpty());
        presentation.insert(name, QJsonObject{{QStringLiteral("text"), text},
                                             {QStringLiteral("invalidUtf8"), field.invalidUtf8},
                                             {QStringLiteral("canLoad"), canLoad},
                                             {QStringLiteral("enabled"), online && field.pendingId.isEmpty()},
                                             {QStringLiteral("button"), detail.restartRequired ? QStringLiteral("重读详情")
                                                  : !field.pendingId.isEmpty() ? QStringLiteral("正在读取…")
                                                  : !field.error.isEmpty() ? QStringLiteral("重试")
                                                  : field.loaded ? QStringLiteral("继续加载") : QStringLiteral("读取")}});
    }
    return presentation;
}

ConversationToolPresentation RemoteAgentPanel::sharedToolPresentation(
    const QJsonObject& tool) const {
    const auto source = toolDetailPresentation(tool);
    const auto detail = runtime_->toolDetails.value(toolDetailKey(tool));
    ConversationToolPresentation value;
    value.externalConnector = runtime_->session["id"].toString().startsWith("hcx_");
    value.messageId = tool.value(QStringLiteral("messageId")).toString();
    value.partId = tool.value(QStringLiteral("id")).toString();
    value.toolName = tool.value(QStringLiteral("tool")).toString();
    value.displayName = tool.value("commandPreview").toString();
    value.state = source.value(QStringLiteral("state")).toString();
    value.expanded = detail.expanded;
    value.note = source.value(QStringLiteral("note")).toString();
    for (const auto& name : toolDetailFields()) {
        const auto type = conversationToolField(name);
        if (!type) continue;
        const auto field = source.value(name).toObject();
        value.fields.insert(*type, {field.value(QStringLiteral("text")).toString(),
                                    field.value(QStringLiteral("button")).toString(), true,
                                    field.value(QStringLiteral("canLoad")).toBool(),
                                    field.value(QStringLiteral("enabled")).toBool(),
                                    field.value(QStringLiteral("invalidUtf8")).toBool()});
    }
    const auto input = detail.fields.value(QStringLiteral("input"));
    const auto output = detail.fields.value(QStringLiteral("output"));
    const bool completeInput =
        input.loaded && !input.hasMore && input.error.isEmpty() && !input.invalidUtf8;
    const QString cwd =
        completeInput
            ? AgentToolDetailRow::workingDirectoryText(
                  value.toolName, input.text,
                  output.loaded && !output.hasMore && !output.invalidUtf8 ? output.text : QString())
            : QStringLiteral("尚未读取完整参数");
    const bool command = AgentToolDetailRow::commandTool(value.toolName);
    value.fields.insert(ConversationToolField::WorkingDirectory, {cwd, {}, command, false, false, false});
    auto& error = value.fields[ConversationToolField::Error];
    error.visible = !error.text.isEmpty() || error.canLoad;
    if (command && completeInput) {
        value.fields[ConversationToolField::Input].text =
            AgentToolDetailRow::parametersText(value.toolName, input.text, &value.shellCommandLength);
    } else if (command) {
        value.shellCommandLength = 0;
    }
    return value;
}

void RemoteAgentPanel::refreshToolDetailViews() {
    for (const auto& binding : runtime_->messageRows) {
        if (!binding.row || !binding.tool || binding.partIds.isEmpty()) continue;
        QVector<ConversationToolPresentation> tools;
        for (const auto& part : binding.partIds) {
            const auto detail = runtime_->toolDetails.constFind(binding.toolOwners.value(part) + QChar(0x1f) + part);
            if (detail != runtime_->toolDetails.cend()) tools.append(sharedToolPresentation(detail->metadata));
        }
        if (tools.size() == binding.partIds.size()) binding.row->updateToolRun(tools);
    }
}

void RemoteAgentPanel::activateToolDetail(const QJsonObject& tool, const QString& field) {
    const QString key = toolDetailKey(tool);
    if (!runtime_->toolDetails.contains(key)) syncToolDetailMetadata(tool);
    auto& detail = runtime_->toolDetails[key];
    if (field.isEmpty()) {
        detail.expanded = !detail.expanded;
        if (detail.expanded && !detail.restartRequired)
            for (const QString& name : toolDetailFields()) requestToolDetailPage(key, name);
    } else if (detail.restartRequired) {
        // A Busy reply proves the snapshot changed. First pages may omit the
        // retired revision; the first returned revision binds the whole refresh.
        detail.fields.clear();
        detail.revision.clear();
        detail.state.clear();
        detail.busyIdentityPending = true;
        detail.restartRequired = false;
        for (const QString& name : toolDetailFields()) requestToolDetailPage(key, name);
    } else if (toolDetailFields().contains(field)) {
        requestToolDetailPage(key, field);
    }
    refreshToolDetailViews();
}

// Limit concurrent owner reads without dropping commands behind a burst.
// An explicit expansion may still ask for the selected field immediately.
void RemoteAgentPanel::drainReceivedCommands() {
    while (!runtime_->commandQueue.isEmpty() && runtime_->toolReads.size()<=9) {
        const auto key=runtime_->commandQueue.takeFirst();
        const auto detail=runtime_->toolDetails.value(key);
        if (detail.receivedKey.isEmpty() || detail.restartRequired ||
            detail.receivedKey!=receivedIdentity(runtime_->detailAccount,runtime_->session,detail.metadata)) continue;
        for (const auto& field : toolDetailFields())
            if (!detail.fields.value(field).loaded) requestToolDetailPage(key,field);
    }
}

void RemoteAgentPanel::requestToolDetailPage(const QString& key, const QString& name) {
    auto found = runtime_->toolDetails.find(key);
    if (found == runtime_->toolDetails.end()) return;
    auto& detail = found.value();
    if (!detail.metadata.value(QStringLiteral("detailsAvailable")).toBool() ||
        !validDetailRevision(detail.metadata.value(QStringLiteral("detailRevision")).toString())) return;
    auto& field = detail.fields[name];
    if (!field.pendingId.isEmpty() || (field.loaded && !field.hasMore && field.error.isEmpty())) return;
    if (!runtime_->command || !runtime_->session.value(QStringLiteral("online")).toBool() ||
        !validModelOwner(runtime_->session)) {
        field.error = QStringLiteral("所属设备不可达，请恢复连接后重试");
        return;
    }
    if (runtime_->toolReads.size() >= 128) {
        field.error = QStringLiteral("正在读取其他详情，请稍后重试");
        return;
    }
    const QString requestId = QUuid::createUuid().toString(QUuid::WithoutBraces);
    QJsonObject command{{QStringLiteral("action"), QStringLiteral("get_tool_detail")},
                         {QStringLiteral("requestId"), requestId},
                         {QStringLiteral("messageId"), detail.metadata.value(QStringLiteral("messageId"))},
                         {QStringLiteral("partId"), detail.metadata.value(QStringLiteral("id"))},
                         {QStringLiteral("field"), name},
                         {QStringLiteral("offset"), field.loaded ? field.nextOffset : 0},
                         {QStringLiteral("limit"), 4096}};
    if (!detail.revision.isEmpty()) command.insert(QStringLiteral("detailRevision"), detail.revision);
    const QJsonObject current = runtime_->session;
    runtime_->toolReads.insert(requestId, {current, command, key, runtime_->detailAccount,
                                           runtime_->detailAccountGeneration, runtime_->detailGeneration});
    field.pendingId = requestId;
    field.error.clear();
    QPointer<RemoteAgentPanel> guard(this);
    const auto fail = [guard, requestId](const QString& error) {
        if (!guard) return;
        const auto request = guard->runtime_->toolReads.find(requestId);
        if (request == guard->runtime_->toolReads.end()) return;
        const auto read = request.value();
        guard->runtime_->toolReads.erase(request);
        auto& field = guard->runtime_->toolDetails[read.key].fields[read.command.value(QStringLiteral("field")).toString()];
        if (field.pendingId != requestId) return;
        field.pendingId.clear();
        field.error = error.isEmpty() ? QStringLiteral("所属设备未确认详情读取，请重试") : error.left(240);
        guard->refreshToolDetailViews();
        QTimer::singleShot(0,guard,&RemoteAgentPanel::drainReceivedCommands);
    };
    QTimer::singleShot(30'000, this, [fail] { fail({}); });
    // Read-only and deliberately outside the durable business outbox: reconnect
    // never replays a tool execution or silently downloads the remaining pages.
    runtime_->command(current, command, [fail](const QString& error) { if (!error.isEmpty()) fail(error); });
}

bool RemoteAgentPanel::receiveToolDetailResult(const QJsonObject& owner, const QJsonObject& payload) {
    // command_id is the common wire identity. Android owners do not publish the
    // Desktop-specific optional request_id projection for these read commands.
    const QString id = payload.value(QStringLiteral("command_id")).toString();
    const auto found = runtime_->toolReads.constFind(id);
    if (found == runtime_->toolReads.cend()) return false;
    const auto read = found.value();
    const auto result = payload.value(QStringLiteral("result")).toObject();
    if ((payload.contains(QStringLiteral("request_id")) &&
         payload.value(QStringLiteral("request_id")).toString() != id) ||
        sessionKey(owner) != sessionKey(read.owner) || sessionKey(runtime_->session) != sessionKey(read.owner) ||
        read.account != runtime_->detailAccount || read.accountGeneration != runtime_->detailAccountGeneration ||
        read.generation != runtime_->detailGeneration || !result.value(QStringLiteral("ok")).isBool() ||
        result.value(QStringLiteral("requestId")).toString() != id ||
        result.value(QStringLiteral("sessionId")) != read.owner.value(QStringLiteral("id"))) return true;
    for (const QString& name : {QStringLiteral("messageId"), QStringLiteral("partId"), QStringLiteral("field"), QStringLiteral("offset")})
        if (result.value(name) != read.command.value(name)) return true;
    auto detail = runtime_->toolDetails.find(read.key);
    if (detail == runtime_->toolDetails.end()) return true;
    const QString fieldName = read.command.value(QStringLiteral("field")).toString();
    auto& field = detail->fields[fieldName];
    if (field.pendingId != id) return true;
    QTimer::singleShot(0,this,&RemoteAgentPanel::drainReceivedCommands);
    if (!result.value(QStringLiteral("ok")).toBool()) {
        if (result.value(QStringLiteral("errorCode")) == QStringLiteral("busy")) {
            for (auto it = runtime_->toolReads.begin(); it != runtime_->toolReads.end();)
                it = it->key == read.key ? runtime_->toolReads.erase(it) : ++it;
            detail->fields.clear();
            detail->restartRequired = true;
            detail->busyIdentityPending = false;
        } else {
            runtime_->toolReads.remove(id);
            field.pendingId.clear();
            field.error = result.value(QStringLiteral("error")).toString(QStringLiteral("所属设备无法读取详情")).left(240);
        }
        refreshToolDetailViews();
        return true;
    }
    const QString revision = result.value(QStringLiteral("detailRevision")).toString();
    const QString state = result.value(QStringLiteral("state")).toString();
    const bool freshBusyIdentity = detail->busyIdentityPending && detail->revision.isEmpty() && detail->state.isEmpty();
    const bool knownState = state == QStringLiteral("pending") || state == QStringLiteral("running") ||
                            state == QStringLiteral("completed") || state == QStringLiteral("error") ||
                            state == QStringLiteral("canceled") || state == QStringLiteral("declined");
    if (!validDetailRevision(revision) || (!detail->revision.isEmpty() && revision != detail->revision) ||
        (!read.command.value(QStringLiteral("detailRevision")).toString().isEmpty() &&
         revision != read.command.value(QStringLiteral("detailRevision")).toString()) ||
        result.value(QStringLiteral("tool")) != detail->metadata.value(QStringLiteral("tool")) ||
        !knownState || (!freshBusyIdentity && state != detail->state) ||
        (detail->metadata.contains(QStringLiteral("callId")) &&
         result.value(QStringLiteral("callId")) != detail->metadata.value(QStringLiteral("callId")))) return true;
    const auto integer = [&](const QString& name) {
        const QJsonValue value = result.value(name);
        const qint64 number = value.toInteger(-1);
        return value.isDouble() && number >= 0 && double(number) == value.toDouble() ? number : qint64(-1);
    };
    const qint64 offset = integer(QStringLiteral("offset"));
    const qint64 bytes = integer(QStringLiteral("sourceBytesRead"));
    const qint64 total = integer(QStringLiteral("totalBytes"));
    const qint64 next = integer(QStringLiteral("nextOffset"));
    if (offset < 0 || bytes < 0 || bytes > 4096 || total < offset || bytes > total - offset || next < 0 ||
        !result.value(QStringLiteral("hasMore")).isBool() || !result.value(QStringLiteral("textIsValidUtf8")).isBool() ||
        !result.value(QStringLiteral("text")).isString()) return true;
    const bool more = result.value(QStringLiteral("hasMore")).toBool();
    if (more != (offset + bytes < total) || next != (more ? offset + bytes : 0) || (more && bytes == 0) ||
        (offset != 0 && (!field.loaded || field.nextOffset != offset || field.totalBytes != total))) return true;
    const QString text = result.value(QStringLiteral("text")).toString();
    const bool validUtf8 = result.value(QStringLiteral("textIsValidUtf8")).toBool();
    QByteArray raw = validUtf8 ? text.toUtf8()
                             : QByteArray::fromBase64(result.value(QStringLiteral("rawBase64")).toString().toLatin1(),
                                                      QByteArray::AbortOnBase64DecodingErrors);
    QStringDecoder decoder(QStringDecoder::Utf8, QStringConverter::Flag::Stateless);
    const QString decoded = decoder(raw);
    if (raw.size() != bytes || decoded != text || decoder.hasError() == validUtf8) return true;
    runtime_->toolReads.remove(id);
    field.pendingId.clear();
    field.error.clear();
    if (offset == 0) { field.text.clear(); field.raw.clear(); field.invalidUtf8 = false; }
    field.raw += raw;
    field.text += text;
    field.invalidUtf8 |= !validUtf8;
    field.loaded = true;
    field.totalBytes = total;
    field.nextOffset = next;
    field.hasMore = more;
    detail->revision = revision;
    detail->state = state;
    detail->busyIdentityPending = false;
    if (!field.invalidUtf8 && !detail->receivedKey.isEmpty() && detail->metadata["detailRevision"]==revision &&
        detail->state==detail->metadata["state"] && field.raw.size()<=65536) {
        const auto page=QJsonDocument(QJsonObject{{"text",field.text},{"next",next},{"total",total}}).toJson(QJsonDocument::Compact);
        const auto name=read.command["field"].toString().toUtf8();
        const auto path=commandDatabase(), identity=detail->receivedKey;
        (void)QtConcurrent::run([path,identity,name,page]{mai_received_command_save(path,identity,name,page);});
    }
    refreshToolDetailViews();
    return true;
}
void RemoteAgentPanel::setHistoryHandler(HistoryHandler handler) {
    runtime_->historyTrigger->reset();
    ++runtime_->historyScrollRevision;
    ++runtime_->historyGeneration;
    runtime_->historyInFlight = false;
    runtime_->historyTimeout.stop();
    runtime_->history = std::move(handler);
}
void RemoteAgentPanel::setDownloadHandler(DownloadHandler handler) {
    runtime_->download = std::move(handler);
}

void RemoteAgentPanel::setImageAccessProvider(ImageAccessProvider provider) {
    for (const auto& transfer : runtime_->imageTransfers) transfer->cancel();
    runtime_->imageTransfers.clear();
    runtime_->imageAccess = std::move(provider);
    ++runtime_->imageGeneration;
    for (const auto& item : runtime_->messageRows.keys()) {
        const auto value = runtime_->messageRows.value(item);
        if (value.row && !value.attachmentPart.isEmpty()) {
            bindSharedMessageRow(item);
            prepareRemoteAttachment(value.row, value.messageId, value.attachmentPart, true);
        }
    }
}

QJsonObject RemoteAgentPanel::session() const {
    return runtime_->session;
}

void RemoteAgentPanel::positionActionPanel() {
    runtime_->actionPanel->adjustSize();
    QPoint position = runtime_->more->mapToGlobal(
        QPoint(runtime_->more->width() - runtime_->actionPanel->width(), runtime_->more->height() + UiZoom::s(6)));
    QScreen* screen = QGuiApplication::screenAt(position);
    if (!screen) screen = QGuiApplication::primaryScreen();
    if (screen) {
        const QRect available = screen->availableGeometry();
        position.setX(qBound(available.left(), position.x(), available.right() - runtime_->actionPanel->width() + 1));
        if (position.y() + runtime_->actionPanel->height() > available.bottom())
            position.setY(runtime_->more->mapToGlobal(QPoint(0, 0)).y() - runtime_->actionPanel->height() - UiZoom::s(6));
    }
    runtime_->actionPanel->move(position);
}

void RemoteAgentPanel::updateSessionModelControls() {
    const auto key = sessionKey(runtime_->session);
    const auto configuration = runtime_->modelConfigurations.value(key).value;
    const bool pending = runtime_->modelRequestByOwner.contains(key);
    const bool available = validModelOwner(runtime_->session) && runtime_->command &&
                           runtime_->session.value(QStringLiteral("online")).toBool() &&
                           !runtime_->session.value(QStringLiteral("busy")).toBool() &&
                           !configuration.isEmpty() && !pending;
    const auto model = configuration.value(QStringLiteral("model")).toString();
    const auto effort = configuration.value(QStringLiteral("reasoningEffort")).toString();
    // A connector advertises its own model and per-model effort choices.
    // Ordinary creator rooms retain the authenticated account catalog.
    const bool connector = runtime_->session["id"].toString().startsWith("hcx_");
    const auto catalog = configuration["models"].toArray();
    const bool changed = connector != runtime_->connectorCatalog || runtime_->catalog != catalog;
    QString title = connector ? model : DesktopAccountModelClient::displayName(model);
    QStringList levels;
    if (connector) {
        for (const auto& item : catalog) {
            const auto row = item.toObject();
            if (row["id"] != model) continue;
            if (!row["title"].toString().isEmpty()) title = row["title"].toString();
            for (const auto& v : row["efforts"].toArray())
                if (v.isString() && !levels.contains(v.toString())) levels.append(v.toString());
        }
    } else {
        levels = {"low","medium","high","xhigh","max"};
    }
    const auto rebuild = [this](QWidget* list, QList<QPushButton*>& buttons, const QString& key,
                                const QString& prefix, const QList<QPair<QString,QString>>& choices) {
        for (auto* button : buttons) {
            list->layout()->removeWidget(button);
            button->hide();
            button->setObjectName({});
            button->deleteLater();
        }
        buttons.clear();
        for (const auto& [id, label] : choices) {
            auto* option = new QPushButton(label, list);
            option->setObjectName(prefix + id);
            option->setProperty(key.toLatin1().constData(), id);
            option->setCheckable(true);
            option->setFixedHeight(UiZoom::s(38));
            list->layout()->addWidget(option);
            buttons.append(option);
            connect(option, &QPushButton::clicked, this, [this, option, key, id] {
                if (!option->isVisible() || !option->isEnabled()) return;
                updateSessionModelControls(); // The owner must confirm before the checkmark moves.
                runtime_->actionPanel->hide();
                QJsonObject command{{"action","set_model"},{key,id}};
                if (key == "reasoningEffort")
                    command["model"] = runtime_->modelConfigurations.value(sessionKey(runtime_->session)).value["model"];
                sendSessionModelCommand(command);
            });
        }
    };
    if (changed || (!connector && runtime_->modelButtons.isEmpty())) {
        runtime_->connectorCatalog = connector;
        runtime_->catalog = catalog;
        QList<QPair<QString,QString>> choices;
        if (connector) {
            for (const auto& entry : catalog) {
                const auto row = entry.toObject();
                const auto id = row["id"].toString(), name = row["title"].toString();
                choices.append({id,name.isEmpty() ? id : name});
            }
        } else {
            for (const auto& id : sessionModelChoices()) choices.append({id,DesktopAccountModelClient::displayName(id)});
        }
        rebuild(runtime_->modelOptions, runtime_->modelButtons, "model", "remoteAgentModelOption-", choices);
        runtime_->modelScroll->setFixedHeight(qMin(UiZoom::s(int(choices.size()) * 38 + 8),
            qMax(UiZoom::s(76),runtime_->more->screen()->availableGeometry().height() / 2)));
    }
    if (changed || levels != runtime_->levels) {
        runtime_->levels = levels;
        QList<QPair<QString,QString>> choices;
        for (const auto& id : levels) choices.append({id,sessionEffortTitle(id)});
        rebuild(runtime_->effortOptions, runtime_->effortButtons, "reasoningEffort", "remoteAgentEffortOption-", choices);
    }
    const auto capability = maiCloudModelInfo(model.toStdString());
    const bool effortAvailable = available && (connector ? !levels.isEmpty() : capability && capability->supportsReasoningEffort);
    runtime_->modelValue->setText(model.isEmpty() ? pending ? tr("正在读取") : tr("未确认") : title);
    runtime_->effortValue->setText(sessionEffortTitle(effort));
    runtime_->effortSection->setVisible(!connector || !levels.isEmpty());
    runtime_->modeSection->setEnabled(runtime_->workMode.available() && runtime_->command &&
        runtime_->session["online"].toBool() && !runtime_->session["busy"].toBool() && !pending);
    runtime_->modeOptions->setEnabled(runtime_->modeSection->isEnabled());
    runtime_->modelSection->setAccessibleName(QStringLiteral("主模型：") + runtime_->modelValue->text());
    runtime_->effortSection->setAccessibleName(QStringLiteral("思考强度：") + runtime_->effortValue->text());
    const QString detail = pending ? QStringLiteral("正在等待所属设备确认") : QString();
    runtime_->modelSection->setToolTip(detail);
    runtime_->effortSection->setToolTip(detail);
    runtime_->modelSection->setEnabled(available);
    runtime_->effortSection->setEnabled(effortAvailable);
    runtime_->more->setEnabled(validModelOwner(runtime_->session));
    for (auto* option : runtime_->modelButtons) {
        option->setChecked(option->property("model").toString() == model);
        option->setEnabled(available);
    }
    for (auto* option : runtime_->effortButtons) {
        const auto value = option->property("reasoningEffort").toString();
        option->setVisible(connector || maiIsValidReasoningEffortForModel(model.toStdString(), value.toStdString()));
        option->setChecked(value == effort);
        option->setEnabled(effortAvailable);
    }
}

void RemoteAgentPanel::updateContextUsage(const QJsonObject& payload) {
    MaiModelContextUsage usage;
    const auto value = payload.value(QStringLiteral("contextUsage"));
    if (runtime_->contextScopeCurrent && !runtime_->contextModelChanging && value.isString()) {
        const auto source = value.toString().toUtf8();
        if (!source.isEmpty() && source.size() <= 16 * 1024) {
            const auto decoded = MaiSessionRecordCodec::decodeContextUsage(source.toStdString());
            if (decoded) usage = decoded.value();
        }
    }
    const auto model = runtime_->modelConfigurations.value(sessionKey(runtime_->session)).value
                           .value(QStringLiteral("model")).toString();
    // A late snapshot from the previous model cannot restore its occupancy
    // after the owner acknowledged a new configuration. Accumulators survive.
    if (!model.isEmpty() && QString::fromStdString(usage.model) != model) usage.samplingValid = false;
    const auto presentation = presentAgentContextUsage(usage);
    runtime_->contextSize->setText(presentation.text);
    runtime_->contextSize->setToolTip(presentation.detail);
    const bool connector = runtime_->session["id"].toString().startsWith("hcx_");
    runtime_->contextSize->setVisible(!connector && !runtime_->session.isEmpty());
    runtime_->contextUsageBar->setToolTip(presentation.detail);
    if (presentation.usedPercent && !connector) {
        const auto percent = *presentation.usedPercent;
        UiPalette::setStyleSheet(runtime_->contextUsageBar, agentContextProgressStyle(percent));
        runtime_->contextUsageBar->setValue(percent);
        runtime_->contextUsageBar->show();
    } else {
        runtime_->contextUsageBar->hide();
    }
}

void RemoteAgentPanel::observeOwnerBusy(bool busy) {
    const bool finished = runtime_->contextOwnerBusy && !busy;
    runtime_->contextOwnerBusy = busy;
    if (!finished) return;
    refreshTaskEntry();
    // One authoritative read per observed completion covers old transports
    // which do not yet forward usage room-state. Never poll while idle.
    requestContextRefresh();
}

void RemoteAgentPanel::requestContextRefresh() {
    if (!runtime_->contextScopeCurrent) return;
    const auto key = sessionKey(runtime_->session);
    if (runtime_->modelRequestByOwner.contains(key)) runtime_->contextRefreshPending = true;
    else requestSessionModel();
}

void RemoteAgentPanel::invalidateReplacedModelOwner(const QJsonObject& owner) {
    if (!validModelOwner(owner)) return;
    const auto replaced = [&](const QJsonObject& previous) {
        return sameModelRoom(previous, owner) && sessionKey(previous) != sessionKey(owner);
    };
    for (auto it = runtime_->modelRequests.begin(); it != runtime_->modelRequests.end();) {
        if (!replaced(it->owner)) { ++it; continue; }
        const auto key = sessionKey(it->owner);
        if (runtime_->modelRequestByOwner.value(key) == it.key()) runtime_->modelRequestByOwner.remove(key);
        it = runtime_->modelRequests.erase(it);
    }
    for (auto it = runtime_->modelConfigurations.begin(); it != runtime_->modelConfigurations.end();) {
        if (!replaced(it->owner)) { ++it; continue; }
        runtime_->modelConfigurationOrder.removeAll(it.key());
        it = runtime_->modelConfigurations.erase(it);
    }
}

void RemoteAgentPanel::requestSessionModel() {
    sendSessionModelCommand({{QStringLiteral("action"), QStringLiteral("get_session")}});
}

void RemoteAgentPanel::sendSessionModelCommand(const QJsonObject& requested) {
    const QJsonObject owner = runtime_->session;
    const auto key = sessionKey(owner);
    if (!runtime_->command || !validModelOwner(owner) || !owner.value(QStringLiteral("online")).toBool() ||
        runtime_->modelRequestByOwner.contains(key)) return;
    const bool changing = requested.value(QStringLiteral("action")) == QStringLiteral("set_model");
    if (changing && (owner.value(QStringLiteral("busy")).toBool() || !runtime_->modelConfigurations.contains(key)))
        return;
    if (runtime_->modelRequests.size() >= 128) return;
    QJsonObject command = requested;
    if (changing && !owner["id"].toString().startsWith("hcx_") && command.contains(QStringLiteral("reasoningEffort")) &&
        (!command.value(QStringLiteral("reasoningEffort")).isString() ||
         !maiIsValidReasoningEffortForModel(command.value(QStringLiteral("model")).toString().toStdString(),
                                            command.value(QStringLiteral("reasoningEffort")).toString().toStdString())))
        return;
    const auto requestId = QUuid::createUuid().toString(QUuid::WithoutBraces);
    command.insert(QStringLiteral("requestId"), requestId);
    runtime_->modelRequests.insert(requestId, {owner, command});
    runtime_->modelRequestByOwner.insert(key, requestId);
    if (changing) {
        runtime_->contextModelChanging = true;
        updateContextUsage();
    }
    updateSessionModelControls();
    QPointer<RemoteAgentPanel> guard(this);
    const auto fail = [guard, key, requestId, changing](const QString& error) {
        if (!guard || !guard->runtime_->modelRequests.contains(requestId) ||
            guard->runtime_->modelRequestByOwner.value(key) != requestId)
            return;
        guard->runtime_->modelRequests.remove(requestId);
        guard->runtime_->modelRequestByOwner.remove(key);
        // A lost enqueue/ACK can leave a completed owner mutation. Require a new
        // explicit read before showing/selecting a model after this unknown result.
        if (changing) {
            guard->runtime_->modelConfigurations.remove(key);
            guard->runtime_->modelConfigurationOrder.removeAll(key);
            if (sessionKey(guard->runtime_->session) == key) {
                guard->runtime_->contextModelChanging = false;
                guard->updateContextUsage();
            }
        }
        guard->updateSessionModelControls();
        guard->showSessionModelFailure(key, error);
        if (sessionKey(guard->runtime_->session) == key && guard->runtime_->contextRefreshPending) {
            guard->runtime_->contextRefreshPending = false;
            guard->requestSessionModel();
        }
    };
    QTimer::singleShot(30'000, this, [fail] { fail(QStringLiteral("所属设备未确认会话模型，请重新读取后重试")); });
    // Connector rooms accept the authenticated connector_command envelope.
    // Preserve the same outstanding request and owner checks as set_model.
    if (changing && owner["id"].toString().startsWith("hcx_")) {
        auto selection = requested;
        selection.remove("action");
        command = {{"action","connector_command"},{"name","select_model"},{"requestId",requestId},
                   {"argument",QString::fromUtf8(QJsonDocument(selection).toJson(QJsonDocument::Compact))}};
    }
    runtime_->command(owner, command, [fail](const QString& error) { if (!error.isEmpty()) fail(error); });
}

bool RemoteAgentPanel::receiveSessionModelResult(const QJsonObject& owner, const QJsonObject& payload) {
    QString id = payload.value(QStringLiteral("request_id")).toString();
    if (id.isEmpty()) id = payload.value(QStringLiteral("command_id")).toString();
    const auto it = runtime_->modelRequests.constFind(id);
    if (it == runtime_->modelRequests.cend()) return false;
    const auto request = it.value();
    const auto key = sessionKey(request.owner);
    const auto commandId = payload.value(QStringLiteral("command_id")).toString();
    if (sessionKey(owner) != key || runtime_->modelRequestByOwner.value(key) != id ||
        (!commandId.isEmpty() && commandId != id)) return true;
    const auto result = payload.value(QStringLiteral("result")).toObject();
    const auto expectedSession = request.owner.value(QStringLiteral("id"));
    if (!result.value(QStringLiteral("ok")).isBool() ||
        (result.contains(QStringLiteral("session")) && result.value(QStringLiteral("session")) != expectedSession))
        return true;
    if (result.value(QStringLiteral("ok")).toBool()) {
        const auto model = result.value(QStringLiteral("model")).toString();
        const auto effort = result.value(QStringLiteral("reasoningEffort")).toString();
        const auto wire = result.value(QStringLiteral("wire")).toString();
        const bool local = model.startsWith(QStringLiteral("local:")) && model.size() > 6 && model.size() <= 256 &&
                           !QRegularExpression(QStringLiteral("[\\x00-\\x1f\\x7f]")).match(model).hasMatch();
        const bool validEffort = result.value(QStringLiteral("reasoningEffort")).isString() &&
                                 maiIsValidReasoningEffortForModel(model.toStdString(), effort.toStdString());
        const auto capability = maiCloudModelInfo(model.toStdString());
        // 型号、强度和线协议是同一份确认配置，不能只验证 wire 是某个合法枚举。
        const bool validWire = local ? wire == QStringLiteral("local")
                                     : capability && wire == QString::fromUtf8(maiWireApiToString(capability->wire));
        if (result.value(QStringLiteral("session")) != expectedSession) return true;
        const bool connector = expectedSession.toString().startsWith("hcx_");
        if (connector) {
            // CLI IDs belong to the owner, never to the viewer's cloud catalog.
            const auto choices = result["models"].toArray();
            if (choices.isEmpty() || choices.size() > 256 || !result["reasoningEffort"].isString()) return true;
            QSet<QString> ids;
            for (const auto& entry : choices) {
                const auto row = entry.toObject();
                const auto id = row["id"].toString();
                if (id.isEmpty() || id.size() > 512 || ids.contains(id) || !row["efforts"].isArray() ||
                    row["efforts"].toArray().size() > 32) return true;
                ids.insert(id);
            }
            if (!model.isEmpty() && !ids.contains(model)) return true;
        } else if ((!sessionModelChoices().contains(model) && !local) || !validEffort || !validWire) return true;
        if (request.command.value(QStringLiteral("action")) == QStringLiteral("set_model") &&
            (request.command.value(QStringLiteral("model")) != result.value(QStringLiteral("model")) ||
             (request.command.contains(QStringLiteral("reasoningEffort")) &&
              request.command.value(QStringLiteral("reasoningEffort")) !=
                  result.value(QStringLiteral("reasoningEffort")))))
            return true;
        QJsonObject configuration{{QStringLiteral("session"), result.value(QStringLiteral("session"))},
                                        {QStringLiteral("model"), model},
                                        {QStringLiteral("reasoningEffort"), effort},
                                        {QStringLiteral("wire"), wire}};
        if (connector) configuration["models"] = result["models"];
        runtime_->modelConfigurations.insert(key, {request.owner, configuration});
        runtime_->modelConfigurationOrder.removeAll(key);
        runtime_->modelConfigurationOrder.append(key);
        while (runtime_->modelConfigurationOrder.size() > 128)
            runtime_->modelConfigurations.remove(runtime_->modelConfigurationOrder.takeFirst());
        if (sessionKey(runtime_->session) == key) {
            runtime_->contextModelChanging = false;
            updateContextUsage(result);
            if (runtime_->modelStatusOwner == key && !runtime_->modelStatus.isEmpty())
                showStatus({});
            runtime_->modelStatus.clear();
            runtime_->modelStatusOwner.clear();
        }
    } else if (sessionKey(runtime_->session) == key) {
        runtime_->contextModelChanging = false;
        updateContextUsage();
        showSessionModelFailure(key, result.value(QStringLiteral("error")).toString());
    }
    runtime_->modelRequests.remove(id);
    runtime_->modelRequestByOwner.remove(key);
    updateSessionModelControls();
    if (sessionKey(runtime_->session) == key && runtime_->contextRefreshPending) {
        runtime_->contextRefreshPending = false;
        requestSessionModel();
    }
    return true;
}

void RemoteAgentPanel::showSessionModelFailure(const QString& ownerKey, const QString& message) {
    if (ownerKey != sessionKey(runtime_->session)) return;
    const QString reason = message.isEmpty() ? QStringLiteral("所属设备拒绝读取或修改会话模型") : message.left(120);
    showStatus(reason, true);
    runtime_->modelStatus = reason;
    runtime_->modelStatusOwner = ownerKey;
}

void RemoteAgentPanel::openSession(const QJsonObject& remote) {
    bindSession(remote, false);
}

void RemoteAgentPanel::bindSession(const QJsonObject& remote, bool cleared) {
    const QString previous = sessionKey(runtime_->session);
    const QString next = sessionKey(remote);
    if (previous != next || !remote.value(QStringLiteral("online")).toBool()) invalidateSessionTasks();
    if (previous != next || cleared) {
        runtime_->historyTrigger->reset();
        runtime_->workMode.reset();
        runtime_->modeSection->hide();
        runtime_->modeOptions->hide();
        runtime_->dictation.reset();
        ++runtime_->replyScopeRevision;
        if (!previous.isEmpty() && previous != next && !runtime_->quoteMessageId.isEmpty())
            runtime_->draftQuotes.insert(previous, {runtime_->quoteMessageId, runtime_->quotePreview});
        if (cleared) runtime_->draftQuotes.remove(next);
        clearReply();
        runtime_->contextModelChanging = false;
        runtime_->contextRefreshPending = false;
        runtime_->contextOwnerBusy = remote.value(QStringLiteral("busy")).toBool();
        runtime_->contextCompletedTools.clear();
        runtime_->contextCompletedToolOrder.clear();
        invalidateToolDetailRequests(true);
        runtime_->actionPanel->hide();
        runtime_->modelScroll->hide();
        runtime_->effortOptions->hide();
        runtime_->modelStatus.clear();
        runtime_->modelStatusOwner.clear();
        for (const auto& transfer : runtime_->imageTransfers) transfer->cancel();
        runtime_->imageTransfers.clear();
        ++runtime_->imageGeneration;
        ++runtime_->historyGeneration;
        runtime_->historyInFlight = false;
        runtime_->historyTimeout.stop();
        if (!previous.isEmpty()) {
            runtime_->drafts.insert(previous, runtime_->editor->toPlainText());
            runtime_->attachmentDrafts.insert(previous, runtime_->attachments);
        }
        runtime_->restoringDraft = true;
        runtime_->editor->setPlainText(runtime_->drafts.value(next));
        runtime_->restoringDraft = false;
        runtime_->attachments = runtime_->attachmentDrafts.value(next);
        const auto quote = runtime_->draftQuotes.take(next);
        if (!quote.first.isEmpty()) beginReply(quote.first, quote.second);
        runtime_->messages.clear();
        runtime_->windowUpdates.clear();
        runtime_->windowUpdateOrder.clear();
        runtime_->historyMessageIds.clear();
        runtime_->questionMessages.clear();
        runtime_->questions = {};
        renderRequests({});
        runtime_->rendered.clear();
        runtime_->messageRows.clear();
        runtime_->toolRunExpanded.clear();
        runtime_->optimisticMessages.clear();
        runtime_->localTail.clear();
        runtime_->latestDisplayTime = 0;
        runtime_->localImages.clear();
        runtime_->uploadedImages.clear();
        runtime_->view->clear();
        runtime_->thinking = nullptr;
        runtime_->timedTurn.clear();
        runtime_->taskStarted = 0;
        runtime_->oldest.clear();
        runtime_->hasEarlierHistory = false;
        runtime_->historyBefore.clear();
        ++runtime_->historyScrollRevision;
        runtime_->pendingCommand = false;
        runtime_->awaitingResponse = false;
        runtime_->finishedTurns.clear();
    }
    runtime_->session = remote;
    const bool connector = remote["id"].toString().startsWith("hcx_");
    runtime_->more->setVisible(!remote.isEmpty());
    QStringList native{"status","interrupt","help"};
    const bool desktop = remote["device_slot"] == "mac" || remote["device_slot"] == "windows";
    if (desktop) native << "goal" << "compact";
    runtime_->commands->bind(remote.isEmpty() ? QString() : next, [this, next, connector, desktop](QString name, QString arg, ConnectorCommandButton::Reply reply) {
        const auto target = runtime_->session;
        if (sessionKey(target) != next || !runtime_->command || !target["online"].toBool())
            return reply({{"error", tr("所属电脑不可用")}});
        if (!connector && (!desktop || name == "interrupt")) {
            const auto ok = [reply](QString body) { reply({{"ok",true},{"text",body}}); };
            if (name == "status") {
                QStringList lines{tr("### MaiChat Agent"),tr("- **设备**　%1").arg(target["device_name"].toString()),
                    tr("- **状态**　%1").arg(target["busy"].toBool() ? tr("运行中") : tr("空闲")),
                    tr("- **模型**　%1").arg(runtime_->modelValue->text()),
                    tr("- **思考强度**　%1").arg(runtime_->effortValue->text()),
                    tr("- **会话**　%1").arg(target["id"].toString())};
                if (!runtime_->contextSize->text().isEmpty()) lines << "- " + runtime_->contextSize->text();
                return ok(lines.join('\n'));
            }
            if (name == "interrupt" && runtime_->stop->isEnabled()) {
                runtime_->stop->click();
                return ok(tr("已请求中断当前任务"));
            }
            return reply({{"error",tr("当前会话无法执行此命令")}});
        }
        if (runtime_->connectorReplies.size() >= 8) return reply({{"error", tr("请等待已有命令完成")}});
        const auto id = QUuid::createUuid().toString(QUuid::WithoutBraces);
        const QJsonObject request{{"action",connector ? "connector_command" : "agent_command"}, {"requestId",id}, {"name",name}, {"argument",arg}};
        runtime_->connectorReplies.insert(id, {next, std::move(reply)});
        const auto fail = [guard = QPointer<RemoteAgentPanel>(this), id](const QString& error) {
            if (!guard || error.isEmpty()) return;
            auto pending = guard->runtime_->connectorReplies.take(id);
            if (pending.reply) pending.reply({{"error",error}});
        };
        QTimer::singleShot(31000, this, [fail] { fail(tr("所属电脑未确认命令，请检查会话状态")); });
        runtime_->command(target, request, fail);
    }, runtime_->more, connector ? QStringList{} : native);
    if (previous != next) refreshAttachments();
    runtime_->contextScopeCurrent = true;
    const auto pendingModel = runtime_->modelRequests.value(runtime_->modelRequestByOwner.value(next));
    runtime_->contextModelChanging = pendingModel.command.value(QStringLiteral("action")) == QStringLiteral("set_model");
    if (previous != next) updateContextUsage();
    invalidateReplacedModelOwner(remote);
    runtime_->owners.insert(next, remote);
    // Restoring the view must not make existing local prompts wait for a
    // history round trip. Render only the newly selected room's outbox.
    if ((previous != next || cleared) && !runtime_->outbox.isEmpty()) renderMessages();
    dispatchQueued();
    updateControls();
    // A switch to a room without a cached page must retire the old Stop
    // immediately, even if the owner's history request never returns.
    updateThinking();
    refreshTaskEntry();
    if (previous == next && !runtime_->messages.isEmpty()) {
        requestSessionModel();
        return;
    }
    // Clear the previous status without reserving a row above the composer
    // during history reads. Failures and timeouts still report here.
    showStatus({});
    requestHistory({}, kRemoteHistoryPageSize);
    requestSessionModel();
}

void RemoteAgentPanel::updateSession(const QJsonObject& remote) {
    invalidateReplacedModelOwner(remote);
    runtime_->owners.insert(sessionKey(remote), remote);
    if (sessionKey(remote) != sessionKey(runtime_->session)) {
        if (sameModelRoom(remote, runtime_->session)) {
            runtime_->historyTrigger->reset();
            ++runtime_->historyScrollRevision;
            invalidateSessionTasks();
            runtime_->contextScopeCurrent = false;
            runtime_->contextRefreshPending = false;
            updateContextUsage();
            invalidateToolDetailRequests(false);
            runtime_->session.insert(QStringLiteral("online"), false);
            runtime_->awaitingResponse = false;
            updateThinking();
            refreshToolDetailViews();
            runtime_->actionPanel->hide();
            updateControls();
            showStatus(QStringLiteral("所属设备登录已变化，请重新选择会话"), true);
        }
        return;
    }
    const bool wasOnline = runtime_->session["online"].toBool();
    const auto previousTurn = runtime_->session["turnId"].toString();
    const auto nextTurn = remote["turnId"].toString();
    auto current = remote;
    // A lost connection conveys no terminal state. A fresh catalog on
    // reconnect may resume the very same turn.
    if (!remote["online"].toBool()) {
        runtime_->awaitingResponse = false;
    } else if (remote["busy"].toBool() && runtime_->finishedTurns.contains(nextTurn)) {
        current["busy"] = runtime_->session["busy"];
        current["turnId"] = previousTurn;
    } else if (remote["busy"].isBool() && !remote["busy"].toBool()) {
        runtime_->finishTurn(previousTurn);
        runtime_->awaitingResponse = false;
    }
    runtime_->session = current;
    runtime_->owners.insert(sessionKey(current), current);
    refreshToolDetailViews();
    updateControls();
    observeOwnerBusy(current["busy"].toBool());
    updateThinking();
    if (!remote.value(QStringLiteral("online")).toBool()) {
        runtime_->historyTrigger->reset();
        ++runtime_->historyScrollRevision;
        invalidateSessionTasks();
        invalidateToolDetailRequests(false);
        runtime_->historyInFlight = false;
        runtime_->historyTimeout.stop();
        // Clear stale status only on disconnect, preserving later offline draft errors.
        if (wasOnline) showStatus({});
    } else if (!wasOnline) {
        // WebSocket 断线期间的消息可能没收到；重新上线后补最近一页。
        refreshHistory();
        requestSessionModel();
        refreshTaskEntry();
    }
}

void RemoteAgentPanel::refreshHistory() {
    requestHistory({}, kRemoteHistoryPageSize);
}

bool RemoteAgentPanel::eventFilter(QObject* watched, QEvent* event) {
    if (runtime_->view && watched == runtime_->view->viewport() && event->type() == QEvent::Resize)
        for (const auto& binding : runtime_->messageRows)
            if (binding.row)
                binding.row->setAvailableWidth(
                    qMax(1, runtime_->view->viewport()->width() - 2 * ConversationMessageView::timelineHorizontalInset()));
    if (runtime_->view && watched == runtime_->view->viewport() && event->type() == QEvent::Wheel)
        ++runtime_->historyScrollRevision;
    return QWidget::eventFilter(watched, event);
}

void RemoteAgentPanel::requestHistory(const QString& before, int limit) {
    if (!runtime_->history || runtime_->historyInFlight || !runtime_->session.value(QStringLiteral("online")).toBool())
        return;
    runtime_->historyInFlight = true;
    runtime_->historyTimeout.start();
    const quint64 generation = ++runtime_->historyGeneration;
    QJsonObject current = runtime_->session;
    // Coordinator and the embedding adapter return this owner object verbatim.
    // The local marker is never a wire parameter and distinguishes A->B->A.
    current.insert(QStringLiteral("_maichat_history_generation"), QString::number(generation));
    runtime_->historyBefore = before;
    runtime_->historyToolGeneration = generation;
    runtime_->historyLiveTools.clear();
    QPointer<RemoteAgentPanel> guard(this);
    runtime_->history(current, before, limit, [guard, current, generation](const QString& error) {
        if (!guard || generation != guard->runtime_->historyGeneration ||
            sessionKey(current) != sessionKey(guard->runtime_->session) || error.isEmpty() ||
            !guard->runtime_->historyInFlight)
            return;
        guard->runtime_->historyInFlight = false;
        guard->runtime_->historyLiveTools.clear();
        guard->runtime_->historyTimeout.stop();
        if (guard->runtime_->messages.isEmpty()) guard->showStatus(error, true);
    });
}

bool RemoteAgentPanel::persistOutbox() {
    if (!runtime_->storageUsable) return false;
    QJsonObject drafts;
    for (auto it = runtime_->drafts.begin(); it != runtime_->drafts.end(); ++it) {
        QJsonArray files;
        for (const QString& path : runtime_->attachmentDrafts.value(it.key())) files.append(path);
        drafts.insert(
            it.key(),
            QJsonObject{{QStringLiteral("text"), it.value()},
                        {QStringLiteral("files"), files},
                        {QStringLiteral("copied_unknown_request"), runtime_->copiedUnknownRequests.value(it.key())},
                        {QStringLiteral("answer_question"), runtime_->recoveredQuestions.value(it.key())}});
    }
    const QByteArray data =
        QJsonDocument(QJsonObject{{QStringLiteral("outbox"), runtime_->outbox}, {QStringLiteral("drafts"), drafts}})
            .toJson(QJsonDocument::Compact);
    if (data.size() > 4 * 1024 * 1024 || !QDir().mkpath(QFileInfo(runtime_->outboxFile).absolutePath())) return false;
    QSaveFile file(runtime_->outboxFile);
    if (!file.open(QIODevice::WriteOnly)) return false;
    file.setPermissions(QFileDevice::ReadOwner | QFileDevice::WriteOwner);
    return file.write(data) == data.size() && file.commit();
}

bool RemoteAgentPanel::insertComposerMimeData(const QMimeData* mime) {
    if (!mime) return false;
    QStringList paths;
    for (const QUrl& url : mime->urls())
        if (url.isLocalFile()) paths.append(url.toLocalFile());
    if (!paths.isEmpty()) {
        addComposerAttachments(paths);
        return true;
    }
    if (!mime->hasImage()) return false;
    if (runtime_->attachments.size() >= 10) {
        showStatus(QStringLiteral("每条消息最多添加 10 项附件"), true);
        return true;
    }
    const QImage image = qvariant_cast<QImage>(mime->imageData());
    if (image.isNull()) {
        showStatus(QStringLiteral("无法读取粘贴的图片"), true);
        return true;
    }
    // 原始剪贴板像素没有文件路径，保存为普通上传输入；不能在发送/关闭面板时删除，
    // 因为离线草稿和未知回执重试仍持有它。与 outbox 同目录保留，随原附件路径持久化。
    const QString directory =
        QDir(QFileInfo(runtime_->outboxFile).absolutePath()).filePath(QStringLiteral("remote-composer-images"));
    const QString path =
        QDir(directory).filePath(QUuid::createUuid().toString(QUuid::WithoutBraces) + QStringLiteral(".png"));
    QSaveFile file(path);
    if (!QDir().mkpath(directory) || !file.open(QIODevice::WriteOnly)) {
        showStatus(QStringLiteral("无法保存粘贴的图片，请重试"), true);
        return true;
    }
    file.setPermissions(QFileDevice::ReadOwner | QFileDevice::WriteOwner);
    if (!image.save(&file, "PNG") || !file.commit()) {
        showStatus(QStringLiteral("无法保存粘贴的图片，请重试"), true);
        return true;
    }
    MaiCloudDriveMediaInfo media{};
    const bool supported = mai_session_attachment_media_info("clipboard.png", &media);
    if (!supported || quint64(QFileInfo(path).size()) > media.max_size_bytes) {
        QFile::remove(path);  // 只清理本次尚未进入草稿/发送队列的自有文件。
        showStatus(QStringLiteral("粘贴图片大小超过会话附件限制"), true);
        return true;
    }
    addComposerAttachments({path});
    return true;
}

void RemoteAgentPanel::addComposerAttachments(const QStringList& paths) {
    for (const QString& path : paths) {
        const QFileInfo file(path);
        const QByteArray name = file.fileName().toUtf8();
        MaiCloudDriveMediaInfo media{};
        if (!file.isFile() || !mai_session_attachment_media_info(name.constData(), &media) || file.size() < 1 ||
            quint64(file.size()) > media.max_size_bytes) {
            showStatus(QStringLiteral("附件格式或大小无效：%1").arg(file.fileName()), true);
            continue;
        }
        const QString absolute = file.absoluteFilePath();
        if (runtime_->attachments.contains(absolute)) continue;
        if (runtime_->attachments.size() >= 10) {
            showStatus(QStringLiteral("每条消息最多添加 10 项附件"), true);
            break;
        }
        runtime_->attachments.append(absolute);
    }
    // 同一入口复用选择文件、粘贴和拖放的校验、显示及持久草稿，发送仍走既有上传协议。
    const QString key = sessionKey(runtime_->session);
    if (!key.isEmpty()) {
        runtime_->drafts.insert(key, runtime_->editor->toPlainText());
        runtime_->attachmentDrafts.insert(key, runtime_->attachments);
        if (!persistOutbox()) showStatus(QStringLiteral("附件草稿无法保存，请保留原图后重试"), true);
    }
    refreshAttachments();
    updateControls();
}

void RemoteAgentPanel::refreshAttachments() {
    auto* strip = runtime_->attachmentStrip;
    strip->clearItems();
    const auto owner = sessionKey(runtime_->session);
    for (const auto& path : std::as_const(runtime_->attachments)) {
        const auto name = QFileInfo(path).fileName();
        MaiCloudDriveMediaInfo media{};
        const bool image = mai_session_attachment_media_info(name.toUtf8().constData(), &media) &&
                           QByteArray(media.media_type_utf8) == "image";
        strip->addPath(path, image, [this, owner, path] {
            // Drop only the draft reference. A queued upload can still own
            // the same file, and user-selected originals are never deleted.
            if (owner != sessionKey(runtime_->session) || !runtime_->attachments.removeOne(path)) return;
            runtime_->attachmentDrafts.insert(owner, runtime_->attachments);
            if (!persistOutbox()) showStatus(tr("附件草稿无法保存，请重试"), true);
            refreshAttachments();
            updateControls();
        });
    }
    strip->setVisible(!runtime_->attachments.isEmpty());
}

void RemoteAgentPanel::sendAction(const QJsonObject& requested, bool clearDraft, const QJsonObject& question) {
    if (!runtime_->command) return;
    const QJsonObject owner = runtime_->session;
    if (!owner.value(QStringLiteral("online")).toBool()) return;
    QJsonObject action = requested;
    const QString requestId = QUuid::createUuid().toString(QUuid::WithoutBraces);
    action.insert(QStringLiteral("requestId"), requestId);
    if (!clearDraft) {
        runtime_->controlRequests.insert(requestId, sessionKey(owner));
        if (action.value(QStringLiteral("action")) == QStringLiteral("permission"))
            runtime_->permissionCommands.insert(requestId,
                                                action.value(QStringLiteral("id")).toString());
        const auto scope = runtime_->replyScopeRevision;
        if (runtime_->permissionCommands.contains(requestId))
            runtime_->permissionCommandScopes.insert(requestId, scope);
        QPointer<RemoteAgentPanel> guard(this);
        const auto failed = [guard, owner, requestId, scope](const QString& error) {
            if (!guard || error.isEmpty() || !guard->runtime_->controlRequests.contains(requestId)) return;
            guard->runtime_->controlRequests.remove(requestId);
            const auto permission = guard->runtime_->permissionCommands.take(requestId);
            guard->runtime_->permissionCommandScopes.remove(requestId);
            if (sessionKey(owner) == sessionKey(guard->runtime_->session) &&
                guard->runtime_->replyScopeRevision == scope) {
                guard->runtime_->permissionsInFlight.remove(permission);
                if (const auto row = guard->runtime_->permissionRows.value(permission))
                    row->setPermissionState(ConversationMessageView::ApprovalState::Available);
                guard->showStatus(error, true);
            }
        };
        // Transport acceptance does not settle the operation. Release only
        // this request's spinner if no matching host result ever arrives.
        if (owner["maiim_controls"].toInt() == 1)
            QTimer::singleShot(30000, this, [failed] { failed(tr("操作尚未确认，请先核对原会话")); });
        runtime_->command(owner, action, failed);
        return;
    }
    if (runtime_->outbox.size() >= 128) {
        showStatus(QStringLiteral("\u5f85\u53d1\u6d88\u606f\u8fc7\u591a\uff0c\u8bf7\u5148\u53d6\u56de\u672a\u786e\u8ba4"
                                  "\u7684\u8349\u7a3f"),
                   true);
        return;
    }
    const QString key = sessionKey(owner);
    const bool isAnswer = action.value(QStringLiteral("action")) == QStringLiteral("answer");
    const QJsonArray old = runtime_->outbox;
    const QString oldDraft = runtime_->drafts.value(key);
    const QStringList oldFiles = runtime_->attachmentDrafts.value(key);
    const QJsonObject recoveredQuestion = runtime_->recoveredQuestions.value(key);
    QJsonObject entry{{QStringLiteral("owner"), owner},
                      {QStringLiteral("action"), action},
                      {QStringLiteral("requestId"), requestId},
                      {QStringLiteral("draft"), runtime_->editor->toPlainText()},
                      {QStringLiteral("created"), double(QDateTime::currentMSecsSinceEpoch())},
                      {QStringLiteral("state"), QStringLiteral("queued")}};
    // This local display hint never enters the action sent to the owner.
    // Failure restores the actual creation time, independent of retry time.
    if (!isAnswer && runtime_->latestDisplayTime > entry["created"].toDouble())
        entry.insert("localDisplayFloor", runtime_->latestDisplayTime);
    if (isAnswer) entry.insert(QStringLiteral("question"), question);
    if (!isAnswer && !runtime_->quoteMessageId.isEmpty()) {
        entry.insert(QStringLiteral("replyPreview"), runtime_->quotePreview);
        entry.insert(QStringLiteral("draftQuoteId"), runtime_->quoteMessageId);
    }
    runtime_->outbox.append(entry);
    runtime_->drafts.insert(key, {});
    if (isAnswer) runtime_->recoveredQuestions.remove(key);
    runtime_->attachmentDrafts.insert(key, isAnswer ? runtime_->attachments : QStringList{});
    // Durable capture precedes clearing any live draft. A storage error leaves
    // the editor and attachments intact and sends nothing.
    if (!persistOutbox()) {
        runtime_->outbox = old;
        runtime_->drafts.insert(key, oldDraft);
        runtime_->attachmentDrafts.insert(key, oldFiles);
        if (!recoveredQuestion.isEmpty()) runtime_->recoveredQuestions.insert(key, recoveredQuestion);
        showStatus(
            QStringLiteral("\u65e0\u6cd5\u4fdd\u5b58\u5f85\u53d1\u6d88\u606f\uff0c\u8349\u7a3f\u5df2\u4fdd\u7559"),
            true);
        return;
    }
    if (isAnswer) runtime_->reserveQuestion(key + QLatin1Char('|') + action.value(QStringLiteral("id")).toString());
    // A new durable send supersedes an old notice immediately. A later
    // transport callback must not clear errors from the next operation.
    if (!runtime_->status->text().isEmpty()) showStatus({});
    runtime_->editor->clear();
    if (!isAnswer) clearReply();
    if (!isAnswer) runtime_->attachments.clear();
    refreshAttachments();
    // A new prompt cannot change existing groups. Mount just its local rows
    // before dispatch. An answer instead belongs inside its original question.
    ++runtime_->historyScrollRevision;
    renderMessages(isAnswer ? QString() : requestId);
    runtime_->view->scrollToBottom();
    dispatchQueued();
    updateControls();
}

void RemoteAgentPanel::dispatchQueued(const QString& requestedOwner) {
    if (!runtime_->command) return;
    const QString ownerKey = requestedOwner.isEmpty() ? sessionKey(runtime_->session) : requestedOwner;
    const bool visible = ownerKey == sessionKey(runtime_->session);
    for (int i = 0; i < runtime_->outbox.size(); ++i) {
        QJsonObject entry = runtime_->outbox[i].toObject();
        if (sessionKey(entry.value(QStringLiteral("owner")).toObject()) != ownerKey) continue;
        const QString state = entry.value(QStringLiteral("state")).toString();
        if (state == QStringLiteral("sending")) return;  // Finish this file upload/relay call, not its model task.
        if (state != QStringLiteral("queued")) continue;
        const QJsonObject current = runtime_->owners.value(ownerKey);
        if (!current.value(QStringLiteral("online")).toBool()) return;
        // A replacement room can reuse both the session ID and login.
        // Never retarget a saved draft or retry to the new incarnation.
        const auto epoch = entry["owner"].toObject()["session_epoch"].toString();
        if (!epoch.isEmpty() && current["session_epoch"] != epoch) {
            entry.insert("state", "held");
            runtime_->outbox[i] = entry;
            persistOutbox();
            if (visible) {
                showStatus(tr("原会话已更换，待发草稿已保留"), true);
                updateControls();
            }
            return;
        }
        const QJsonObject action = entry.value(QStringLiteral("action")).toObject();
        const bool isAnswer = action.value(QStringLiteral("action")) == QStringLiteral("answer");
        const QString turn = action.value(QStringLiteral("turnId")).toString();
        if (action.value(QStringLiteral("action")) == QStringLiteral("steer") && turn.isEmpty()) return;
        if (action.value(QStringLiteral("action")) == QStringLiteral("steer") &&
            (turn.isEmpty() || turn != current.value(QStringLiteral("turnId")).toString())) {
            entry.insert(QStringLiteral("state"), QStringLiteral("held"));
            runtime_->outbox[i] = entry;
            persistOutbox();
            if (visible) {
                showStatus(QStringLiteral("原任务已变化，待发草稿已保留"), true);
                updateControls();
            }
            return;
        }
        const int attempt = entry.value(QStringLiteral("attempt")).toInt() + 1;
        entry.insert(QStringLiteral("attempt"), attempt);
        entry.insert(QStringLiteral("state"), QStringLiteral("sending"));
        runtime_->outbox[i] = entry;
        if (!persistOutbox()) {
            entry.insert(QStringLiteral("state"), QStringLiteral("queued"));
            runtime_->outbox[i] = entry;
            if (visible) showStatus(QStringLiteral("无法保存发送状态，草稿已保留"), true);
            return;
        }
        const QString requestId = entry.value(QStringLiteral("requestId")).toString();
        if (visible) {
            runtime_->pendingCommand = true;
            runtime_->commandSentAt = QDateTime::currentMSecsSinceEpoch();
        }
        QPointer<RemoteAgentPanel> guard(this);
        runtime_->command(current, action, [guard, requestId, current](const QString& error) {
            if (!guard) return;
            if (!error.isEmpty()) {
                guard->finishQueued(requestId, {{QStringLiteral("error"), error}}, true);
                return;
            }
            // A relay ACK releases this owner's sending lane immediately. The
            // business receipt remains independent and may arrive out of order.
            for (int i = 0; i < guard->runtime_->outbox.size(); ++i) {
                QJsonObject entry = guard->runtime_->outbox[i].toObject();
                if (entry.value(QStringLiteral("requestId")) != requestId ||
                    entry.value(QStringLiteral("state")) != QStringLiteral("sending"))
                    continue;
                entry.insert(QStringLiteral("state"), QStringLiteral("forwarded"));
                guard->runtime_->outbox[i] = entry;
                guard->persistOutbox();
                break;
            }
            // Forwarding is silent. In particular a late ACK must not
            // overwrite a newer error or change the height of the composer.
            if (sessionKey(current) == sessionKey(guard->runtime_->session))
                guard->updateControls();
            guard->dispatchQueued(sessionKey(current));
        });
        const int timeout =
            action.value(QStringLiteral("local_files")).toArray().isEmpty() ? 30000 : 2 * 60 * 60 * 1000;
        QTimer::singleShot(timeout, this, [guard, requestId, attempt] {
            if (!guard) return;
            bool sameAttempt = false;
            for (const QJsonValue& value : guard->runtime_->outbox) {
                const QJsonObject entry = value.toObject();
                sameAttempt |= entry.value(QStringLiteral("requestId")) == requestId &&
                               entry.value(QStringLiteral("attempt")).toInt() == attempt;
            }
            if (sameAttempt)
                guard->finishQueued(
                    requestId,
                    {{QStringLiteral("error"),
                      QStringLiteral(
                          "\u6267\u884c\u72b6\u6001\u672a\u786e\u8ba4\uff0c\u8bf7\u5148\u67e5\u770b\u6240\u5c5e\u8bbe"
                          "\u5907\u4f1a\u8bdd\uff1b\u5f85\u53d1\u8349\u7a3f\u5df2\u4fdd\u7559")}},
                    true);
        });
        return;
    }
}

void RemoteAgentPanel::finishQueued(const QString& requestId, const QJsonObject& result, bool unknown) {
    for (int i = 0; i < runtime_->outbox.size(); ++i) {
        QJsonObject entry = runtime_->outbox[i].toObject();
        if (entry.value(QStringLiteral("requestId")) != requestId) continue;
        if (unknown && entry.value(QStringLiteral("state")) != QStringLiteral("sending") &&
            entry.value(QStringLiteral("state")) != QStringLiteral("forwarded"))
            return;
        const QString key = sessionKey(entry.value(QStringLiteral("owner")).toObject());
        const bool visible = key == sessionKey(runtime_->session);
        unknown |= result.value(QStringLiteral("unknown")).toBool() ||
                   result.value(QStringLiteral("delivery_unknown")).toBool();
        if (!result.value(QStringLiteral("ok")).isBool()) unknown = true;
        const QJsonObject sent = entry.value(QStringLiteral("action")).toObject();
        const bool isAnswer = sent.value(QStringLiteral("action")) == QStringLiteral("answer");
        if (!unknown && result.value(QStringLiteral("ok")).toBool() &&
            (isAnswer ? result.value(QStringLiteral("question_id")) != sent.value(QStringLiteral("id"))
                      : result.value(QStringLiteral("user_message_id")).toString().isEmpty()))
            unknown = true;
        const bool accepted = !unknown && result.value(QStringLiteral("ok")).toBool();
        const QString optimisticId = QStringLiteral("msg_z_pending_%1").arg(requestId);
        if (accepted) {
            const QString acceptedTurn =
                isAnswer ? entry.value(QStringLiteral("owner")).toObject().value(QStringLiteral("turnId")).toString()
                         : result.value(QStringLiteral("turnId")).toString();
            for (int j = i + 1; j < runtime_->outbox.size(); ++j) {
                QJsonObject tail = runtime_->outbox[j].toObject();
                QJsonObject action = tail.value(QStringLiteral("action")).toObject();
                if (sessionKey(tail.value(QStringLiteral("owner")).toObject()) == key &&
                    action.value(QStringLiteral("afterRequest")) == requestId) {
                    action.remove(QStringLiteral("afterRequest"));
                    action.insert(QStringLiteral("turnId"), acceptedTurn);
                    tail.insert(QStringLiteral("action"), action);
                    if (acceptedTurn.isEmpty()) tail.insert(QStringLiteral("state"), QStringLiteral("held"));
                    runtime_->outbox[j] = tail;
                }
            }
            const bool alreadyFinished = runtime_->finishedTurns.contains(acceptedTurn);
            if (!alreadyFinished && !acceptedTurn.isEmpty() &&
                entry.value(QStringLiteral("action")).toObject().value(QStringLiteral("action")) ==
                    QStringLiteral("prompt") &&
                runtime_->owners.value(key).value(QStringLiteral("turnId")).toString().isEmpty()) {
                QJsonObject owner = runtime_->owners.value(key);
                owner.insert(QStringLiteral("turnId"), acceptedTurn);
                owner.insert(QStringLiteral("busy"), true);
                runtime_->owners.insert(key, owner);
                if (visible) runtime_->session = owner;
            }
            if (isAnswer) {
                const QString answerKey = key + QLatin1Char('|') + sent.value(QStringLiteral("id")).toString();
                runtime_->acceptAnswerEcho(answerKey, entry);
                runtime_->reserveQuestion(answerKey);
                if (visible) {
                    QJsonArray pending;
                    for (const QJsonValue& question : runtime_->questions)
                        if (question.toObject().value(QStringLiteral("id")) != sent.value(QStringLiteral("id")))
                            pending.append(question);
                    runtime_->questions = pending;
                }
            }
            runtime_->outbox.removeAt(i);
            if (visible) {
                const QString canonical = result.value(QStringLiteral("user_message_id")).toString();
                QJsonObject message = runtime_->messages.value(optimisticId);
                if (!isAnswer && !canonical.isEmpty()) {
                    const auto local = runtime_->localImages.take(optimisticId);
                    // A receipt may give us the final ID before its owner row.
                    // Keep its position until the authoritative timestamp arrives.
                    const auto index = runtime_->localTail.indexOf(optimisticId);
                    if (index >= 0 && !runtime_->messages.contains(canonical))
                        runtime_->localTail[index] = canonical;
                    removeOptimisticMessage(optimisticId);
                    if (!runtime_->messages.contains(canonical)) {
                        if (!local.isEmpty()) runtime_->localImages.insert(canonical, local);
                        message.insert(QStringLiteral("id"), canonical);
                        runtime_->messages.insert(canonical, message);
                    }
                }
                // A receipt proves admission only. Do not resurrect an already
                // completed turn or wait on top of another active turn.
                runtime_->awaitingResponse = !alreadyFinished && runtime_->session["online"].toBool() &&
                    !runtime_->session["busy"].toBool();
                renderMessages();
            }
        } else {
            entry.insert(QStringLiteral("state"), unknown ? QStringLiteral("unknown") : QStringLiteral("rejected"));
            runtime_->outbox[i] = entry;
            // A failed head freezes its owner's tail. Stop/finishing or uncertain
            // delivery must never turn a supplement into a later new task.
            for (int j = i + 1; j < runtime_->outbox.size(); ++j) {
                QJsonObject tail = runtime_->outbox[j].toObject();
                if (sessionKey(tail.value(QStringLiteral("owner")).toObject()) == key &&
                    tail.value(QStringLiteral("action")).toObject().value(QStringLiteral("action")) ==
                        QStringLiteral("steer") &&
                    tail.value(QStringLiteral("state")) == QStringLiteral("queued")) {
                    tail.insert(QStringLiteral("state"), QStringLiteral("held"));
                    runtime_->outbox[j] = tail;
                }
            }
            if (visible && runtime_->localImages.contains(optimisticId)) {
                // Preserve the original image and its retry identity. Never
                // replace a newer draft when the upload completes late.
                renderMessages();
            } else if (visible) {
                removeOptimisticMessage(optimisticId);
                showStatus(result.value(QStringLiteral("error"))
                               .toString(unknown ? QStringLiteral("接收结果未确认，原请求和草稿已保留")
                                                 : QStringLiteral("所属设备未受理，草稿已保留")),
                           true);
            }
        }
        persistOutbox();
        if (visible) {
            runtime_->pendingCommand = false;
            if (!isAnswer && !accepted && !unknown && !runtime_->localImages.contains(optimisticId) &&
                runtime_->editor->toPlainText().isEmpty() &&
                runtime_->attachments.isEmpty())
                recoverQueuedDraft();
            updateThinking();
            updateControls();
        }
        dispatchQueued(key);
        return;
    }
}

void RemoteAgentPanel::recoverQueuedDraft(const QString& targetRequest) {
    if (!runtime_->editor->toPlainText().isEmpty() || !runtime_->attachments.isEmpty()) {
        showStatus(QStringLiteral("\u8bf7\u5148\u4fdd\u5b58\u6216\u53d1\u9001\u5f53\u524d\u8349\u7a3f\uff0c\u518d\u53d6"
                                  "\u56de\u5f85\u53d1\u7a3f"),
                   true);
        return;
    }
    const QString key = sessionKey(runtime_->session);
    for (int i = 0; i < runtime_->outbox.size(); ++i) {
        const QJsonObject entry = runtime_->outbox[i].toObject();
        if (!targetRequest.isEmpty() && entry["requestId"].toString() != targetRequest) continue;
        if (sessionKey(entry.value(QStringLiteral("owner")).toObject()) != key) continue;
        if (entry.value(QStringLiteral("state")) == QStringLiteral("sending") ||
            entry.value(QStringLiteral("state")) == QStringLiteral("forwarded") ||
            entry.value(QStringLiteral("state")) == QStringLiteral("queued"))
            continue;
        if (entry.value(QStringLiteral("state")) == QStringLiteral("unknown") &&
            entry.value(QStringLiteral("action")).toObject().value(QStringLiteral("action")) ==
                QStringLiteral("prompt")) {
            sendPrompt({}, entry.value(QStringLiteral("requestId")).toString());
            return;
        }
        const QJsonArray before = runtime_->outbox;
        const QJsonObject previousQuestion = runtime_->recoveredQuestions.value(key);
        const QJsonObject question = entry.value(QStringLiteral("question")).toObject();
        if (!question.isEmpty()) runtime_->recoveredQuestions.insert(key, question);
        runtime_->drafts.insert(key, entry.value(QStringLiteral("draft")).toString());
        QStringList paths;
        const auto files = entry.contains("draftFiles") ? entry["draftFiles"].toArray()
                                                        : entry["action"].toObject()["local_files"].toArray();
        for (const QJsonValue& path : files)
            paths.append(path.toString());
        runtime_->attachmentDrafts.insert(key, paths);
        // Unknown delivery retains its original request and blocks this owner's
        // FIFO even after copying text. A copied draft is not proof of rejection
        // and must not permit a new-ID retry of a possibly accepted operation.
        const bool unknown = entry.value(QStringLiteral("state")) == QStringLiteral("unknown");
        if (unknown) runtime_->copiedUnknownRequests.insert(key, entry.value(QStringLiteral("requestId")).toString());
        if (!unknown) runtime_->outbox.removeAt(i);
        if (!persistOutbox()) {
            runtime_->outbox = before;
            if (previousQuestion.isEmpty())
                runtime_->recoveredQuestions.remove(key);
            else
                runtime_->recoveredQuestions.insert(key, previousQuestion);
            return;
        }
        runtime_->editor->setPlainText(runtime_->drafts.value(key));
        clearReply();
        const QString quoted = entry["draftQuoteId"].toString(entry["action"].toObject()["quoteMessageId"].toString());
        if (question.isEmpty() && !quoted.isEmpty())
            beginReply(quoted, entry.value(QStringLiteral("replyPreview")).toString(QStringLiteral("消息")));
        runtime_->attachments = paths;
        refreshAttachments();
        if (unknown)
            showStatus(QStringLiteral("发送结果未确认，请先核对所属设备；原请求仍已保留。"), true);
        else if (!question.isEmpty())
            showStatus(QStringLiteral("已取回回答；重发仍回答原问题。若问题已结束，请先清空文字再写新消息。"));
        removeOptimisticMessage(
            QStringLiteral("msg_z_pending_%1").arg(entry.value(QStringLiteral("requestId")).toString()));
        renderMessages();
        updateControls();
        return;
    }
}

void RemoteAgentPanel::removeOptimisticMessage(const QString& id) {
    if (id.isEmpty()) return;
    runtime_->localImages.remove(id);
    runtime_->optimisticMessages.remove(id);
    runtime_->localTail.removeAll(id);
    runtime_->messages.remove(id);
    runtime_->rendered.remove(id);
    if (const auto row = runtime_->messageRows.take(id).row) row->hide();
    runtime_->view->removeItem(id);
}

void RemoteAgentPanel::sendOrStop() {
    const QString text = runtime_->editor->toPlainText().trimmed();
    if ((text.isEmpty() && runtime_->attachments.isEmpty()) || text.toUtf8().size() > 16 * 1024) return;
    const QJsonObject recovered = runtime_->recoveredQuestions.value(sessionKey(runtime_->session));
    if (!recovered.isEmpty()) {
        if (text.isEmpty()) {
            showStatus(QStringLiteral("原回答仅发送文字，附件已保留"));
            return;
        }
        sendAction({{QStringLiteral("action"), QStringLiteral("answer")},
                    {QStringLiteral("id"), recovered.value(QStringLiteral("id"))},
                    {QStringLiteral("text"), text}},
                   true, recovered);
        return;
    }
    QVector<QJsonObject> questions;
    const QString ownerKey = sessionKey(runtime_->session);
    for (const QJsonValue& value : runtime_->questions) {
        const QJsonObject question = value.toObject();
        const QString id = question.value(QStringLiteral("id")).toString();
        bool reserved = id.isEmpty() || runtime_->reservedQuestions.contains(ownerKey + QLatin1Char('|') + id);
        for (const QJsonValue& queued : runtime_->outbox) {
            const QJsonObject entry = queued.toObject();
            const QJsonObject action = entry.value(QStringLiteral("action")).toObject();
            reserved |= sessionKey(entry.value(QStringLiteral("owner")).toObject()) == ownerKey &&
                        action.value(QStringLiteral("action")) == QStringLiteral("answer") &&
                        action.value(QStringLiteral("id")) == id;
        }
        if (!reserved) questions.append(question);
    }
    std::sort(questions.begin(), questions.end(), [](const QJsonObject& left, const QJsonObject& right) {
        const double a = left.value(QStringLiteral("asked")).toDouble();
        const double b = right.value(QStringLiteral("asked")).toDouble();
        return a == b ? left.value(QStringLiteral("id")).toString() < right.value(QStringLiteral("id")).toString()
                      : a < b;
    });
    if (!questions.isEmpty()) {
        if (text.isEmpty()) {
            showStatus(QStringLiteral("请输入回答文字，附件仍保留在输入栏"));
            return;
        }
        const QJsonObject question = questions.first();
        // Only the captured question is answered. Media stays in the ordinary
        // composer, and cancellation cannot turn this answer into a new prompt.
        sendAction({{QStringLiteral("action"), QStringLiteral("answer")},
                    {QStringLiteral("id"), question.value(QStringLiteral("id"))},
                    {QStringLiteral("text"), text}},
                   true, question);
        return;
    }
    if (runtime_->quoteMessageId.isEmpty() && runtime_->commands->consume(text)) return;
    QJsonArray files;
    for (const QString& path : runtime_->attachments) files.append(path);
    QJsonObject prompt{{QStringLiteral("action"), QStringLiteral("prompt")},
                       {QStringLiteral("text"), text}, {QStringLiteral("local_files"), files}};
    if (!runtime_->quoteMessageId.isEmpty()) {
        // Shared connector hosts reject quoteMessageId. Send the visible
        // excerpt as ordinary input, keeping the original draft recoverable.
        if (runtime_->session["id"].toString().startsWith("hcx_"))
            prompt["text"] = ComposerQuote::compose(text, runtime_->quotePreview);
        else
            prompt.insert(QStringLiteral("quoteMessageId"), runtime_->quoteMessageId);
    }
    sendAction(prompt, true);
}

void RemoteAgentPanel::rememberPreparedPrompt(const QString& requestId, const QJsonObject& payload) {
    if (payload.value(QStringLiteral("requestId")).toString() != requestId) return;
    for (int i = 0; i < runtime_->outbox.size(); ++i) {
        QJsonObject entry = runtime_->outbox[i].toObject();
        if (entry.value(QStringLiteral("requestId")) != requestId) continue;
        // Only replace wire data after a successful upload. Never send the
        // local preview paths again alongside the authenticated references.
        const auto local = entry["action"].toObject()["local_files"].toArray();
        if (!local.isEmpty()) entry.insert("draftFiles", local);
        entry.insert(QStringLiteral("action"), payload);
        runtime_->outbox[i] = entry;
        persistOutbox();  // Retain uploaded references for a same-identity retry.
        if (sessionKey(entry["owner"].toObject()) == sessionKey(runtime_->session)) renderMessages();
        return;
    }
}

void RemoteAgentPanel::sendPrompt(const QJsonObject&, const QString& retryId) {
    for (int i = 0; i < runtime_->outbox.size(); ++i) {
        QJsonObject entry = runtime_->outbox[i].toObject();
        const QString state = entry.value(QStringLiteral("state")).toString();
        if (entry.value(QStringLiteral("requestId")) != retryId ||
            sessionKey(entry.value(QStringLiteral("owner")).toObject()) != sessionKey(runtime_->session) ||
            entry.value(QStringLiteral("action")).toObject().value(QStringLiteral("action")) !=
                QStringLiteral("prompt") ||
            (state != QStringLiteral("unknown") && state != QStringLiteral("rejected") &&
             state != QStringLiteral("held")))
            continue;
        entry.insert(QStringLiteral("state"), QStringLiteral("queued"));
        runtime_->outbox[i] = entry;
        if (!persistOutbox()) return;
        if (!runtime_->status->text().isEmpty()) showStatus({});
        dispatchQueued();
        renderMessages();
        updateControls();
        return;
    }
}

void RemoteAgentPanel::receivePayload(const QJsonObject& remote, const QString& kind, const QJsonObject& payload) {
    if (kind == "event" && remote["id"].toString().startsWith("hcx_") &&
        payload["type"] == "connector_history_cleared") {
        if (sessionKey(remote) == sessionKey(runtime_->session)) bindSession(remote, true);
        return;
    }
    if (kind == QStringLiteral("event") &&
        payload.value(QStringLiteral("type")).toString() == QStringLiteral("command_result")) {
        const auto command = payload["command_id"].toString();
        const auto found = runtime_->connectorReplies.constFind(command);
        if (found != runtime_->connectorReplies.cend()) {
            if (found->owner != sessionKey(remote) || payload["request_id"] != command) return;
            const auto pending = runtime_->connectorReplies.take(command);
            const auto result = payload["result"].toObject();
            if (result["cleared"].toBool() && pending.owner == sessionKey(runtime_->session))
                bindSession(remote, true);
            pending.reply(result);
            return;
        }
        if (receiveSessionTaskResult(remote, payload)) return;
        if (receiveToolDetailResult(remote, payload)) return;
        if (receiveSessionModelResult(remote, payload)) return;
        QString id = payload.value(QStringLiteral("request_id")).toString();
        if (id.isEmpty()) id = payload.value(QStringLiteral("command_id")).toString();
        if (runtime_->controlRequests.value(id) == sessionKey(remote)) {
            runtime_->controlRequests.remove(id);
            const auto permission = runtime_->permissionCommands.take(id);
            const auto scope = runtime_->permissionCommandScopes.take(id);
            const auto result = payload.value(QStringLiteral("result")).toObject();
            if (result["action"] == "stop" && !result["ok"].toBool() &&
                sessionKey(remote) == sessionKey(runtime_->session))
                showStatus(tr("原任务已变化或停止未确认，请核对当前会话"), true);
            if (!permission.isEmpty() && scope == runtime_->replyScopeRevision) {
                if (!result.value(QStringLiteral("ok")).toBool()) {
                    runtime_->permissionsInFlight.remove(permission);
                    if (const auto row = runtime_->permissionRows.value(permission))
                        row->setPermissionState(ConversationMessageView::ApprovalState::Available);
                    showStatus(
                        result.value(QStringLiteral("error"))
                            .toString(QStringLiteral("所属设备未接受此决定，请确认后重试。")),
                        true);
                } else if (const auto row = runtime_->permissionRows.value(permission))
                    row->setPermissionState(ConversationMessageView::ApprovalState::Sent);
            }
            return;
        }
        if (id.isEmpty()) return;
        for (const QJsonValue& value : runtime_->outbox) {
            const QJsonObject entry = value.toObject();
            if (entry.value(QStringLiteral("requestId")) == id &&
                sessionKey(entry.value(QStringLiteral("owner")).toObject()) == sessionKey(remote)) {
                finishQueued(id, payload.value(QStringLiteral("result")).toObject());
                return;
            }
        }
        return;
    }
    if (sessionKey(remote) != sessionKey(runtime_->session)) return;
    if (kind == QStringLiteral("history_page") && runtime_->history &&
        (!runtime_->historyInFlight ||
         remote.value(QStringLiteral("_maichat_history_generation")).toString() !=
             QString::number(runtime_->historyGeneration))) return;
    QString historyAnchor;
    qreal historyOffset = 0;
    const bool prependHistory = kind == QStringLiteral("history_page") && !runtime_->historyBefore.isEmpty();
    const quint64 scrollRevision = runtime_->historyScrollRevision;
    if (prependHistory) {
        auto* bar = runtime_->view->verticalScrollBar();
        qreal firstTop = std::numeric_limits<qreal>::max();
        for (auto it = runtime_->rendered.cbegin(); it != runtime_->rendered.cend(); ++it) {
            if (!runtime_->view->contains(it.key())) continue;
            const QRectF frame = runtime_->view->itemRect(it.key());
            if (frame.bottom() > bar->value() && frame.top() < firstTop) {
                historyAnchor = it.key();
                firstTop = frame.top();
                historyOffset = frame.top() - bar->value();
            }
        }
    }
    const auto protectedTools = kind == QStringLiteral("history_page") && runtime_->historyInFlight &&
                                        runtime_->historyToolGeneration == runtime_->historyGeneration
                                    ? runtime_->historyLiveTools
                                    : QHash<QString, Runtime::HistoryLiveTool>{};
    if (kind == QStringLiteral("history_page")) {
        runtime_->historyInFlight = false;
        runtime_->historyLiveTools.clear();
        runtime_->historyTimeout.stop();
    }
    if (!payload.value(QStringLiteral("ok")).toBool()) {
        if (kind == QStringLiteral("history_page"))
            showStatus(payload.value(QStringLiteral("error")).toString(QStringLiteral("所属设备无法读取这段会话")),
                       true);
        return;
    }
    // Existing room-history services omit new owner metadata. Such a page
    // cannot erase an authoritative get_session reply that arrived first.
    // Selection, scope changes and an owner reply without usage clear it.
    if (payload.contains(QStringLiteral("contextUsage")))
        updateContextUsage(payload);
    const QJsonArray received = payload.value(QStringLiteral("messages")).toArray();
    // A cursor reset invalidates only the remote projection. Optimistic
    // messages still belong to the durable outbox.
    if (payload["mode"] == "reset") {
        runtime_->historyMessageIds.clear();
        runtime_->oldest = received.isEmpty() ? QString() : received.last().toObject()["id"].toString();
        runtime_->hasEarlierHistory = !payload["next_before"].toString().isEmpty();
        for (const auto& key : runtime_->messages.keys())
            if (!key.startsWith("msg_z_pending_")) runtime_->messages.remove(key);
    }
    for (const auto& key : payload["deleted"].toArray()) runtime_->messages.remove(key.toString());
    // A live publication carries the owner state at commit. Do not let
    // history pagination, or a delayed final row from an earlier turn,
    // cancel a newer task. Empty state-only publications also end a turn.
    const auto busy = payload["busy"];
    const auto currentTurn = runtime_->session["turnId"].toString();
    const auto reportedTurn = payload["turnId"].toString();
    bool ownerFinished = false;
    if (kind == "event" && busy.isBool() && runtime_->session["online"].toBool()) {
        bool matches = received.isEmpty() || currentTurn.isEmpty();
        bool hasTurn = false;
        for (const auto& value : received) {
            const auto row = value.toObject();
            const auto turn = row["turnId"].toString();
            if (turn.isEmpty()) continue;
            hasTurn = true;
            matches |= currentTurn == turn;
            if (!busy.toBool() && !row["active"].toBool()) runtime_->finishTurn(turn);
        }
        if ((!busy.toBool() && (matches || !hasTurn)) ||
            (busy.toBool() && !runtime_->finishedTurns.contains(reportedTurn) &&
             (currentTurn.isEmpty() || currentTurn == reportedTurn))) {
            ownerFinished = !busy.toBool() && runtime_->contextOwnerBusy;
            if (!busy.toBool()) runtime_->finishTurn(currentTurn);
            runtime_->awaitingResponse = false;
            runtime_->contextOwnerBusy = busy.toBool();
            const bool changed = runtime_->session["busy"] != busy;
            runtime_->session["busy"] = busy;
            runtime_->session["turnId"] = busy.toBool() ? reportedTurn : QString();
            runtime_->owners.insert(sessionKey(runtime_->session), runtime_->session);
            if (changed) updateControls();
        }
    }
    bool completedToolBatch = false;
    if (payload.contains(QStringLiteral("questions")))
        runtime_->questions = payload.value(QStringLiteral("questions")).toArray();
    // Pending model questions retain their existing Answer path. Do not leave
    // an ordinary-reply label on an answer which cannot carry a quote binding.
    if (!runtime_->questions.isEmpty()) clearReply();
    if (payload.contains(QStringLiteral("questionMessages"))) {
        runtime_->questionMessages.clear();
        for (const QJsonValue& value : payload.value(QStringLiteral("questionMessages")).toArray()) {
            const QJsonObject message = value.toObject();
            const QString id = message.value(QStringLiteral("id")).toString();
            if (!id.isEmpty()) runtime_->questionMessages.insert(id, message);
        }
    }
    for (const QJsonValue& value : received) {
        QJsonObject message = value.toObject();
        const QString id = message.value(QStringLiteral("id")).toString();
        const QString sourceId = message.value(QStringLiteral("source_message_id")).toString(id);
        QJsonArray parts = message.value(QStringLiteral("parts")).toArray();
        QSet<QString> presentTools;
        QByteArray completedTools;
        for (int index = 0; index < parts.size(); ++index) {
            const QJsonObject part = parts[index].toObject();
            const QString partId = part.value(QStringLiteral("id")).toString();
            if (part.value(QStringLiteral("kind")) != QStringLiteral("tool") || partId.isEmpty()) continue;
            const auto state = part.value(QStringLiteral("state")).toString();
            if (state == QStringLiteral("completed") || state == QStringLiteral("error") ||
                state == QStringLiteral("canceled") || state == QStringLiteral("declined")) {
                completedTools += QJsonDocument(QJsonArray{partId, part.value(QStringLiteral("callId")), state})
                                      .toJson(QJsonDocument::Compact);
            }
            const QString key = sourceId + QChar(0x1f) + partId;
            presentTools.insert(key);
            if (kind == QStringLiteral("history_page")) {
                if (protectedTools.contains(key)) parts[index] = protectedTools.value(key).part;
            } else if (runtime_->historyInFlight &&
                       runtime_->historyToolGeneration == runtime_->historyGeneration) {
                runtime_->historyLiveTools.insert(key, {sourceId, part});
            }
        }
        // Keep a newly appended live tool when the older snapshot predates its
        // creation. Other text parts and the original history cursor stay intact.
        if (kind == QStringLiteral("history_page"))
            for (auto it = protectedTools.cbegin(); it != protectedTools.cend(); ++it)
                if (it->messageId == sourceId && !presentTools.contains(it.key())) parts.append(it->part);
        message.insert(QStringLiteral("parts"), parts);
        if (!completedTools.isEmpty()) {
            const auto fingerprint = QCryptographicHash::hash(completedTools, QCryptographicHash::Sha256);
            if (runtime_->contextCompletedTools.value(sourceId) != fingerprint) {
                runtime_->contextCompletedTools.insert(sourceId, fingerprint);
                runtime_->contextCompletedToolOrder.removeAll(sourceId);
                runtime_->contextCompletedToolOrder.append(sourceId);
                completedToolBatch |= kind != QStringLiteral("history_page");
                // One fingerprint per message avoids churning individual tool
                // IDs when a long shell loop has hundreds of completed parts.
                while (runtime_->contextCompletedToolOrder.size() > 64)
                    runtime_->contextCompletedTools.remove(runtime_->contextCompletedToolOrder.takeFirst());
            }
        }
        if (!id.isEmpty()) {
            const bool outsideWindow = kind != QStringLiteral("history_page") && !runtime_->messages.contains(id) &&
                                       !runtime_->oldest.isEmpty() && id < runtime_->oldest;
            if (outsideWindow)
                runtime_->retainWindowUpdate(id, message);
            else {
                runtime_->localImages.remove(id);
                runtime_->localTail.removeAll(id);
                runtime_->messages.insert(id, message);
                runtime_->windowUpdates.remove(id);
                runtime_->windowUpdateOrder.removeAll(id);
            }
            if (kind == QStringLiteral("history_page")) runtime_->historyMessageIds.insert(id);
        }
        if (runtime_->awaitingResponse &&
            message.value(QStringLiteral("role")).toString() == QStringLiteral("assistant") &&
            message.value(QStringLiteral("created")).toVariant().toLongLong() >= runtime_->commandSentAt - 1000 &&
            (!message.value(QStringLiteral("active")).toBool() || hasVisibleActivity(message)))
            runtime_->awaitingResponse = false;
    }
    if (!received.isEmpty() && kind == QStringLiteral("history_page")) {
        const QString oldest = received.last().toObject().value(QStringLiteral("id")).toString();
        const bool initial = runtime_->oldest.isEmpty();
        if (initial || oldest < runtime_->oldest) {
            runtime_->oldest = oldest;
        }
        // A live point read can precede the first SQL page. Once its actual
        // cursor is known, keep unknown older owners in the same bounded bypass.
        for (auto it = runtime_->messages.begin(); it != runtime_->messages.end();) {
            if (it.key() < runtime_->oldest && !runtime_->historyMessageIds.contains(it.key())) {
                runtime_->retainWindowUpdate(it.key(), it.value());
                it = runtime_->messages.erase(it);
            } else
                ++it;
        }
    }
    if (kind == QStringLiteral("history_page"))
        runtime_->hasEarlierHistory = payload.contains("next_before") ? !payload["next_before"].toString().isEmpty()
                                                                     : received.size() >= kRemoteHistoryPageSize;
    if (!received.isEmpty()) runtime_->bindingsValidatedRevision = runtime_->replyScopeRevision;
    // Determine whether approval takes precedence before laying out the tail.
    renderRequests(payload);
    renderMessages();
    if (prependHistory && !historyAnchor.isEmpty()) {
        const auto restore = [this, historyAnchor, historyOffset, scrollRevision] {
            if (scrollRevision == runtime_->historyScrollRevision && runtime_->view->contains(historyAnchor))
                runtime_->view->verticalScrollBar()->setValue(
                    qRound(runtime_->view->itemRect(historyAnchor).top() - historyOffset));
        };
        restore();
        const quint64 generation = runtime_->historyGeneration;
        QTimer::singleShot(0, this, [this, restore, generation] {
            if (generation == runtime_->historyGeneration) restore();
        });
    }
    // A whole observed tool batch requests one owner read. Repeated snapshots
    // and text deltas do not request usage, and concurrent batches coalesce.
    if (completedToolBatch || ownerFinished) requestContextRefresh();
    // A history/event receipt cannot acknowledge a model mutation. Preserve a
    // currently displayed model failure only for this exact owner; a newer
    // prompt status goes through showStatus and supersedes that marker.
    const bool modelFailure = runtime_->modelStatusOwner == sessionKey(runtime_->session) &&
                              !runtime_->modelStatus.isEmpty();
    if (!runtime_->pendingCommand && !modelFailure) showStatus({});
}

void RemoteAgentPanel::renderMessages(const QString& appendedRequest) {
    QSet<QString> unconfirmedImages;
    QHash<QString, QString> optimisticByAttachment;
    for (const QJsonValue& value : runtime_->outbox) {
        const QJsonObject entry = value.toObject();
        if (sessionKey(entry.value(QStringLiteral("owner")).toObject()) != sessionKey(runtime_->session)) continue;
        // Answers retain the question transcript echo instead of an ordinary pending row.
        if (entry.value(QStringLiteral("action")).toObject().value(QStringLiteral("action")) ==
            QStringLiteral("answer"))
            continue;
        const QString state = entry.value(QStringLiteral("state")).toString();
        const QString request = entry.value(QStringLiteral("requestId")).toString();
        if (!appendedRequest.isEmpty() && request != appendedRequest) continue;
        const QString optimistic = QStringLiteral("msg_z_pending_%1").arg(request);
        const auto action = entry["action"].toObject();
        const auto files = entry.contains("draftFiles") ? entry["draftFiles"].toArray() : action["local_files"].toArray();
        QStringList images;
        const auto refs = action["attachments"].toArray();
        for (qsizetype index = 0; index < files.size(); ++index) {
            const auto path = files.at(index).toString();
            MaiCloudDriveMediaInfo media{};
            if (!mai_session_attachment_media_info(QFileInfo(path).fileName().toUtf8().constData(), &media)
                || QByteArray(media.media_type_utf8) != "image") continue;
            images.append(path);
            if (refs.size() != files.size()) continue;
            const auto attachment = refs.at(index).toObject()["attachment_id"].toString();
            if (attachment.isEmpty()) continue;
            optimisticByAttachment.insert(attachment, optimistic);
            if (!runtime_->uploadedImages.contains(attachment))
                runtime_->uploadedImages.insert(attachment, new QString(path));
        }
        const bool failed = state == "unknown" || state == "held" || state == "rejected";
        QString content = action["text"].toString();
        if (images.isEmpty()) {
            if (content.isEmpty()) content = tr("已发送会话附件");
            if (failed) content += tr("\n\n发送结果待确认，可取回草稿后重试。");
        } else {
            runtime_->localImages.insert(optimistic, images);
            if (failed) unconfirmedImages.insert(optimistic);
        }
        QJsonArray parts;
        if (!content.isEmpty()) parts.append(QJsonObject{{"kind", "text"}, {"text", content}});
        for (int i = 0; i < images.size(); ++i)
            parts.append(QJsonObject{{"kind", "image"}, {"id", QString::number(i)}});
        QJsonObject message{{"id", optimistic}, {"role", "user"}, {"created", entry["created"]}, {"parts", parts}};
        if (!failed && entry.contains("localDisplayFloor"))
            message.insert("localDisplayFloor", entry["localDisplayFloor"]);
        runtime_->messages.insert(optimistic, message);
        runtime_->optimisticMessages.insert(optimistic);
        if (!runtime_->localTail.contains(optimistic)) runtime_->localTail.append(optimistic);
        if (!appendedRequest.isEmpty()) {
            // A device clock can trail the latest owner event. Append only
            // when this input really belongs after the last displayed part.
            const auto time = qMax(entry["created"].toDouble(), message.value("localDisplayFloor").toDouble());
            if (time < runtime_->latestDisplayTime) return renderMessages();
            runtime_->latestDisplayTime = time;
            renderRows({message}, {}, unconfirmedImages, true);
            return;
        }
    }
    const QString ownerKey = sessionKey(runtime_->session);
    QMap<QString, QJsonObject> displayed = runtime_->messages;
    const double cutoff = runtime_->messages.value(runtime_->oldest).value(QStringLiteral("created")).toDouble();
    for (auto it = runtime_->windowUpdates.cbegin(); it != runtime_->windowUpdates.cend(); ++it) {
        if (displayed.contains(it.key())) continue;
        QJsonObject message = it.value();
        QJsonArray recent;
        for (const QJsonValue& value : message.value(QStringLiteral("parts")).toArray()) {
            const QJsonObject part = value.toObject();
            // New hosts supply part.created. For old ULID snapshots the timeline
            // still orders each retained part; unknown age stays conservative.
            double created = part.value(QStringLiteral("created")).toDouble();
            if (created <= 0) created = coreIdTime(part.value(QStringLiteral("id")).toString());
            if (created <= 0) created = message.value(QStringLiteral("created")).toDouble();
            if (created >= cutoff || !questionPartText(part).isEmpty()) recent.append(value);
        }
        if (recent.isEmpty()) continue;
        message.insert(QStringLiteral("parts"), recent);
        displayed.insert(it.key(), message);
    }
    for (auto it = runtime_->questionMessages.begin(); it != runtime_->questionMessages.end(); ++it) {
        if (displayed.contains(it.key())) continue;
        QJsonObject projection = it.value();
        projection.insert(QStringLiteral("questionProjection"), true);
        displayed.insert(it.key(), projection);
    }
    QSet<QString> knownParts;
    QSet<QString> completedParts;
    for (const QJsonObject& message : displayed) {
        for (const QJsonValue& value : message.value(QStringLiteral("parts")).toArray()) {
            const QJsonObject part = value.toObject();
            if (questionPartText(part).isEmpty()) continue;
            const QString id = part.value(QStringLiteral("id")).toString();
            knownParts.insert(id);
            if (part.value(QStringLiteral("state")) == QStringLiteral("completed") &&
                !part.value(QStringLiteral("output")).toString().isEmpty())
                completedParts.insert(id);
        }
    }
    QHash<QString, QString> answerEchoes;
    const auto includeEcho = [&](const QJsonObject& entry) {
        if (sessionKey(entry.value(QStringLiteral("owner")).toObject()) != ownerKey) return;
        const QJsonObject question = entry.value(QStringLiteral("question")).toObject();
        if (question.value(QStringLiteral("id")).toString().isEmpty()) return;
        const QString part = questionPartId(question);
        if (!completedParts.contains(part))
            answerEchoes.insert(
                part, entry.value(QStringLiteral("action")).toObject().value(QStringLiteral("text")).toString());
        if (!knownParts.contains(part)) {
            const QJsonObject message = questionMessage(question);
            displayed.insert(message.value(QStringLiteral("id")).toString(), message);
            knownParts.insert(part);
        }
    };
    for (auto it = runtime_->acceptedAnswerEchoes.begin(); it != runtime_->acceptedAnswerEchoes.end();) {
        const QJsonObject entry = it.value();
        if (sessionKey(entry.value(QStringLiteral("owner")).toObject()) == ownerKey &&
            completedParts.contains(questionPartId(entry.value(QStringLiteral("question")).toObject()))) {
            it = runtime_->acceptedAnswerEchoes.erase(it);
        } else {
            includeEcho(entry);
            ++it;
        }
    }
    for (const QJsonValue& value : runtime_->outbox) {
        const QJsonObject entry = value.toObject();
        const QString state = entry.value(QStringLiteral("state")).toString();
        if ((state == QStringLiteral("queued") || state == QStringLiteral("sending")) &&
            entry.value(QStringLiteral("action")).toObject().value(QStringLiteral("action")) ==
                QStringLiteral("answer"))
            includeEcho(entry);
    }
    for (const QJsonValue& value : runtime_->questions) {
        const QJsonObject question = value.toObject();
        if (question.value(QStringLiteral("id")).toString().isEmpty() || knownParts.contains(questionPartId(question)))
            continue;
        const QJsonObject message = questionMessage(question);
        displayed.insert(message.value(QStringLiteral("id")).toString(), message);
        knownParts.insert(questionPartId(question));
    }
    // A published message can beat its command receipt. Hide its provisional
    // twin without settling the outbox or changing the retry identity.
    if (!optimisticByAttachment.isEmpty()) {
        QSet<QString> superseded;
        for (const auto& message : std::as_const(displayed)) {
            if (message["role"] != "user") continue;
            for (const auto& value : message["parts"].toArray()) {
                const auto id = value.toObject()["attachment_id"].toString();
                if (optimisticByAttachment.contains(id)) superseded.insert(optimisticByAttachment.value(id));
            }
        }
        for (const auto& key : superseded) displayed.remove(key);
    }
    // Local rows participate in the same time ordering as owner events.
    // Delivery and retry state never move an older item to the bottom.
    const auto ordered = questionDisplayTimeline(displayed, runtime_->localTail, runtime_->latestDisplayTime);
    renderRows(ordered, answerEchoes, unconfirmedImages, false);
}

void RemoteAgentPanel::renderRows(const QList<QJsonObject>& ordered,
                                  const QHash<QString, QString>& answerEchoes,
                                  const QSet<QString>& unconfirmedImages, bool appendOnly) {
    const QString ownerKey = sessionKey(runtime_->session);
    struct Segment {
        QString id;
        QString text;
        MarkdownView::Style style;
        QJsonArray tools;
        QJsonObject image;
        QString sourceMessageId;
        QJsonObject source;
        QStringList partIds;
        QString logicalId;
        bool ordinary = false;
        QString caption;
    };
    QVector<Segment> segments;
    QSet<QString> renderedQuestions;
    for (const QJsonObject& message : ordered) {
        const QString messageId = message.value(QStringLiteral("id")).toString();
        const QString sourceId = message.value(QStringLiteral("source_message_id")).toString(messageId);
        const QJsonArray parts = message.value(QStringLiteral("parts")).toArray();
        const auto sourcePartIds = [](const QJsonArray& values) {
            QStringList ids;
            for (const auto& value : values) {
                const auto id = value.toObject().value(QStringLiteral("id")).toString();
                if (!id.isEmpty()) ids.append(id);
            }
            return ids;
        };
        const bool projection = message.value(QStringLiteral("questionProjection")).toBool();
        const bool ordinaryRole = message.value(QStringLiteral("role")) == QStringLiteral("user") ||
                                  message.value(QStringLiteral("role")) == QStringLiteral("assistant");
        const bool replyable = ordinaryRole && !projection && !message.contains(QStringLiteral("historyDisplay")) &&
                               !runtime_->optimisticMessages.contains(sourceId);
        const auto style = message.value(QStringLiteral("role")) == QStringLiteral("user")
                               ? MarkdownView::Style::Bubble
                               : MarkdownView::Style::Document;
        bool hasQuestion = false;
        for (const QJsonValue& value : parts) hasQuestion |= !questionPartText(value.toObject()).isEmpty();
        bool hasTools = false;
        bool hasImage = false;
        for (const QJsonValue& value : parts)
            hasTools |= value.toObject().value(QStringLiteral("kind")) == QStringLiteral("tool");
        for (const QJsonValue& value : parts)
            hasImage |= QStringList{QStringLiteral("image"), QStringLiteral("video"),
                                    QStringLiteral("audio"), QStringLiteral("file")}
                            .contains(value.toObject().value(QStringLiteral("kind")).toString());
        if (!hasQuestion && !projection && !hasTools && !hasImage) {
            const QString text = messageText(message);
            if (!text.isEmpty())
                segments.append({messageId,
                                 text,
                                 style,
                                 {},
                                 {},
                                 replyable ? sourceId : QString(),
                                 message,
                                 sourcePartIds(parts),
                                 sourceId,
                                 replyable});
            continue;
        }
        // Only group actual outgoing text and images from this one send.
        // messageText() on a whole message would manufacture download links.
        ConversationImageGroup group;
        if (style == MarkdownView::Style::Bubble && hasImage && !projection && !hasTools && !hasQuestion) {
            for (qsizetype i = 0; i < parts.size(); ++i) {
                const auto part = parts.at(i).toObject();
                const auto kind = part["kind"].toString();
                if (kind == "text") group.addText(i, part["text"].toString());
                else if (kind == "image") group.addImage(i);
                else if (kind != "quote") group.exclude();
            }
        }
        QJsonArray ordinary;
        QJsonArray tools;
        int run = 0;
        bool firstOrdinary = true;
        const auto partIdentity = [&](const QJsonObject& part, int index) {
            const QString id = part.value(QStringLiteral("id")).toString();
            return id.isEmpty() ? messageId + QStringLiteral(":part:") + QString::number(index) : id;
        };
        const auto flush = [&] {
            if (ordinary.isEmpty()) return;
            QJsonObject chunk = message;
            chunk.insert(QStringLiteral("parts"), ordinary);
            const QString text = messageText(chunk);
            const QString firstPartId = ordinary.first().toObject().value(QStringLiteral("id")).toString();
            const QString first = firstPartId.isEmpty() ? QString::number(run) : firstPartId;
            if (!text.isEmpty()) {
                // A question can arrive after the prose, or split its owner
                // into chronological fragments. Keep real part identities tied
                // to that source, so selections survive either update. Legacy
                // parts without IDs retain the fragment prefix: local run
                // numbers alone would collide across separate fragments.
                const QString prefix = firstPartId.isEmpty() ? messageId : sourceId;
                const QString id = firstOrdinary && messageId == sourceId && !projection
                                       ? sourceId : prefix + QStringLiteral(":segment:") + first;
                segments.append({id,
                                 text,
                                 style,
                                 {},
                                 {},
                                 replyable ? sourceId : QString(),
                                 message,
                                 sourcePartIds(ordinary),
                                 sourceId,
                                 replyable});
                firstOrdinary = false;
            }
            ordinary = {};
            ++run;
        };
        const auto flushTools = [&] {
            if (tools.isEmpty()) return;
            const auto first = tools.first().toObject();
            const QString id = QStringLiteral("remote-tool:") + sourceId + QChar(0x1f) +
                               first.value(QStringLiteral("id")).toString();
            // Native Core projects each tool as its own atomic message. Only
            // combine adjacent tool-only items in the same known turn.
            const auto turn = message["turnId"].toString();
            if (!turn.isEmpty() && parts.size() == 1 && sourceId == first["id"].toString() &&
                message["role"] == "assistant" && !segments.isEmpty()) {
                auto& last = segments.last();
                if (!last.tools.isEmpty() && last.source["role"] == "assistant" &&
                    last.source["turnId"] == turn && last.source["parts"].toArray().size() == 1 &&
                    last.logicalId == last.partIds.value(0) && !last.partIds.contains(sourceId)) {
                    last.tools.append(first);
                    last.partIds.append(sourceId);
                    if (runtime_->toolRunExpanded.value(id)) runtime_->toolRunExpanded[last.id] = true;
                    tools = {};
                    return;
                }
            }
            const QString fingerprint = QString::fromUtf8(QJsonDocument(tools).toJson(QJsonDocument::Compact));
            segments.append({id, fingerprint, MarkdownView::Style::Document, tools, {}, {}, message,
                             sourcePartIds(tools), sourceId, replyable});
            tools = {};
        };
        for (int index = 0; index < parts.size(); ++index) {
            const QJsonObject part = parts[index].toObject();
            const QString kind = part.value(QStringLiteral("kind")).toString();
            if (kind == QStringLiteral("reasoning") || index == group.captionIndex()) continue;
            if (QStringList{QStringLiteral("image"), QStringLiteral("video"),
                            QStringLiteral("audio"), QStringLiteral("file")}
                    .contains(kind)) {
                flushTools();
                flush();
                auto id = sourceId + QStringLiteral(":image:") + partIdentity(part, index);
                // Only the last image carries the IM delivery indicator.
                if (unconfirmedImages.contains(sourceId) && index == parts.size() - 1) id += ":failed";
                segments.append(
                    {id,
                     QString::fromUtf8(QJsonDocument(part).toJson(QJsonDocument::Compact)),
                     style,
                     {},
                     part,
                     sourceId,
                     message,
                     sourcePartIds(QJsonArray{part}),
                     sourceId,
                     replyable,
                     group.captionFor(index)});
                continue;
            }
            const QString question = questionPartText(part);
            if (question.isEmpty()) {
                if (projection) continue;
                if (kind == QStringLiteral("tool")) {
                    flush();
                    // Detail version and real source identity participate in the
                    // fingerprint even when tool/state have not changed.
                    QJsonObject tool{{QStringLiteral("id"), partIdentity(part, index)},
                                      {QStringLiteral("messageId"), sourceId},
                                      {QStringLiteral("tool"), part.value(QStringLiteral("tool"))},
                                      {QStringLiteral("state"), part.value(QStringLiteral("state"))}};
                    for (const QString& name : {QStringLiteral("callId"), QStringLiteral("detailRevision"),
                                                 QStringLiteral("detailsAvailable")})
                        if (part.contains(name)) tool.insert(name, part.value(name));
                    // Only connector commands carry a display label. Full
                    // parameters and output remain versioned, on-demand reads.
                    if (tool["tool"] == "commandExecution")
                        tool.insert("commandPreview", part["text"].toString());
                    // New snapshots contain no full fields. Legacy inline data
                    // stays readable, with an explicit completeness boundary.
                    if (!part.value(QStringLiteral("detailsAvailable")).toBool())
                        for (const QString& name : toolDetailFields())
                            if (part.contains(name)) tool.insert(name, part.value(name));
                    if (part.value(QStringLiteral("tool")) == QStringLiteral("curl") &&
                        part.value(QStringLiteral("state")) == QStringLiteral("error")) {
                        const QString summary = part.value(QStringLiteral("error")).toString();
                        if (!summary.isEmpty() && summary.size() <= 256)
                            tool.insert(QStringLiteral("error"), summary);
                    }
                    syncToolDetailMetadata(tool);
                    const QString item = QStringLiteral("remote-tool:") + sourceId + QChar(0x1f) +
                                         tool.value(QStringLiteral("id")).toString();
                    const auto old = runtime_->messageRows.value(item);
                    const auto key = sourceId + QChar(0x1f) + tool.value(QStringLiteral("id")).toString();
                    if (!tools.isEmpty() && old.row && old.partIds.size() == 1 &&
                        (runtime_->toolDetails.value(key).expanded || runtime_->toolRunExpanded.value(item))) flushTools();
                    tools.append(tool);
                } else {
                    flushTools();
                    // Media is a separate visible artifact, so a later tool or
                    // text run cannot be merged across it.
                    if (kind != QStringLiteral("text")) flush();
                    ordinary.append(part);
                    if (kind != QStringLiteral("text")) flush();
                }
                continue;
            }
            flushTools();
            flush();
            const QString partId = part.value(QStringLiteral("id")).toString(messageId + QStringLiteral(":question"));
            if (renderedQuestions.contains(partId)) continue;
            renderedQuestions.insert(partId);
            segments.append({QStringLiteral("remote-question:") + partId,
                             question,
                             MarkdownView::Style::Document,
                             {},
                             {},
                             {},
                             message,
                             {partId},
                             sourceId,
                             false});
            QString answer = part.value(QStringLiteral("state")) == QStringLiteral("completed")
                                 ? part.value(QStringLiteral("output")).toString()
                                 : answerEchoes.value(partId);
            if (!answer.isEmpty())
                segments.append({QStringLiteral("remote-answer:") + partId,
                                 answer,
                                 MarkdownView::Style::Bubble,
                                 {},
                                 {},
                                 {},
                                 message,
                                 {partId},
                                 sourceId,
                                 false});
        }
        flushTools();
        flush();
    }
    const bool followedLatest = runtime_->view->isAtBottom();
    runtime_->view->beginBatchUpdates();
    if (!appendOnly) {
        QSet<QString> wanted;
        for (const Segment& segment : segments) wanted.insert(segment.id);
        for (const QString& old : runtime_->rendered.keys()) {
            if (wanted.contains(old)) continue;
            // MarkdownView defers widget destruction. A merged/split group must
            // stop painting and receiving input during this update immediately.
            if (const auto row = runtime_->messageRows.value(old).row)
                if (const auto transfer =
                        runtime_->imageTransfers.take(row->property("imageIdentity").toString()))
                    transfer->cancel();
            if (const auto binding = runtime_->messageRows.take(old); binding.row) binding.row->hide();
            runtime_->view->removeItem(old);
            runtime_->rendered.remove(old);
        }
    }
    for (const Segment& segment : segments) {
        {
            QHash<QString, QString> owners;
            for (const auto& member : segment.tools) {
                const auto tool = member.toObject();
                owners.insert(tool["id"].toString(), tool["messageId"].toString());
            }
            auto binding = runtime_->messageRows.value(segment.id);
            QString path;
            if (segment.image["kind"] == "image" && segment.source["role"] == "user") {
                const auto key = segment.image["attachment_id"].toString();
                if (const auto* uploaded = runtime_->uploadedImages.object(key))
                    path = *uploaded;
                else if (runtime_->localImages.contains(segment.logicalId))
                    path = runtime_->localImages.value(segment.logicalId).value(segment.image["id"].toString().toInt());
            }
            if (!binding.row) {
                RemoteIMMessage message;
                message.id = segment.partIds.isEmpty() ? segment.id : segment.partIds.first();
                if (segment.tools.isEmpty() && segment.image.isEmpty()) message.text = segment.text;
                if (!segment.image.isEmpty()) {
                    const auto& part = segment.image;
                    ConversationAttachment{part["kind"].toString(), part["name"].toString(part["filename"].toString()),
                                           part["mimeType"].toString(), part["size"].toInteger()}
                        .apply(message, path);
                    if (message.hasImage) {
                        message.captionAbove = true;
                        message.text = segment.caption;
                    }
                }
                const bool outgoing = segment.style == MarkdownView::Style::Bubble;
                message.direction = outgoing ? RemoteIMMessageDirection::Outgoing
                                             : RemoteIMMessageDirection::Incoming;
                message.status =
                    outgoing ? RemoteIMMessageStatus::Sent : RemoteIMMessageStatus::Received;
                if (!path.isEmpty() && unconfirmedImages.contains(segment.logicalId) && segment.id.endsWith(":failed"))
                    message.status = RemoteIMMessageStatus::Failed;
                for (const auto& value : segment.source["parts"].toArray()) {
                    const auto part = value.toObject();
                    if (part["kind"] != "quote") continue;
                    message.hasQuote = true;
                    message.quote.msgId = part["messageId"].toString();
                    message.quote.digest = part["preview"].toString();
                    break;
                }
                auto presentation = atomicConversationPresentation(message, {}, segment.logicalId);
                if (!segment.image.isEmpty())
                    presentation.attachmentState = path.isEmpty() ? ConversationMessageView::AttachmentState::Pending
                                                                  : ConversationMessageView::AttachmentState::Ready;
                if (!segment.tools.isEmpty()) {
                    const auto tool = segment.tools.first().toObject();
                    presentation.tool = sharedToolPresentation(tool);
                    for (const auto& member : segment.tools)
                        presentation.toolRun.append(sharedToolPresentation(member.toObject()));
                    presentation.toolExpanded = runtime_->toolRunExpanded.value(segment.id);
                }
                presentation.availableWidth =
                    qMax(1, runtime_->view->viewport()->width() - 2 * ConversationMessageView::timelineHorizontalInset());
                const auto attachment = presentation.message;
                auto* row = new ConversationMessageView(std::move(presentation), {});
                if (attachment.status == RemoteIMMessageStatus::Failed) {
                    if (auto* badge = row->findChild<QLabel*>("messageStatusLabel")) {
                        // Activate only the failed request on this row. A later
                        // session, draft or replacement row cannot adopt it.
                        const auto request = segment.logicalId.mid(QStringLiteral("msg_z_pending_").size());
                        badge->setTextFormat(Qt::RichText);
                        badge->setTextInteractionFlags(Qt::LinksAccessibleByMouse | Qt::LinksAccessibleByKeyboard);
                        badge->setText(QStringLiteral("<a href='recover' style='text-decoration:none;color:white'>!</a>"));
                        badge->setCursor(Qt::PointingHandCursor);
                        connect(badge, &QLabel::linkActivated, this,
                                [this, request, key = segment.id, ownerKey, row](const QString&) {
                            if (sessionKey(runtime_->session) == ownerKey && runtime_->messageRows.value(key).row == row)
                                recoverQueuedDraft(request);
                        });
                        badge->setToolTip(tr("发送失败或未确认，点击取回草稿或按原请求重试"));
                        badge->setAccessibleName(badge->toolTip());
                        // The shared message row owns failure styling. Only the
                        // recovery action depends on this outbox request.
                    }
                }
                row->setProperty("sourceItemId", segment.id);
                row->setProperty("sourceMessageId", segment.logicalId);
                row->setProperty("sourcePartId", segment.partIds.value(0));
                row->setProperty("sourcePartIds", segment.partIds);
                row->setProperty("sourceEntityKind", QStringLiteral("message"));
                runtime_->view->addWidget(segment.id, row);
                runtime_->messageRows.insert(
                    segment.id, {row, segment.logicalId, segment.partIds, segment.ordinary,
                                 !segment.tools.isEmpty(), segment.image, attachment});
                runtime_->messageRows[segment.id].toolOwners = owners;
                bindSharedMessageRow(segment.id);
            } else if (!segment.image.isEmpty()) {
                auto& current = runtime_->messageRows[segment.id];
                current.attachmentPart = segment.image;
                if (current.attachment.hasImage && current.attachment.text != segment.caption) {
                    current.attachment.text = segment.caption;
                    current.row->updateText(segment.caption);
                }
            } else if (!segment.tools.isEmpty()) {
                QVector<ConversationToolPresentation> tools;
                for (const auto& member : segment.tools) tools.append(sharedToolPresentation(member.toObject()));
                const bool compositionChanged = binding.partIds != segment.partIds || binding.toolOwners != owners;
                // A rejected run keeps its mounted members. Keep their original
                // read targets, action leases and render fingerprint together.
                if (!binding.row->updateToolRun(tools)) continue;
                runtime_->messageRows[segment.id].toolOwners = owners;
                runtime_->messageRows[segment.id].partIds = segment.partIds;
                binding.row->setProperty("sourcePartIds", segment.partIds);
                if (compositionChanged) bindSharedMessageRow(segment.id);
            }
            else if (runtime_->rendered.value(segment.id) != segment.text)
                binding.row->updateText(segment.text);
            if (!path.isEmpty())
                runtime_->messageRows[segment.id].attachmentState = ConversationMessageView::AttachmentState::Ready;
            else if (!segment.image.isEmpty())
                prepareRemoteAttachment(runtime_->messageRows.value(segment.id).row,
                                        segment.logicalId, segment.image);
        }
        const auto activeBinding = runtime_->messageRows.value(segment.id);
        if (activeBinding.row && activeBinding.boundScopeRevision != runtime_->replyScopeRevision &&
            runtime_->bindingsValidatedRevision == runtime_->replyScopeRevision)
            bindSharedMessageRow(segment.id);
        runtime_->rendered.insert(segment.id, segment.text);
    }
    // Reorder existing rows only. Prepending or a late question projection must
    // retain Markdown selection, layout caches and the original row lifetime.
    for (int index = segments.size() - 2; index >= 0; --index)
        runtime_->view->moveItemBefore(segments[index].id, segments[index + 1].id);
    // Keep the same animation and elapsed time across streamed page updates.
    if (runtime_->thinking && !segments.isEmpty())
        runtime_->view->moveItemAfter(QStringLiteral("remote-thinking"), segments.last().id);
    // The caption owns the one inline timestamp, even with more photos.
    // Other messages still put it on the last visible fragment.
    QHash<QString, QString> tails;
    for (const auto& segment : segments) tails.insert(segment.logicalId, segment.id);
    for (const auto& segment : segments)
        if (!segment.caption.isEmpty()) tails.insert(segment.logicalId, segment.id);
    for (const auto& segment : segments)
        if (const auto row = runtime_->messageRows.value(segment.id).row) {
            const qint64 created = segment.source.value(QStringLiteral("created")).toInteger();
            row->setTimestamp(
                segment.tools.isEmpty() && tails.value(segment.logicalId) == segment.id && created > 0
                    ? QDateTime::fromMSecsSinceEpoch(created).toString(QStringLiteral("HH:mm"))
                    : QString());
        }
    runtime_->view->endBatchUpdates();
    if (appendOnly) return;  // The sender scrolls once, after the new row is mounted.
    const auto refresh = runtime_->toolRefresh;
    runtime_->toolRefresh.clear();
    for (const QString& key : refresh) {
        const auto detail=runtime_->toolDetails.value(key);
        if (detail.expanded) {
            for (const QString& field : toolDetailFields()) requestToolDetailPage(key,field);
        } else if (!detail.receivedKey.isEmpty() && !runtime_->commandQueue.contains(key)) {
            runtime_->commandQueue.append(key);
        }
    }
    drainReceivedCommands();
    refreshToolDetailViews();
    updateThinking();
    if (followedLatest) runtime_->view->scrollToBottom();
}

void RemoteAgentPanel::bindSharedMessageRow(const QString& itemId) {
    const auto binding = runtime_->messageRows.value(itemId);
    if (!binding.row) return;
    runtime_->messageRows[itemId].boundScopeRevision = runtime_->replyScopeRevision;
    const QPointer<RemoteAgentPanel> panel(this);
    const QPointer<ConversationMessageView> row = binding.row;
    const QString owner = sessionKey(runtime_->session);
    const QString account = runtime_->detailAccount;
    const quint64 accountGeneration = runtime_->detailAccountGeneration;
    const quint64 revision = runtime_->replyScopeRevision;
    const quint64 imageGeneration = runtime_->imageGeneration;
    const bool hasAttachment = !binding.attachmentPart.isEmpty();
    ConversationMessageView::Actions actions;
    actions.isCurrent = [panel, row, owner, account, accountGeneration, revision, itemId,
                         imageGeneration, hasAttachment] {
        return panel && row && sessionKey(panel->runtime_->session) == owner &&
               panel->runtime_->detailAccount == account &&
               panel->runtime_->detailAccountGeneration == accountGeneration &&
               panel->runtime_->replyScopeRevision == revision &&
               (!hasAttachment || panel->runtime_->imageGeneration == imageGeneration) &&
               panel->runtime_->messageRows.value(itemId).row == row &&
               panel->runtime_->view->contains(itemId);
    };
    if (binding.ordinary)
        actions.reply = [panel, binding, owner] {
            if (!panel || !panel->runtime_->command ||
                !panel->runtime_->session.value(QStringLiteral("online")).toBool() ||
                !panel->runtime_->questions.isEmpty() ||
                !panel->runtime_->recoveredQuestions.value(owner).isEmpty())
                return;
            const auto current = panel->runtime_->messages.value(
                binding.messageId, panel->runtime_->windowUpdates.value(binding.messageId));
            if (current.isEmpty()) return;
            // Only user-visible text can become input. Do not forward an
            // attachment download URI or a hidden tool/question payload.
            QStringList parts;
            for (const auto& value : current["parts"].toArray()) {
                const auto part = value.toObject();
                if (part["kind"] == "text") parts.append(part["text"].toString());
            }
            panel->beginReply(binding.messageId, ComposerQuote::excerpt(parts.join('\n')));
        };
    if (binding.tool && !binding.partIds.isEmpty()) {
        actions.toolExpansionChanged = [panel, itemId](bool expanded) {
            if (panel) panel->runtime_->toolRunExpanded[itemId] = expanded;
        };
        actions.toolMemberExpansionChanged = [panel, binding](const QString& part, bool expanded) {
            if (!panel || !binding.partIds.contains(part)) return;
            const QString key = binding.toolOwners.value(part) + QChar(0x1f) + part;
            if (!panel->runtime_->toolDetails.contains(key)) return;
            auto& detail = panel->runtime_->toolDetails[key];
            detail.expanded = expanded;
            panel->refreshToolDetailViews();
            if (expanded && !detail.restartRequired)
                for (const auto& field : toolDetailFields()) panel->requestToolDetailPage(key, field);
        };
        actions.loadToolField = [panel, binding](const ConversationToolFieldRequest& request) {
            if (!panel || request.messageId != binding.toolOwners.value(request.partId) || !binding.partIds.contains(request.partId) ||
                request.field == ConversationToolField::WorkingDirectory) return;
            const auto key = request.messageId + QChar(0x1f) + request.partId;
            const auto detail = panel->runtime_->toolDetails.constFind(key);
            if (detail != panel->runtime_->toolDetails.cend())
                panel->activateToolDetail(detail->metadata, conversationToolFieldName(request.field));
        };
    }
    if (hasAttachment)
        actions.retryAttachment = [panel, itemId] {
            if (!panel) return;
            const auto value = panel->runtime_->messageRows.value(itemId);
            if (value.row)
                panel->prepareRemoteAttachment(value.row, value.messageId, value.attachmentPart,
                                               true);
        };
    if (hasAttachment && binding.attachment.hasVideo)
        actions.prepareVideoPlayback =
            [panel, itemId](ConversationMessageView::VideoPlaybackCompletion done) {
                if (panel) panel->prepareVideoPlayback(itemId, std::move(done));
            };
    ConversationMessageView::ForwardPreparer prepare;
    if (binding.ordinary)
        prepare = [panel, binding](std::function<void(RemoteIMMessage, const QString&)> done) {
            if (!panel) return;
            RemoteIMMessage value;
            value.id = binding.partIds.isEmpty() ? binding.messageId : binding.partIds.first();
            if (!binding.attachmentPart.isEmpty()) {
                const auto current = panel->runtime_->messageRows.value(
                    binding.row->property("sourceItemId").toString());
                if (!current.row ||
                    current.attachmentState != ConversationMessageView::AttachmentState::Ready) {
                    done(std::move(value), QStringLiteral("附件尚未准备完成，请加载后重试。"));
                    return;
                }
                done(current.attachment, {});
                return;
            }
            if (binding.tool && !binding.partIds.isEmpty()) {
                const auto key = binding.messageId + QChar(0x1f) + binding.partIds.first();
                const auto detail = panel->runtime_->toolDetails.constFind(key);
                if (detail == panel->runtime_->toolDetails.cend()) {
                    done(std::move(value), QStringLiteral("原工具详情已不存在。"));
                    return;
                }
                const auto tool = panel->sharedToolPresentation(detail->metadata);
                value.text = tool.toolName + QStringLiteral(" · ") + agentToolStateText(tool.state);
                for (auto it = tool.fields.cbegin(); it != tool.fields.cend(); ++it) {
                    if (!it->visible || it->text.isEmpty()) continue;
                    value.text += QStringLiteral("\n\n") + conversationToolFieldName(it.key()) +
                                  QStringLiteral("\n") + it->text;
                    if (it->canLoad) value.text += QStringLiteral("\n（详情尚未全部读取）");
                }
                if (!tool.note.isEmpty()) value.text += QStringLiteral("\n\n") + tool.note;
                done(std::move(value), {});
                return;
            }
            const auto current = panel->runtime_->messages.value(
                binding.messageId, panel->runtime_->windowUpdates.value(binding.messageId));
            if (current.isEmpty()) {
                done(std::move(value), QStringLiteral("原消息已不存在，无法转发。"));
                return;
            }
            QJsonArray parts;
            for (const auto& item : current.value(QStringLiteral("parts")).toArray()) {
                const auto part = item.toObject();
                const auto id = part.value(QStringLiteral("id")).toString();
                if (!binding.partIds.isEmpty() && !binding.partIds.contains(id)) continue;
                const auto kind = part.value(QStringLiteral("kind")).toString();
                if (kind != QStringLiteral("text") && kind != QStringLiteral("quote")) {
                    done(std::move(value), QStringLiteral("请先准备此附件后再转发。"));
                    return;
                }
                parts.append(part);
            }
            QJsonObject selected = current;
            selected.insert(QStringLiteral("parts"), parts);
            value.text = messageText(selected);
            if (value.text.isEmpty()) {
                done(std::move(value), QStringLiteral("原消息没有可转发的正文。"));
                return;
            }
            done(std::move(value), {});
        };
    if (runtime_->hostBinder)
        runtime_->hostBinder(row, std::move(actions), std::move(prepare));
    else
        row->updateActions(std::move(actions));
}

void RemoteAgentPanel::prepareVideoPlayback(
    const QString& itemId, ConversationMessageView::VideoPlaybackCompletion completion) {
    const auto chosen = runtime_->messageRows.value(itemId);
    if (!chosen.row || !chosen.attachment.hasVideo ||
        chosen.attachmentState != ConversationMessageView::AttachmentState::Ready) {
        completion({}, QStringLiteral("视频正在准备，请稍后重试。"));
        return;
    }
    struct SourceVideo {
        QString messageId;
        QString partId;
        RemoteIMVideoAttachment attachment;
    };
    QList<SourceVideo> sources;
    for (const auto& value : runtime_->messageRows)
        if (value.row && value.attachment.hasVideo &&
            value.attachmentState == ConversationMessageView::AttachmentState::Ready)
            sources.append({value.messageId, value.partIds.value(0), value.attachment.video});
    std::sort(sources.begin(), sources.end(), [](const auto& first, const auto& second) {
        return first.messageId < second.messageId ||
               (first.messageId == second.messageId && first.partId < second.partId);
    });
    const QString owner = sessionKey(runtime_->session);
    const QString account = runtime_->detailAccount;
    const auto accountGeneration = runtime_->detailAccountGeneration;
    const auto scope = runtime_->replyScopeRevision;
    const auto imageGeneration = runtime_->imageGeneration;
    const QPointer<ConversationMessageView> row(chosen.row);
    const QPointer<RemoteAgentPanel> panel(this);
    struct Prepared {
        ConversationMessageView::VideoPlayback value;
        QString error;
    };
    auto* watcher = new QFutureWatcher<Prepared>(this);
    connect(watcher, &QFutureWatcher<Prepared>::finished, this,
            [panel, row, watcher, owner, account, accountGeneration, scope, imageGeneration,
             completion = std::move(completion)] {
                auto result = watcher->result();
                watcher->deleteLater();
                if (!panel || !row || sessionKey(panel->runtime_->session) != owner ||
                    panel->runtime_->detailAccount != account ||
                    panel->runtime_->detailAccountGeneration != accountGeneration ||
                    panel->runtime_->replyScopeRevision != scope ||
                    panel->runtime_->imageGeneration != imageGeneration)
                    return;
                completion(std::move(result.value), result.error);
            });
    // Existing authenticated downloads own these local snapshots; Row and Host
    // never perform a whole-playlist file scan or open another backend/player.
    watcher->setFuture(QtConcurrent::run([current = chosen.attachment.video, sources] {
        Prepared result;
        const QFileInfo selected(current.localPath);
        if (!selected.isFile() || !selected.isReadable()) {
            result.error = QStringLiteral("视频文件已移动或暂不可读取。");
            return result;
        }
        result.value.attachment = current;
        result.value.attachment.localPath = selected.canonicalFilePath();
        result.value.attachment.sizeBytes = selected.size();
        for (const auto& source : sources) {
            const QFileInfo file(source.attachment.localPath);
            if (!file.isFile() || !file.isReadable()) continue;
            const auto path = file.canonicalFilePath();
            if (!result.value.playlist.contains(path)) result.value.playlist.append(path);
        }
        if (!result.value.playlist.contains(result.value.attachment.localPath))
            result.value.playlist.prepend(result.value.attachment.localPath);
        return result;
    }));
}

void RemoteAgentPanel::rebindSharedMessageRows() {
    for (const auto& item : runtime_->messageRows.keys()) {
        if (const auto row = runtime_->messageRows.value(item).row)
            row->setAvailableWidth(
                qMax(1, runtime_->view->viewport()->width() - 2 * ConversationMessageView::timelineHorizontalInset()));
        bindSharedMessageRow(item);
    }
}

void RemoteAgentPanel::beginReply(const QString& messageId, const QString& preview) {
    // This selects a message for the ordinary prompt path; it never sends or
    // changes the current text draft. Ownership is captured by the menu action.
    runtime_->quoteMessageId = messageId;
    runtime_->quotePreview = preview.isEmpty() ? QStringLiteral("消息") : preview;
    runtime_->quoteLabel->setText(ComposerQuote::labelText(runtime_->quotePreview));
    runtime_->quoteStrip->show();
    runtime_->editor->setFocus(Qt::OtherFocusReason);
}

void RemoteAgentPanel::clearReply() {
    runtime_->quoteMessageId.clear();
    runtime_->quotePreview.clear();
    if (runtime_->quoteStrip) runtime_->quoteStrip->hide();
}

void RemoteAgentPanel::prepareRemoteAttachment(ConversationMessageView* row,
                                               const QString& messageId, const QJsonObject& part,
                                               bool retry) {
    if (!row) return;
    const auto access = runtime_->imageAccess ? runtime_->imageAccess() : DesktopVideoCircleAccess{};
    if (runtime_->imageAccount != access.accountId) {
        for (const auto& transfer : runtime_->imageTransfers) transfer->cancel();
        runtime_->imageTransfers.clear();
        runtime_->imageAccount = access.accountId;
        ++runtime_->imageGeneration;
        for (const auto& id : runtime_->messageRows.keys())
            if (!runtime_->messageRows.value(id).attachmentPart.isEmpty()) bindSharedMessageRow(id);
    }
    const auto owner = runtime_->session;
    const QString partId = part.value(QStringLiteral("id")).toString();
    const QString itemId = row->property("sourceItemId").toString();
    const QString identity = access.accountId + QChar(0x1f) + sessionKey(owner) + QChar(0x1f) +
                             messageId + QChar(0x1f) + partId + QChar(0x1f) +
                             QString::fromUtf8(QJsonDocument(part).toJson(QJsonDocument::Compact));
    if (!retry && row->property("imageIdentity").toString() == identity) return;
    if (const auto previous =
            runtime_->imageTransfers.take(row->property("imageIdentity").toString()))
        previous->cancel();
    row->setProperty("imageIdentity", identity);
    row->setProperty("imageAccount", access.accountId);
    auto& binding = runtime_->messageRows[itemId];
    binding.attachmentPart = part;
    auto empty = binding.attachment;
    empty.image.localPath.clear();
    empty.video.localPath.clear();
    empty.voice.localPath.clear();
    empty.file.localPath.clear();
    binding.attachment = empty;
    binding.attachmentState = ConversationMessageView::AttachmentState::Pending;
    row->updateAttachment(empty, binding.attachmentState);
    const auto image = part.value(QStringLiteral("remoteImage")).toObject();
    const auto state = image.value(QStringLiteral("state")).toString();
    const auto generation = runtime_->imageGeneration;
    const auto scope = runtime_->replyScopeRevision;
    const auto accountGeneration = runtime_->detailAccountGeneration;
    const auto cancellation = std::make_shared<ImageCancellation>();
    runtime_->imageTransfers.insert(identity, cancellation);
    const QPointer<RemoteAgentPanel> panel(this);
    const QPointer<ConversationMessageView> source(row);
    const auto finish = [panel, source, owner, generation, scope, accountGeneration, identity,
                         itemId, cancellation, access,
                         temporary = !image.isEmpty()](const QString& path, const QString& error) {
        if (!panel || !source || cancellation->canceled ||
            panel->runtime_->imageGeneration != generation ||
            panel->runtime_->replyScopeRevision != scope ||
            panel->runtime_->detailAccountGeneration != accountGeneration ||
            sessionKey(panel->runtime_->session) != sessionKey(owner) ||
            source->property("imageIdentity").toString() != identity ||
            (temporary && (!panel->runtime_->imageAccess ||
                           panel->runtime_->imageAccess().accountId != access.accountId)))
            return;
        if (panel->runtime_->imageTransfers.value(identity) == cancellation)
            panel->runtime_->imageTransfers.remove(identity);
        auto& current = panel->runtime_->messageRows[itemId];
        const bool ready = error.isEmpty() && !path.isEmpty();
        ConversationAttachment::setPath(current.attachment, path);
        current.attachmentState = ready ? ConversationMessageView::AttachmentState::Ready
                                        : ConversationMessageView::AttachmentState::Failed;
        source->setToolTip(error);
        source->updateAttachment(current.attachment, current.attachmentState);
    };
    if (!image.isEmpty()) {
        if (state == QStringLiteral("pending")) {
            runtime_->imageTransfers.remove(identity);
            return;
        }
        if (!access.isValid() ||
            (state != QStringLiteral("ready") &&
             !(state == QStringLiteral("expired") &&
               !image.value(QStringLiteral("attachment_id")).toString().isEmpty()))) {
            finish({}, access.isValid() ? QStringLiteral("图片暂不可用")
                                        : QStringLiteral("登录后查看图片"));
            return;
        }
        const DesktopSessionRoom room{
            owner.value(QStringLiteral("device_slot")).toString(),
            image.value(QStringLiteral("owner_login_session_id")).toString(),
            owner.value(QStringLiteral("id")).toString()};
        auto* watcher = new QFutureWatcher<DesktopSessionAttachmentResult>(this);
        connect(watcher, &QFutureWatcher<DesktopSessionAttachmentResult>::finished, this,
                [watcher, finish] {
                    const auto result = watcher->result();
                    watcher->deleteLater();
                    finish(result.path, result.error);
                });
        watcher->setFuture(
            QtConcurrent::run([access, room, messageId, partId, image, cancellation] {
                return DesktopSessionAttachments::downloadTemporaryImage(
                    access, room, messageId, partId, image, cancellation->transfer);
            }));
    } else {
        const auto attachment = part.value(QStringLiteral("attachment_id")).toString();
        if (attachment.isEmpty() || !runtime_->download) {
            finish({}, QStringLiteral("附件在所属设备，暂不可下载"));
            return;
        }
        runtime_->download(owner, attachment, finish);
    }
}

void RemoteAgentPanel::updateThinking() {
    const QJsonObject last = runtime_->messages.isEmpty() ? QJsonObject{} : runtime_->messages.last();
    const bool assistantActive = last.value(QStringLiteral("role")).toString() == QStringLiteral("assistant") &&
                                 last.value(QStringLiteral("active")).toBool() &&
                                 !runtime_->finishedTurns.contains(last["turnId"].toString());
    const bool running = runtime_->session["online"].toBool() &&
                         (runtime_->awaitingResponse || runtime_->session["busy"].toBool() || assistantActive);
    const auto turn = runtime_->session.value(QStringLiteral("turnId")).toString();
    if (!running) {
        runtime_->taskStarted = 0;
        runtime_->timedTurn.clear();
    } else if (!runtime_->taskStarted || (!turn.isEmpty() && turn != runtime_->timedTurn)) {
        // Owner history may use distinct row IDs for the same desktop turn.
        auto started = QDateTime::currentMSecsSinceEpoch();
        for (const auto& message : std::as_const(runtime_->messages)) {
            const auto id = message.value("turnId").toString(message.value("id").toString());
            if (turn.isEmpty() ? !message.value("active").toBool() : turn != id) continue;
            const auto created = message.value("created").toInteger();
            if (created > 0) started = qMin(started, created);
        }
        runtime_->timedTurn = turn;
        runtime_->taskStarted = started;
        if (runtime_->thinking) runtime_->thinking->setStart(started);
    }
    // A directory update or command receipt may outrun the actual prompt.
    // Count mounted rows only. Older MaiAgent prompts lack a turn ID, so
    // bind them to the latest matching assistant or a pending local echo.
    bool promptVisible = false;
    if (running) {
        bool matching = turn.isEmpty();
        for (auto it = runtime_->messages.constEnd(); it != runtime_->messages.constBegin();) {
            const auto& row = *--it;
            const auto rowTurn = row["turnId"].toString();
            if (row["role"] != "user") {
                matching |= rowTurn == turn || row["id"].toString() == turn;
                continue;
            }
            if (rowTurn.isEmpty() ? (matching || it.key() == runtime_->messages.lastKey() ||
                                      runtime_->localTail.contains(it.key())) : rowTurn == turn) {
                promptVisible = std::any_of(runtime_->messageRows.cbegin(), runtime_->messageRows.cend(),
                    [&](const auto& mounted) { return mounted.row && mounted.messageId == it.key(); });
            }
            break;
        }
    }
    // Presence may lead the message stream. Only offer a real, addressable
    // turn after its row (or the retained local echo) is in the transcript.
    const bool restoredAnswer = !promptVisible && assistantActive && !turn.isEmpty() &&
        (last["turnId"] == turn || last["id"] == turn) &&
        std::any_of(runtime_->messageRows.cbegin(), runtime_->messageRows.cend(), [&](const auto& mounted) {
            return mounted.row && mounted.messageId == last["id"].toString();
        });
    const bool stop = running && runtime_->session["busy"].toBool() && !turn.isEmpty() &&
        (promptVisible || restoredAnswer || !runtime_->questions.isEmpty() || !runtime_->permissionRows.isEmpty());
    runtime_->stop->setEnabled(stop);
    const bool connector = runtime_->session["id"].toString().startsWith("hcx_");
    runtime_->stop->setVisible(stop && !connector);
    updateControls();
    const bool show = running && promptVisible && runtime_->questions.isEmpty() && runtime_->permissionRows.isEmpty();
    if (show && !runtime_->thinking) {
        const bool followedLatest = runtime_->view->isAtBottom();
        runtime_->thinking = new ConversationActivityLine(runtime_->taskStarted);
        runtime_->thinking->setObjectName(QStringLiteral("remoteThinkingIndicator"));
        runtime_->view->addWidget(QStringLiteral("remote-thinking"), runtime_->thinking);
        if (followedLatest) runtime_->view->scrollToBottom();
    } else if (!show && runtime_->thinking) {
        runtime_->thinking->hide();
        runtime_->view->removeItem(QStringLiteral("remote-thinking"));
        runtime_->thinking = nullptr;
    }
}

void RemoteAgentPanel::renderRequests(const QJsonObject& payload) {
    QSet<QString> wanted;
    const QString owner = sessionKey(runtime_->session);
    const QString account = runtime_->detailAccount;
    const quint64 accountGeneration = runtime_->detailAccountGeneration;
    const quint64 scope = runtime_->replyScopeRevision;
    for (const auto& value : payload.value(QStringLiteral("permissions")).toArray()) {
        const auto permission = value.toObject();
        const QString id = permission.value(QStringLiteral("id")).toString();
        if (id.isEmpty()) continue;
        wanted.insert(id);
        runtime_->permissionSources.insert(id, permission);
        ConversationMessageView::Permission request;
        request.targetId = id;
        request.state = runtime_->permissionsInFlight.contains(id)
                            ? ConversationMessageView::ApprovalState::Sending
                            : ConversationMessageView::ApprovalState::Available;
        using Kind = ConversationMessageView::PermissionChoiceKind;
        const bool remembers = permission.value(QStringLiteral("rememberOnApproval")).toBool();
        request.choices.append(
            {Kind::Approve, QStringLiteral("approved"),
             remembers ? QStringLiteral("允许并记住") : QStringLiteral("允许一次")});
        if (permission.value(QStringLiteral("allowForSession")).toBool() && !remembers)
            request.choices.append({Kind::Remember, QStringLiteral("approved_for_session"),
                                    QStringLiteral("本次会话允许")});
        request.choices.append({Kind::Reject, QStringLiteral("denied"), QStringLiteral("拒绝")});
        auto row = runtime_->permissionRows.value(id);
        if (!row) {
            ConversationMessageView::Presentation presentation;
            // The current host payload has a real permission ID but no owning
            // message/part ID. Preserve that separate entity; never guess a
            // target tool from its title or manufacture SDK approval metadata.
            presentation.logicalMessageId = id;
            presentation.message.id = id;
            presentation.message.text =
                QStringLiteral("请求批准 · %1")
                    .arg(permission.value(QStringLiteral("tool")).toString());
            presentation.permission = request;
            presentation.availableWidth =
                qMax(1, runtime_->view->viewport()->width() - 2 * UiZoom::s(16));
            row = new ConversationMessageView(std::move(presentation), {}, runtime_->requests);
            row->setProperty("sourceEntityKind", QStringLiteral("permission"));
            runtime_->requestsLayout->addWidget(row);
            runtime_->permissionRows.insert(id, row);
        } else
            row->updatePermission(request);
        ConversationMessageView::Actions actions;
        const QPointer<RemoteAgentPanel> panel(this);
        actions.isCurrent = [panel, row, owner, account, accountGeneration, scope, id] {
            return panel && row && sessionKey(panel->runtime_->session) == owner &&
                   panel->runtime_->detailAccount == account &&
                   panel->runtime_->detailAccountGeneration == accountGeneration &&
                   panel->runtime_->replyScopeRevision == scope &&
                   panel->runtime_->permissionRows.value(id) == row &&
                   panel->runtime_->permissionSources.contains(id) &&
                   panel->runtime_->session.value(QStringLiteral("online")).toBool();
        };
        actions.decidePermission =
            [panel, row, id](const ConversationMessageView::PermissionDecision& decision) {
                if (!panel || !row || decision.targetId != id ||
                    panel->runtime_->permissionsInFlight.contains(id) ||
                    !panel->runtime_->permissionSources.contains(id) || !panel->runtime_->command)
                    return;
                const auto source = panel->runtime_->permissionSources.value(id);
                const bool allowed =
                    decision.choiceKey == QStringLiteral("approved") ||
                    decision.choiceKey == QStringLiteral("denied") ||
                    (decision.choiceKey == QStringLiteral("approved_for_session") &&
                     source.value(QStringLiteral("allowForSession")).toBool() &&
                     !source.value(QStringLiteral("rememberOnApproval")).toBool());
                if (!allowed) return;
                panel->runtime_->permissionsInFlight.insert(id);
                row->setPermissionState(ConversationMessageView::ApprovalState::Sending);
                panel->sendAction({{QStringLiteral("action"), QStringLiteral("permission")},
                                   {QStringLiteral("id"), id},
                                   {QStringLiteral("decision"), decision.choiceKey}},
                                  false);
            };
        // Permission identity/choices can change independently of message content.
        // This is a source binding, with no reply/forward/tool capability.
        const QString bindingKey =
            owner + QChar(0x1f) + account + QChar(0x1f) + QString::number(accountGeneration) +
            QChar(0x1f) + QString::number(scope) + QChar(0x1f) + id + QChar(0x1f) +
            QString::number(permission.value(QStringLiteral("allowForSession")).toBool()) +
            QString::number(remembers);
        if (row->property("sourcePermissionBinding").toString() != bindingKey) {
            if (runtime_->hostBinder)
                runtime_->hostBinder(row, std::move(actions), {});
            else
                row->updateActions(std::move(actions));
            row->setProperty("sourcePermissionBinding", bindingKey);
        }
    }
    for (const auto& id : runtime_->permissionRows.keys()) {
        if (wanted.contains(id)) continue;
        const auto row = runtime_->permissionRows.take(id);
        runtime_->permissionSources.remove(id);
        runtime_->permissionsInFlight.remove(id);
        if (row) {
            row->hide();
            runtime_->requestsLayout->removeWidget(row);
            row->deleteLater();
        }
    }
    runtime_->requests->setVisible(!wanted.isEmpty());
}

void RemoteAgentPanel::updateControls() {
    updateSessionModelControls();
    runtime_->tasks->setEnabled(sessionTasksAvailable());
    const bool online = runtime_->session.value(QStringLiteral("online")).toBool();
    const bool connector = runtime_->session["id"].toString().startsWith("hcx_");
    // The same panel follows device changes and offline/reconnect updates.
    if (!runtime_->session.isEmpty())
        CreatorSurface::setSessionOrigin(runtime_->sessionOrigin, runtime_->session["device_slot"].toString(), online);
    runtime_->sessionOrigin->setVisible(!runtime_->session.isEmpty() && !connector);
    const bool hasText = !runtime_->editor->toPlainText().trimmed().isEmpty();
    // Replies to explicit questions retain the send action. Ordinary drafts
    // survive an interrupt; Return still submits through the existing path.
    const bool answering = !runtime_->questions.isEmpty() ||
        runtime_->recoveredQuestions.contains(sessionKey(runtime_->session));
    const bool cornerStop = connector && online && runtime_->stop->isEnabled() && !(answering && hasText);
    CreatorSurface::setCornerStop(runtime_->send, cornerStop);
    if (!cornerStop) {
        runtime_->send->setToolTip(tr("发送到所属设备"));
        runtime_->send->setAccessibleName(runtime_->send->toolTip());
    }
    runtime_->send->setEnabled(online && (cornerStop || hasText || !runtime_->attachments.isEmpty()));
    runtime_->commands->setEnabled(online);
    const bool dictate = connector && online && !answering && !runtime_->session["busy"].toBool() &&
                        !runtime_->stop->isEnabled() && runtime_->permissionRows.isEmpty();
    runtime_->dictation.update(runtime_->editor, runtime_->commands, runtime_->send, runtime_->stop,
                               dictate ? sessionKey(runtime_->session) : QString());
    runtime_->editor->positionCornerAction();
    bool recovery = false;
    runtime_->pendingCommand = false;
    for (const QJsonValue& value : runtime_->outbox) {
        const QJsonObject entry = value.toObject();
        if (sessionKey(entry.value(QStringLiteral("owner")).toObject()) != sessionKey(runtime_->session)) continue;
        const QString state = entry.value(QStringLiteral("state")).toString();
        runtime_->pendingCommand |= state == QStringLiteral("sending");
        // A failed picture already has a per-message recovery action.
        recovery |= state != QStringLiteral("sending") && state != QStringLiteral("forwarded") &&
                    state != QStringLiteral("queued") &&
                    !runtime_->localImages.contains("msg_z_pending_" + entry["requestId"].toString());
    }
    runtime_->recover->setVisible(recovery);
}

void RemoteAgentPanel::showStatus(const QString& message, bool failure) {
    // Other actions own their own progress/error text. Never resurrect an older
    // model error over a prompt, attachment, reconnect or replacement status.
    runtime_->modelStatus.clear();
    runtime_->modelStatusOwner.clear();
    runtime_->status->setText(message);
    runtime_->status->setVisible(!message.isEmpty());
    UiPalette::setStyleSheet(runtime_->status, failure ? QStringLiteral("color:#c62828;background:#f5f5f5;")
                                            : QStringLiteral("color:#737373;background:transparent;font-size:12px;"));
}

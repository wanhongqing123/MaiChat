#include "agent/DesktopTextCapsule.h"
#include <QListWidget>
#include <QUuid>
#include "ui/ConversationSourceView.h"
#include "ui/ComposerTextEdit.h"
#include "ui/ConversationImageInput.h"
#include "agent/RemoteIMToolCardWidget.h"
#include "markdown/MarkdownLabel.h"
#include "markdown/MarkdownView.h"
#include <QScrollBar>
#include <QScrollArea>
#include <QWheelEvent>
#include <QSplitter>
#include "ui/UiZoom.h"
#include <QApplication>
#include <QPointer>
#include <QPushButton>
#include <QLineEdit>
#include <QClipboard>
#include <QDir>
#include <QDragEnterEvent>
#include <QDropEvent>
#include <QAction>
#include <QFile>
#include <QFileInfo>
#include <QFutureWatcher>
#include <QMimeData>
#include <QTemporaryDir>
#include <QGroupBox>
#include <QLabel>
#include <QSignalSpy>
#include <QScopeGuard>
#include <QPlainTextEdit>
#include <QInputMethodEvent>
#include <QTest>
#include <algorithm>
#include <thread>

static QList<ConversationMessageView*> sourceRows(QWidget& view) {
    QList<ConversationMessageView*> result;
    auto* timeline = view.findChild<MarkdownView*>();
    if (timeline)
        for (auto* widget : timeline->orderedWidgets())
            if (auto* row = dynamic_cast<ConversationMessageView*>(widget)) result.push_back(row);
    // Live controls have deliberately empty message identity and live outside
    // the timeline. Inactive retained pages must not count as active rows.
    for (auto* widget : view.findChildren<QWidget*>())
        if (auto* row = dynamic_cast<ConversationMessageView*>(widget))
            if (row->logicalMessageId().isEmpty()) result.push_back(row);
    return result;
}
class OwnedSource final : public MaiConversationSource, public ConversationImageInput {
public:
    MaiConversationScope scope;
    EventHandler handler;
    std::vector<MaiConversationCommand> commands;
    std::uint64_t sequence = 0;
    bool history = false;
    bool approvals = false;
    bool toolDetails = false;
    bool models = false;
    bool settings = false;
    MaiConversationCapabilities capabilities() const override {
        MaiConversationCapabilities c;
        c.send = true;
        c.interrupt = true;
        c.questions = true;
        c.history = history;
        c.approvals = approvals;
        c.toolDetails = toolDetails;
        c.modelSelection = models;
        c.permissionSettings = settings;
        return c;
    }
    void open(const MaiConversationScope& value, EventHandler receive) override {
        scope = value;
        handler = std::move(receive);
        sequence = 0;
        emitEvent(capabilities());
    }
    QList<QImage> submittedImages;
    QString storedPath;
    QString preparedImagePath(const std::string& id) const override {
        return id == "fixture-image" ? storedPath : QString();
    }
    void dispatchImages(MaiConversationCommand command, QList<QImage> images) override {
        submittedImages = std::move(images);
        dispatch(std::move(command));
    }
    void dispatch(MaiConversationCommand command) override {
        commands.push_back(std::move(command));
    }
    void close() override {
        handler = {};
    }
    void emitEvent(MaiConversationEventBody body) {
        if (handler) handler({scope, ++sequence, std::move(body)});
    }
};
class ConversationSourceViewTest final : public QObject {
    Q_OBJECT
private slots:
    void localCapsuleSurvivesClear();
    void selectedPageSurvivesFourInactivePageAdmission();
    void adjacentNativeToolsKeepOriginalOwnersAndDisclosure();
    void commentarySeparatesAdjacentToolRuns_data();
    void commentarySeparatesAdjacentToolRuns();
    void expandedShellRunKeepsFirstCommandNextToSummary_data();
    void expandedShellRunKeepsFirstCommandNextToSummary();
    void toolRowsOmitTimeButKeepTextTimestamps();
    void foldedHistoryConsumesOneSlotAcrossSourceCursors();
    void historyContinuationRejectsCyclesAndOldSources();
    void permissionSelectionIsDirectAndScoped();
    void modelSelectionWaitsForOriginalStateAndKeepsTheDraftAndBody();
    void localComposerHasNoDefaultHint();
    void retainedPageKeepsBodyAndScrollButExpiresOldActionLeases();
    void retainedPageMergesMissingTailAfterToolsBeforeLiveReply();
    void toolDetailsReadOnlyOnRequestAndRejectLateOrWrongTargets();
    void connectorEchoesBeforeReceipt();
    void stopWaitsForPrompt_data();
    void stopWaitsForPrompt();
    void runningInputEcho_data();
    void runningInputEcho();
    void connectorSearchHasNoEmptyShellFields();
    void receiptOwnsDraftClearingAndBackendOwnsMessageIdentity();
    void switchRejectsOldEventsAndRestoresItsOwnDraft();
    void queuedWorkerDeliveryCannotUseADeletedView();
    void questionKeepsItsOriginalChoiceAndCanRetryAfterFailure();
    void captionedImagesKeepNewDraftAndScope();
    void lateImageKeepsOriginalMessagePosition();
    void imageEchoBeforeReceipt_data();
    void imageEchoBeforeReceipt();
    void pastedImageStaysInItsDraft();
    void firstImageOnlyAndFileSelection();
    void settingsMoveFromCommandsToHeader();
    void nativeCommandRepliesStayInTheirTranscript();
    void goalCommandsAreScopedToTheActiveThread();
    void localFileDrop_data();
    void localFileDrop();
    void fileReferencesStayInLocalDraft_data();
    void fileReferencesStayInLocalDraft();
    void connectorFileTagKeepsPathOutOfEditor();
    void pastedReferencesKeepTheirOwnDraft();
    void fileSelectionRejectsInvalidInput();
    void multipleQuestionsKeepOrderAndSecretsPrivate();
    void toolActivityEndsOnlyAfterTheLastRunningItem();
    void backgroundFailureDoesNotInterruptLiveAnswer();
    void equalPartIdsFromDifferentMessagesRemainSeparate();
    void draftSubmissionWaitsForTheChosenModel();
    void failedTurnRestoresComposerWithoutEndingAnotherTurn();
    void enterSubmitsOnlyAfterInputMethodCompositionAndFailurePreservesDraft();
    void delayedHistoryCannotRewindLiveTextOrRestoreRemovedContent();
    void displaySnapshotAndAnOlderOutcomeCannotAdmitANewDraft();
    void permissionChoicesAdaptWithoutChangingScope();
    void sendApprovalShowsMessageAndNoWireArguments();
    void approvalControlUsesTheOriginalTargetAndDoesNotCreateAMessage();
    void switchingSourcesPermanentlyExpiresTheOldApprovalLease();
};
void ConversationSourceViewTest::localCapsuleSurvivesClear() {
    using namespace DesktopTextCapsule;
    const auto unique = QUuid::createUuid().toString().toStdString();
    for (const std::string backend : {"codex", "host-codex"}) {
        const Scope scope{backend, unique, "same-thread"};
        QVERIFY(read(scope).result()->isEmpty());
        MaiConversationMessage m;
        m.id = "user";
        m.role = MaiConversationRole::User;
        m.createdMillis = 100;
        m.parts = {{"text", MaiConversationPartKind::Text, "第一条问题"},
                   {"image", MaiConversationPartKind::Image, "private-image"}};
        record(scope, m);
        m.id = "assistant";
        m.role = MaiConversationRole::Assistant;
        m.createdMillis = 200;
        m.parts = {{"text", MaiConversationPartKind::Text, "部分"},
                   {"tool", MaiConversationPartKind::Tool, "private-command"},
                   {"thought", MaiConversationPartKind::Reasoning, "private-thought"}};
        record(scope, m);
        const auto older = m;
        m.parts.front().text = "最终回复";
        record(scope, m);
        record(scope, MaiConversationHistoryResult{"read", {older}, {}, false});
        QVERIFY(read({backend, unique, "other-thread"}).result()->isEmpty());
        QVERIFY(read({backend, unique+"-other", "same-thread"}).result()->isEmpty());
        auto source = std::make_shared<OwnedSource>();
        ConversationSourceView view;
        view.resize(750, 670);
        view.setSource(source, scope);
        view.show();
        QVERIFY(QTest::qWaitForWindowExposed(&view));
        view.historyCleared("same-thread");
        auto* capsule = view.findChild<QPushButton*>("agentTimeCapsule");
        QTRY_VERIFY(capsule && capsule->isEnabled() && !capsule->isHidden());
        view.appendDraft(QStringLiteral("正在编辑"));
        capsule->click();
        QTRY_VERIFY(view.findChild<QListWidget*>("capsuleMessages"));
        auto* list = view.findChild<QListWidget*>("capsuleMessages");
        QCOMPARE(list->count(), 2);
        QVERIFY(list->item(0)->text().contains("最终回复"));
        list->item(1)->setCheckState(Qt::Checked);
        list->item(0)->setCheckState(Qt::Checked);
        if (auto path = qEnvironmentVariable("MAICHAT_CAPSULE_TEST_DIR"); !path.isEmpty()) {
            QTest::qWait(120);
            QVERIFY(list->window()->grab().save(path + "/capsule-" + QString::fromStdString(backend) + ".png"));
        }
        view.findChild<QPushButton*>("capsuleInsert")->click();
        const auto draft = view.findChild<ComposerTextEdit*>("conversationSourceComposer")->toPlainText();
        QVERIFY(draft.startsWith("正在编辑"));
        QVERIFY(draft.indexOf("第一条问题") >= 0 && draft.indexOf("最终回复") > draft.indexOf("第一条问题"));
        QVERIFY(!draft.contains("private-"));
        erase(scope);
        QVERIFY(read(scope).result()->isEmpty());
    }
}
void ConversationSourceViewTest::historyContinuationRejectsCyclesAndOldSources() {
    auto source = std::make_shared<OwnedSource>();
    source->history = true;
    ConversationSourceView view;
    view.setSource(source, {"codex", "owned", "a"});
    QSignalSpy errors(&view, &ConversationSourceView::sourceError);
    QTRY_COMPARE(source->commands.size(), size_t(1));
    MaiConversationMessage m;
    m.id = "old";
    m.parts.push_back({"part", MaiConversationPartKind::Text, "old"});
    source->emitEvent(MaiConversationHistoryResult{source->commands.back().requestId, {m}, "repeat", true});
    QTRY_COMPARE(source->commands.size(), size_t(2));
    source->emitEvent(MaiConversationHistoryResult{source->commands.back().requestId, {}, "repeat", true});
    QTRY_COMPARE(errors.size(), 1);
    QCOMPARE(source->commands.size(), size_t(2));
    auto* retry = view.findChild<QPushButton*>("conversationLoadEarlier");
    QVERIFY(retry && !retry->isHidden() && retry->isEnabled());
    retry->click();
    QCOMPARE(source->commands.size(), size_t(3));
    QCOMPARE(std::get<MaiConversationHistoryRead>(source->commands.back().body).cursor, std::string{});
    source->emitEvent(MaiConversationHistoryResult{source->commands.back().requestId, {m}, "more", true});
    QTRY_COMPARE(source->commands.size(), size_t(4));
    source->emitEvent(MaiConversationHistoryResult{source->commands.back().requestId, {m}, {}, false});
    auto next = std::make_shared<OwnedSource>();
    view.setSource(next, {"codex", "owned", "b"});
    QCoreApplication::processEvents();
    QVERIFY(sourceRows(view).isEmpty());
    QVERIFY(next->commands.empty());
}

void ConversationSourceViewTest::foldedHistoryConsumesOneSlotAcrossSourceCursors() {
    auto source = std::make_shared<OwnedSource>();
    source->history = true;
    ConversationSourceView view;
    view.resize(880, 780);
    view.show();
    view.setSource(source, {"codex", "owned", "thread"});
    QTRY_COMPARE(source->commands.size(), size_t(1));
    const auto deliver = [&](int first, int last, std::string next) {
        MaiConversationHistoryResult result{source->commands.back().requestId, {}, next, !next.empty()};
        for (int i = first; i <= last; ++i) {
            MaiConversationMessage m;
            m.id = "history-" + std::to_string(i);
            m.turnId = "turn";
            m.createdMillis = 1700000000000 + i * 1000;
            const bool tool = i >= 4 && i <= 70;
            MaiConversationPart part;
            part.id = m.id;
            part.kind = tool ? MaiConversationPartKind::Tool : MaiConversationPartKind::Text;
            if (tool) {
                part.toolName = i == 5 ? "write_stdin" : "exec_command";
                part.toolState = MaiConversationToolState::Completed;
            } else part.text = m.id;
            m.parts.push_back(part);
            result.messages.push_back(std::move(m));
        }
        source->emitEvent(std::move(result));
    };
    // 39 plain messages + the last member of a run. Its remaining 66
    // members must be available without an extra click or a synthetic cursor.
    deliver(70, 109, "native-A");
    QTRY_COMPARE(source->commands.size(), size_t(2));
    QCOMPARE(std::get<MaiConversationHistoryRead>(source->commands.back().body).cursor, std::string("native-A"));
    deliver(30, 69, "native-B");
    QTRY_COMPARE(source->commands.size(), size_t(3));
    QCOMPARE(std::get<MaiConversationHistoryRead>(source->commands.back().body).cursor, std::string("native-B"));
    deliver(0, 29, {});
    QTRY_VERIFY(view.findChild<QFrame*>("conversationToolRun"));
    auto* toggle = view.findChild<QFrame*>("conversationToolRun")->findChild<QPushButton*>("agentToolGroupDisclosure");
    QVERIFY(toggle);
    QVERIFY(toggle->text().contains("67"));
    QCOMPARE(sourceRows(view).size(), 40);
    if (const auto path = qEnvironmentVariable("MAICHAT_FOLDED_CREATOR_CAPTURE"); !path.isEmpty()) {
        auto* timeline = view.findChild<MarkdownView*>();
        timeline->verticalScrollBar()->setValue(0);
        QTest::qWait(60);
        QVERIFY(view.grab().save(path));
    }
    toggle->click();
    QTRY_COMPARE(sourceRows(view).size(), 106);
    const auto rows = sourceRows(view);
    QCOMPARE(rows.front()->logicalMessageId(), QString("history-4"));
    QCOMPARE(rows.back()->logicalMessageId(), QString("history-109"));
    // Both the initially visible tool and deferred pages omit the time footer.
    for (int i = 0; i < 67; ++i) QVERIFY(!rows.at(i)->findChild<QLabel*>("messageTimeLabel"));
    toggle->click();
    auto* more = view.findChild<QPushButton*>("conversationLoadEarlier");
    QVERIFY(more && more->isHidden());
    auto* timeline = view.findChild<MarkdownView*>();
    auto* bar = timeline->verticalScrollBar();
    bar->setValue(100);
    QTest::qWait(40);
    QCOMPARE(sourceRows(view).size(), 106);
    const QPointF point(timeline->viewport()->rect().center());
    QWheelEvent wheel(point, timeline->viewport()->mapToGlobal(point.toPoint()), QPoint(0, 24), QPoint(0, 24),
                      Qt::NoButton, Qt::NoModifier, Qt::ScrollUpdate, false);
    QApplication::sendEvent(timeline->viewport(), &wheel);
    const auto before = bar->maximum() - bar->value();
    QTRY_COMPARE(sourceRows(view).size(), 110);
    QTRY_VERIFY(qAbs(bar->maximum() - bar->value() - before) <= 2);
    QCOMPARE(sourceRows(view).front()->logicalMessageId(), QString("history-0"));
    // A group is part of its first real message, just as in the IM list.
    QCOMPARE(timeline->orderedWidgets().size(), 110);
    QCOMPARE(toggle->parentWidget()->parentWidget(), timeline->orderedWidgets().at(4));
    QVERIFY(timeline->orderedWidgets().at(4)->property("showMessageDivider").toBool());
    QCOMPARE(source->commands.size(), size_t(3));
    QVERIFY(more->isHidden());
}

void ConversationSourceViewTest::toolRowsOmitTimeButKeepTextTimestamps() {
    auto source = std::make_shared<OwnedSource>();
    ConversationSourceView view;
    view.resize(760, 500);
    view.show();
    view.setSource(source, {"codex", "account", "thread"});
    MaiConversationMessage message;
    message.id = "rename";
    message.turnId = "turn";
    message.createdMillis = 1700000000000;
    message.parts.push_back({"before", MaiConversationPartKind::Text, "正在修改会话名称。"});
    MaiConversationPart part;
    part.kind = MaiConversationPartKind::Tool;
    part.id = "rename-call";
    part.toolName = "session_rename";
    part.toolState = MaiConversationToolState::Running;
    message.parts.push_back(part);
    source->emitEvent(message);
    QTRY_COMPARE(sourceRows(view).size(), 2);
    auto* row = sourceRows(view).at(1);
    const bool runningTime = row->findChild<QLabel*>("messageTimeLabel") != nullptr;
    message.parts.back().toolState = MaiConversationToolState::Completed;
    message.parts.push_back({"after", MaiConversationPartKind::Text, "已将会话改名为「代码茶馆」。"});
    source->emitEvent(message);
    QTRY_COMPARE(sourceRows(view).size(), 3);
    QCoreApplication::processEvents();
    if (const auto path = qEnvironmentVariable("MAICHAT_RENAME_CAPTURE"); !path.isEmpty())
        QVERIFY(view.grab().save(path));
    QVERIFY(!runningTime);
    QVERIFY(!row->findChild<QLabel*>("messageTimeLabel"));
    for (auto* item : {sourceRows(view).front(), sourceRows(view).back()}) {
        auto* body = item->findChild<MarkdownLabel*>("messageMarkdownView");
        QVERIFY(body && !body->property("messageTimestamp").toString().isEmpty());
    }
}

void ConversationSourceViewTest::expandedShellRunKeepsFirstCommandNextToSummary_data() {
    QTest::addColumn<int>("zoom");
    QTest::newRow("normal") << 100;
    QTest::newRow("large") << 150;
}

void ConversationSourceViewTest::expandedShellRunKeepsFirstCommandNextToSummary() {
    QFETCH(int, zoom);
    const auto previousZoom = UiZoom::factor();
    const auto restore = qScopeGuard([previousZoom] { UiZoom::setFactor(previousZoom); });
    UiZoom::setFactor(zoom / 100.);
    auto source = std::make_shared<OwnedSource>();
    source->toolDetails = true;
    ConversationSourceView view;
    view.resize(1960, 1170);
    view.show();
    view.setSource(source, {"owned", "account", "thread"});
    for (int i = 0; i < 12; ++i) {
        MaiConversationMessage m;
        m.id = "run-" + std::to_string(i);
        m.turnId = "turn";
        MaiConversationPart part;
        part.id = m.id;
        part.kind = MaiConversationPartKind::Tool;
        part.toolName = "exec_command";
        part.toolState = MaiConversationToolState::Completed;
        m.parts.push_back(part);
        source->emitEvent(m);
    }
    QTRY_COMPARE(sourceRows(view).size(), 12);
    auto* header = view.findChild<QFrame*>("conversationToolRun");
    QVERIFY(header);
    auto* toggle = header->findChild<QPushButton*>("agentToolGroupDisclosure");
    QVERIFY(toggle);
    toggle->click();
    auto* timeline = view.findChild<MarkdownView*>();
    auto* row = sourceRows(view).front();
    auto* card = row->findChild<RemoteIMToolCardWidget*>();
    QVERIFY(card);
    auto* first = card->disclosureButton();
    timeline->verticalScrollBar()->setValue(0);
    QTRY_VERIFY(first->isVisible());
    first->click();
    QCOMPARE(source->commands.size(), 4u);
    std::string command;
    for (int i = 0; i < 22; ++i)
        command += "print('inspect an owned sample path with a longer argument in the Windows shell')\n";
    // The long unbroken result widens the natural hint while the multiline
    // command needs additional wrapped lines in a narrow viewport.
    for (const auto& op : source->commands) {
        const auto read = std::get<MaiConversationToolRead>(op.body);
        const std::string content = read.field == MaiConversationToolField::Input ? command :
            read.field == MaiConversationToolField::Output ? std::string(12000, 'x') : "";
        source->emitEvent(MaiConversationToolPage{op.requestId, read.messageId, read.partId, read.field,
                                                   content, {}, false});
    }
    QTRY_COMPARE(card->presentation().fields.value(ConversationToolField::Input).text,
                 QString::fromStdString(command));
    QCOMPARE(header->parentWidget(), row);
    QCOMPARE(toggle->property("toolGroupCount").toInt(), 12);
    QLabel* input = nullptr;
    QLabel* output = nullptr;
    for (auto* field : card->findChildren<QLabel*>("remoteAgentToolFieldText")) {
        if (field->property("detailField").toString() == "input") input = field;
        if (field->property("detailField").toString() == "output") output = field;
    }
    QVERIFY(input && output);
    auto* copy = card->findChild<QPushButton*>("hostShellCopy");
    QVERIFY(copy && copy->isVisible() && copy->isEnabled());
    QVERIFY(first->text().contains(QStringLiteral("已运行 print")));
    QVERIFY(!first->text().contains(QLatin1Char('\n')));
    if (QGuiApplication::platformName() == "offscreen") {
        copy->click();
        QCOMPARE(QApplication::clipboard()->text(), QString::fromStdString(command));
    }
    const QString token(12000, 'x');
    QCOMPARE(output->text(), token);
    int narrowHeight = 0;
    for (int width : {1960, 500, 2100}) {
        view.resize(width, 1160);
        timeline->verticalScrollBar()->setValue(0);
        QTRY_VERIFY(row->width() <= width && row->width() > width - UiZoom::s(120));
        QTRY_COMPARE(card->height(), card->heightForWidth(card->width()));
        QTRY_VERIFY(input->height() >= input->heightForWidth(input->width()));
        // Unbroken tokens must wrap visually, without changing the source
        // copied from the field. A single clipped line also fits its own hint.
        QTRY_VERIFY(output->width() <= row->width());
        QTRY_COMPARE(output->height(), output->heightForWidth(output->width()));
        QVERIFY(output->height() > output->fontMetrics().lineSpacing() * 10);
        if (width == 500) narrowHeight = output->height();
        if (width == 2100) QVERIFY(output->height() < narrowHeight);
        output->setSelection(0, token.size());
        QCOMPARE(output->selectedText(), token);
        output->setSelection(0, 0);
        const int gap = first->mapTo(row, QPoint()).y() - toggle->mapTo(row, QPoint()).y() - toggle->height();
        QVERIFY2(gap >= 0 && gap <= UiZoom::s(22), qPrintable(QString::number(gap)));
        if (auto path = qEnvironmentVariable("MAICHAT_GAP_CAPTURE"); !path.isEmpty())
            QVERIFY(view.grab().save(path + QString("-%1-%2.png").arg(zoom).arg(width)));
    }
    toggle->click();
    QVERIFY(!first->isVisibleTo(row));
    toggle->click();
    QTRY_VERIFY(first->isVisibleTo(row));
    QVERIFY(card->isExpanded());
    QCOMPARE(source->commands.size(), 4u);
}

void ConversationSourceViewTest::commentarySeparatesAdjacentToolRuns_data() {
    QTest::addColumn<QString>("backend");
    QTest::newRow("connector") << QString("host-codex");
    QTest::newRow("late-snapshot") << QString("host-codex");
    QTest::newRow("embedded") << QString("codex");
}

void ConversationSourceViewTest::commentarySeparatesAdjacentToolRuns() {
    QFETCH(QString, backend);
    auto source=std::make_shared<OwnedSource>();
    source->toolDetails=true;
    ConversationSourceView view;
    view.resize(960,780);
    view.show();
    view.setSource(source,{backend.toStdString(),"owner","thread"});
    const auto send=[&](int n, const std::string& body = {}) {
        MaiConversationMessage m;
        m.id="step-"+std::to_string(n);
        m.turnId="same-turn";
        m.createdMillis=1700000000000LL+n;
        m.completedMillis=m.createdMillis+100;
        MaiConversationPart part;
        part.id=m.id;
        if (body.empty()) {
            part.kind=MaiConversationPartKind::Tool;
            part.toolName=backend=="host-codex"?"commandExecution":"exec_command";
            part.toolState=MaiConversationToolState::Completed;
            part.text="pwd";
        } else {
            part.kind=MaiConversationPartKind::Text;
            part.text=body;
        }
        m.parts.push_back(part);
        source->emitEvent(m);
    };
    send(1,"先检查剩余空间。");
    send(2); send(3);
    const bool late = QByteArray(QTest::currentDataTag()) == "late-snapshot";
    if (!late) send(4,"接下来核对缓存目录。");
    send(5); send(6); send(7);
    if (late) {
        QTRY_COMPARE(sourceRows(view).size(),6);
        send(4,"接下来核对缓存目录。");
    }
    send(8,"检查已完成，没有修改文件。");
    QTRY_COMPARE(sourceRows(view).size(),8);
    QTRY_COMPARE(view.findChildren<QFrame*>("conversationToolRun").size(),2);
    const auto rows=sourceRows(view);
    for (int n=0;n<8;++n) QCOMPARE(rows[n]->logicalMessageId(),QString("step-%1").arg(n+1));
    QVERIFY(!rows[0]->isHidden() && !rows[3]->isHidden() && !rows[7]->isHidden());
    QVERIFY(rows[1]->findChild<QFrame*>("conversationToolRun"));
    QVERIFY(rows[4]->findChild<QFrame*>("conversationToolRun"));
    auto* first=rows[1]->findChild<QFrame*>("conversationToolRun")->findChild<QPushButton*>("agentToolGroupDisclosure");
    auto* second=rows[4]->findChild<QFrame*>("conversationToolRun")->findChild<QPushButton*>("agentToolGroupDisclosure");
    QVERIFY(first && second);
    QCOMPARE(first->property("toolGroupCount").toInt(),2);
    QCOMPARE(second->property("toolGroupCount").toInt(),3);
    if (const auto path=qEnvironmentVariable("MAICHAT_STEP_CAPTURE"); !path.isEmpty()) {
        QTest::qWait(200);
        QVERIFY(view.grab().save(path+"/"+backend+".png"));
    }
    first->click();
    QTRY_VERIFY(!rows[2]->isHidden());
    QVERIFY(rows[5]->isHidden() && rows[6]->isHidden());
}

void ConversationSourceViewTest::adjacentNativeToolsKeepOriginalOwnersAndDisclosure() {
    auto source = std::make_shared<OwnedSource>();
    source->toolDetails = true;
    source->approvals = true;
    ConversationSourceView view;
    view.resize(900, 850);
    view.show();
    view.setSource(source, {"owned", "account", "thread"});
    for (int i = 0; i < 7; ++i) {
        MaiConversationMessage m;
        m.id = "command-" + std::to_string(i);
        m.turnId = i < 6 ? "turn-A" : "turn-B";
        MaiConversationPart part;
        part.id = m.id;
        part.kind = MaiConversationPartKind::Tool;
        part.toolName = i == 4 ? "write_stdin" : "exec_command";
        part.durationMillis = 125;
        part.exitCode = 0;
        part.toolState = MaiConversationToolState::Completed;
        m.parts.push_back(part);
        source->emitEvent(m);
    }
    QTRY_COMPARE(sourceRows(view).size(), 7);
    auto* header = view.findChild<QFrame*>("conversationToolRun");
    QVERIFY(header);
    auto* toggle = header->findChild<QPushButton*>("agentToolGroupDisclosure");
    QVERIFY(toggle);
    QCOMPARE(toggle->text(), QStringLiteral("⌘  Shell 执行 6 次 · 已完成"));
    auto rows = sourceRows(view);
    QVERIFY(rows[2]->isHidden());
    QVERIFY(!rows[6]->isHidden());
    toggle->click();
    QTRY_VERIFY(!rows[2]->isHidden());
    auto* card = rows[2]->findChild<RemoteIMToolCardWidget*>();
    QVERIFY(card);
    QCOMPARE(card->disclosureButton()->text(), QStringLiteral("⌘  Shell · 已完成"));
    QVERIFY(source->commands.empty());
    card->disclosureButton()->click();
    QCOMPARE(source->commands.size(), std::size_t(4));
    QSet<int> fields;
    for (const auto& command : source->commands) {
        const auto read = std::get<MaiConversationToolRead>(command.body);
        QCOMPARE(read.messageId, std::string("command-2"));
        QCOMPARE(read.turnId, std::string("turn-A"));
        fields.insert(int(read.field));
        const auto content = read.field == MaiConversationToolField::Input ? "printf owned" :
            read.field == MaiConversationToolField::WorkingDirectory ? "/owned/workspace" :
            read.field == MaiConversationToolField::Output ? "owned result" : "";
        source->emitEvent(MaiConversationToolPage{command.requestId, read.messageId, read.partId, read.field, content, {}, false});
    }
    QCOMPARE(fields.size(), 4);
    QTRY_COMPARE(card->presentation().fields.value(ConversationToolField::Output).text, QString("owned result"));
    QCOMPARE(card->presentation().fields.value(ConversationToolField::WorkingDirectory).text, QString("/owned/workspace"));
    QVERIFY(!card->presentation().fields.value(ConversationToolField::Error).visible);
    auto* metadata = card->findChild<QLabel*>("hostShellStatus");
    QVERIFY(metadata && metadata->isVisibleTo(card));
    QCOMPARE(metadata->text(), QStringLiteral("0.13 秒 · 退出码 0    ✓ 成功"));
    QCOMPARE(card->findChild<QWidget*>("remoteAgentToolFields")->toolTip(), QStringLiteral("/owned/workspace"));
    if (const auto path = qEnvironmentVariable("MAICHAT_SOURCE_TOOL_CAPTURE"); !path.isEmpty()) {
        QCoreApplication::processEvents();
        QVERIFY(view.grab().save(path));
    }
    toggle->click();
    QTRY_VERIFY(rows[2]->isHidden());
    MaiConversationApproval approval;
    approval.permissionId = "live-original";
    approval.messageId = approval.partId = "command-2";
    approval.choices.push_back({"one", "Allow", MaiConversationPermissionChoiceKind::Approve});
    source->emitEvent(approval);
    QTRY_VERIFY(!rows[2]->isHidden());
    QVERIFY(rows[2]->findChild<QPushButton*>("approvalApproveOnceButton"));
    source->emitEvent(MaiConversationApprovalRemoved{approval.permissionId});
    QTRY_VERIFY(rows[2]->isHidden());
    QCOMPARE(source->commands.size(), std::size_t(4));
}

void ConversationSourceViewTest::permissionSelectionIsDirectAndScoped() {
    using Policy = MaiConversationPermissionPolicy;
    auto source = std::make_shared<OwnedSource>();
    source->settings = true;
    ConversationSourceView view;
    view.resize(900, 700);
    view.show();
    view.setSource(source, {"owned", "account", "thread"});
    auto* picker = view.findChild<QPushButton*>("conversationPolicyPicker");
    auto* more = view.findChild<QPushButton*>("conversationSourceMore");
    auto* full = view.findChild<QPushButton*>("conversationPolicyOption-full");
    auto* ask = view.findChild<QPushButton*>("conversationPolicyOption-ask");
    auto* send = view.findChild<QPushButton*>("conversationSourceSend");
    auto* editor = view.findChild<ComposerTextEdit*>("conversationSourceComposer");
    QVERIFY(picker && more && full && ask && send && editor);
    source->emitEvent(MaiConversationPermissionState{"initial", Policy::Ask});
    QTRY_VERIFY(picker->isEnabled() && more->isEnabled() && ask->isChecked());
    editor->setPlainText("draft");
    more->click();
    picker->click();
    QVERIFY(!view.findChild<QWidget*>("conversationPolicyWarning"));
    QVERIFY(!view.findChild<QWidget*>("conversationPolicyConfirm"));
    full->click();
    QVERIFY(!full->isVisible() && !full->isChecked());
    QCOMPARE(source->commands.size(), std::size_t(1));
    const auto id = source->commands.back().requestId;
    QVERIFY(std::get<MaiConversationPermissionSelect>(source->commands.back().body).policy == Policy::FullAccess);
    QVERIFY(ask->isChecked() && !send->isEnabled() && !more->isEnabled());
    source->emitEvent(MaiConversationPermissionState{"old", Policy::FullAccess});
    QCoreApplication::processEvents();
    QVERIFY(!send->isEnabled() && !full->isChecked());
    source->emitEvent(MaiConversationFailure{id, "rejected", ""});
    QTRY_VERIFY(send->isEnabled() && ask->isChecked());
    auto* status = view.findChild<QLabel*>("conversationSourceStatus");
    QVERIFY(status && !status->text().isEmpty());
    more->click();
    picker->click();
    auto* assisted = view.findChild<QPushButton*>("conversationPolicyOption-assisted");
    QVERIFY(assisted && assisted->isVisible());
    assisted->click();
    source->emitEvent(MaiConversationPermissionState{source->commands.back().requestId, Policy::Assisted});
    QTRY_VERIFY(assisted->isChecked() && send->isEnabled());
    QVERIFY(status->text().isEmpty());
    QCOMPARE(editor->toPlainText(), QString("draft"));
    source->emitEvent(MaiConversationActivity{"turn", true});
    QTRY_VERIFY(!picker->isEnabled());
    source->emitEvent(MaiConversationActivity{"turn", false});
    QTRY_VERIFY(picker->isEnabled());
    more->click();
    picker->click();
    full->click();
    auto stale = source->handler;
    const auto scope = source->scope;
    view.setSource(std::make_shared<OwnedSource>(), {"owned", "other", "thread"});
    stale({scope, 100, MaiConversationPermissionState{"stale", Policy::FullAccess}});
    QCoreApplication::processEvents();
    full->click(); // A hidden option cannot send to the replacement source.
    QVERIFY(picker->isHidden() && !picker->isEnabled() && !full->isChecked());
    QCOMPARE(source->commands.size(), std::size_t(3));
}

void ConversationSourceViewTest::modelSelectionWaitsForOriginalStateAndKeepsTheDraftAndBody() {
    auto source = std::make_shared<OwnedSource>();
    source->models = true;
    ConversationSourceView view;
    view.resize(900, 700);
    view.show();
    view.setSource(source, {"owned", "account", "thread"});
    auto* model = view.findChild<QPushButton*>("conversationModelPicker");
    auto* effort = view.findChild<QPushButton*>("conversationEffortPicker");
    auto* editor = view.findChild<ComposerTextEdit*>("conversationSourceComposer");
    auto* send = view.findChild<QPushButton*>("conversationSourceSend");
    QVERIFY(model && effort && editor && send);
    MaiConversationMessage message;
    message.id = "owned-body";
    message.parts.push_back({"owned-text", MaiConversationPartKind::Text, "Owned stable body"});
    source->emitEvent(message);
    QTRY_COMPARE(sourceRows(view).size(), qsizetype(1));
    QPointer<ConversationMessageView> row = sourceRows(view).front();
    MaiConversationModelState state{"initial",
                                    "owned-model-one",
                                    "high",
                                    {{"owned-model-one", {"low", "high"}}, {"owned-model-two", {"low", "high"}}}};
    source->emitEvent(state);
    QTRY_VERIFY(model->isEnabled());
    editor->setPlainText("Owned draft survives selection");
    auto* head = view.findChild<QWidget*>("conversationSourceHeader");
    QVERIFY(head);
    QCOMPARE(head->height(), UiZoom::s(54));
    QVERIFY(!send->icon().isNull());
    QVERIFY(view.findChild<QSplitter*>("conversationSourceSplitter"));
    const auto choose = [&] {
        auto* more = view.findChild<QPushButton*>("conversationSourceMore");
        QVERIFY(more && more->isVisible());
        more->click();
        model->click();
        auto* target = view.findChild<QPushButton*>("conversationModelOption-owned-model-two");
        QVERIFY(target && target->isVisible());
        target->click();
    };
    choose();
    QCOMPARE(source->commands.size(), std::size_t(1));
    const auto first = source->commands.back().requestId;
    QCOMPARE(std::get<MaiConversationModelSelect>(source->commands.back().body).modelId,
             std::string("owned-model-two"));
    QCOMPARE(model->property("selectedValue").toString(), QString("owned-model-one"));
    QVERIFY(!model->isEnabled() && !send->isEnabled());
    source->emitEvent(state);  // Earlier observation cannot complete this action.
    QCoreApplication::processEvents();
    QVERIFY(!model->isEnabled());
    source->emitEvent(MaiConversationFailure{first, "owned-selection-rejected", "Owned rejection"});
    QTRY_VERIFY(model->isEnabled());
    QCOMPARE(model->property("selectedValue").toString(), QString("owned-model-one"));
    choose();
    state.requestId = source->commands.back().requestId;
    state.modelId = "owned-model-two";
    state.effort = "low";
    source->emitEvent(state);
    QTRY_VERIFY(model->isEnabled());
    QCOMPARE(model->property("selectedValue").toString(), QString("owned-model-two"));
    QCOMPARE(effort->property("selectedValue").toString(), QString("low"));
    QCOMPARE(editor->toPlainText(), QString("Owned draft survives selection"));
    QCOMPARE(sourceRows(view).front(), row.data());
    source->emitEvent(MaiConversationActivity{"owned-turn", true});
    QTRY_VERIFY(!model->isEnabled());
    source->emitEvent(MaiConversationActivity{"owned-turn", false});
    QTRY_VERIFY(model->isEnabled());
}
void ConversationSourceViewTest::selectedPageSurvivesFourInactivePageAdmission() {
    ConversationSourceView view;
    view.resize(800, 600);
    view.show();
    std::vector<std::shared_ptr<OwnedSource>> sources;
    QList<QPointer<ConversationMessageView>> rows;
    for (int index = 0; index < 5; ++index) {
        auto source = std::make_shared<OwnedSource>();
        sources.push_back(source);
        const auto id = QString("owned-page-%1").arg(index).toStdString();
        view.setSource(source, {"owned", "one-account", id});
        MaiConversationMessage message;
        message.id = id;
        message.parts.push_back({"original-part", MaiConversationPartKind::Text, "Owned small cached context"});
        source->emitEvent(message);
        QTRY_COMPARE(sourceRows(view).size(), qsizetype(1));
        rows.append(sourceRows(view).front());
    }
    // E plus four tiny inactive pages A..D fit the budget. A must be taken
    // out of the inactive set before admitting E, preserving its exact widget.
    QVERIFY(rows.front());
    const auto oldLease = rows.front()->actionLease();
    QVERIFY(!oldLease());
    view.setSource(sources.front(), {"owned", "one-account", "owned-page-0"});
    QVERIFY2(rows.front(), "Requested page was evicted just before its restoration");
    QCOMPARE(sourceRows(view).size(), qsizetype(1));
    QCOMPARE(sourceRows(view).front(), rows.front().data());
    QVERIFY(!oldLease());
    QVERIFY(rows.front()->actionLease()());

    // A sixth conversation must still evict the oldest inactive page B,
    // rather than widening the four-page count limit to hide the regression.
    auto sixth = std::make_shared<OwnedSource>();
    view.setSource(sixth, {"owned", "one-account", "owned-page-5"});
    QVERIFY(rows.front());
    QVERIFY(!rows[1]);
    for (int index = 2; index < rows.size(); ++index) QVERIFY(rows[index]);
}

void ConversationSourceViewTest::retainedPageMergesMissingTailAfterToolsBeforeLiveReply() {
    auto source = std::make_shared<OwnedSource>();
    source->history = true;
    ConversationSourceView view;
    view.resize(850, 780);
    view.show();
    auto make = [](std::string id, bool tool = false) {
        MaiConversationMessage m;
        m.id = id;
        m.turnId = "turn";
        m.parts.push_back({id, tool ? MaiConversationPartKind::Tool : MaiConversationPartKind::Text, id});
        if (tool) {
            m.parts.back().toolName = "exec_command";
            m.parts.back().toolState = MaiConversationToolState::Completed;
        }
        return m;
    };
    const MaiConversationIdentity scope{"codex", "owned", "room"};
    view.setSource(source, scope);
    QTRY_COMPARE(source->commands.size(), size_t(1));
    const auto intro = make("intro");
    const auto shell = make("shell", true);
    const auto second = make("second", true);
    const auto third = make("third", true);
    source->emitEvent(MaiConversationHistoryResult{source->commands.back().requestId,
                                                  {intro, shell, second, third}, {}, false});
    QTRY_COMPARE(sourceRows(view).size(), 2);
    const auto* original = sourceRows(view).front();
    view.setSource(std::make_shared<OwnedSource>(), {"codex", "owned", "other"});
    view.setSource(source, scope);
    QTRY_COMPARE(source->commands.size(), size_t(2));
    // The owner finished while this page was retained. A new push beats the
    // history response, which contains both old rows and previously unseen ones.
    source->emitEvent(make("next"));
    source->emitEvent(MaiConversationHistoryResult{source->commands.back().requestId,
        {intro, shell, second, third, make("progress"), make("next-shell", true), make("final")}, {}, false});
    QTRY_COMPARE(sourceRows(view).size(), 6);
    QStringList ids;
    for (auto* row : sourceRows(view)) ids.append(row->logicalMessageId());
    QCOMPARE(ids, QStringList({"intro", "shell", "progress", "next-shell", "final", "next"}));
    QCOMPARE(sourceRows(view).front(), original);
    QVERIFY(sourceRows(view)[4]->isVisible());
    if (const auto shot = qEnvironmentVariable("MAICHAT_RESTORED_TAIL_SHOT"); !shot.isEmpty())
        QVERIFY(view.grab().save(shot));
}

void ConversationSourceViewTest::localComposerHasNoDefaultHint() {
    ConversationSourceView view;
    view.resize(900, 650);
    view.show();
    auto* editor = view.findChild<ComposerTextEdit*>("conversationSourceComposer");
    QVERIFY(editor);
    for (const auto* backend : {"codex", "host-codex"}) {
        view.setSource(std::make_shared<OwnedSource>(), {backend, "owned", "thread"});
        editor->setFocus();
        QCoreApplication::processEvents();
        if (const auto prefix = qEnvironmentVariable("MAICHAT_COMPOSER_CHECK"); !prefix.isEmpty())
            QVERIFY(view.grab().save(prefix + backend + ".png"));
        QVERIFY(editor->placeholderText().isEmpty());
    }
}

void ConversationSourceViewTest::retainedPageKeepsBodyAndScrollButExpiresOldActionLeases() {
    auto a = std::make_shared<OwnedSource>(), b = std::make_shared<OwnedSource>();
    ConversationSourceView view;
    view.resize(800, 600);
    view.show();
    view.setSource(a, {"owned", "account", "A"});
    MaiConversationMessage message;
    message.id = "original-long-body";
    message.parts.push_back({"original-part", MaiConversationPartKind::Text,
                             QString("Owned retained body\n\n").repeated(80).toStdString()});
    a->emitEvent(message);
    QTRY_COMPARE(sourceRows(view).size(), qsizetype(1));
    auto* row = sourceRows(view).front();
    auto* body = row->findChild<MarkdownLabel*>("messageMarkdownView");
    QVERIFY(body);
    body->selectAll();
    QVERIFY(body->hasSelection());
    const auto selected = body->selectedText();
    auto* timeline = view.findChild<MarkdownView*>();
    QTRY_VERIFY(timeline->verticalScrollBar()->maximum() > 250);
    timeline->verticalScrollBar()->setValue(180);
    const auto position = timeline->verticalScrollBar()->value();
    const auto oldLease = row->actionLease();
    QVERIFY(oldLease());
    view.setSource(b, {"owned", "account", "B"});
    QVERIFY(!oldLease());
    QVERIFY(row->isHidden());
    QCOMPARE(sourceRows(view).size(), qsizetype(0));
    view.setSource(a, {"owned", "account", "A"});
    QCOMPARE(sourceRows(view).size(), qsizetype(1));
    QCOMPARE(sourceRows(view).front(), row);
    QCOMPARE(row->findChild<MarkdownLabel*>("messageMarkdownView"), body);
    QVERIFY(!oldLease());
    QVERIFY(row->actionLease()());
    QCOMPARE(body->selectedText(), selected);
    QTRY_COMPARE(timeline->verticalScrollBar()->value(), position);
    const auto current = row->actionLease();
    view.setSource(b, {"owned", "another-account", "B"});
    QVERIFY(!current());
    QCOMPARE(sourceRows(view).size(), qsizetype(0));
}
void ConversationSourceViewTest::toolDetailsReadOnlyOnRequestAndRejectLateOrWrongTargets() {
    auto source = std::make_shared<OwnedSource>();
    source->toolDetails = true;
    ConversationSourceView view;
    view.resize(900, 700);
    view.show();
    view.setSource(source, {"owned", "account", "thread"});
    MaiConversationMessage message;
    message.id = "original-tool";
    message.turnId = "original-turn";
    MaiConversationPart part;
    part.id = message.id;
    part.kind = MaiConversationPartKind::Tool;
    part.toolName = "exec_command";
    part.toolState = MaiConversationToolState::Running;
    message.parts.push_back(part);
    source->emitEvent(message);
    QTRY_COMPARE(sourceRows(view).size(), qsizetype(1));
    auto* card = view.findChild<RemoteIMToolCardWidget*>();
    QVERIFY(card && card->fieldRequested);
    QCOMPARE(source->commands.size(), std::size_t(0));
    card->setExpanded(true);
    QCOMPARE(source->commands.size(), std::size_t(0));
    card->fieldRequested({"original-tool", "original-tool", ConversationToolField::Output});
    QCOMPARE(source->commands.size(), std::size_t(1));
    const auto read = std::get<MaiConversationToolRead>(source->commands.back().body);
    QCOMPARE(read.turnId, message.turnId);
    QCOMPARE(read.cursor, std::string());
    const auto first = source->commands.back().requestId;
    source->emitEvent(MaiConversationToolPage{
        first, "wrong-tool", "wrong-tool", MaiConversationToolField::Output, "Wrong", {}, false});
    QCoreApplication::processEvents();
    QVERIFY(card->presentation().fields[ConversationToolField::Output].text.isEmpty());
    source->emitEvent(MaiConversationToolPage{first, message.id, part.id, MaiConversationToolField::Output,
                                              "Owned first", "original-cursor", true});
    QTRY_COMPARE(card->presentation().fields[ConversationToolField::Output].text, QString("Owned first"));
    card->fieldRequested({"original-tool", "original-tool", ConversationToolField::Output});
    QCOMPARE(source->commands.size(), std::size_t(2));
    QCOMPARE(std::get<MaiConversationToolRead>(source->commands.back().body).cursor, std::string("original-cursor"));
    const auto late = source->commands.back().requestId;
    message.parts.front().toolState = MaiConversationToolState::Completed;
    source->emitEvent(message);
    QTRY_VERIFY(card->presentation().fields[ConversationToolField::Output].text.isEmpty());
    source->emitEvent(
        MaiConversationToolPage{late, message.id, part.id, MaiConversationToolField::Output, "Stale", {}, false});
    QCoreApplication::processEvents();
    QVERIFY(card->presentation().fields[ConversationToolField::Output].text.isEmpty());
    QCOMPARE(view.findChild<RemoteIMToolCardWidget*>(), card);
    view.setSource(std::make_shared<OwnedSource>(), {"owned", "account", "other"});
    // The card callback itself is owned by the destroyed card; its captured row
    // may not be invoked. Source-scoped delayed pages are tested through events.
    source->emitEvent(
        MaiConversationToolPage{late, message.id, part.id, MaiConversationToolField::Output, "Old source", {}, false});
    QCoreApplication::processEvents();
    QTRY_COMPARE(sourceRows(view).size(), qsizetype(0));
}
void ConversationSourceViewTest::connectorSearchHasNoEmptyShellFields() {
    auto source = std::make_shared<OwnedSource>();
    source->toolDetails = true;
    ConversationSourceView view;
    view.resize(800, 600);
    view.show();
    view.setSource(source, {"host-codex", "local-owner", "thread"});
    for (int i = 0; i < 2; ++i) {
        MaiConversationMessage m;
        m.id = "search-" + std::to_string(i);
        m.turnId = "turn";
        MaiConversationPart part;
        part.id = m.id;
        part.kind = MaiConversationPartKind::Tool;
        part.toolName = "webSearch";
        part.toolState = MaiConversationToolState::Running;
        part.text = i == 0 ? "Codex Automations" : "Codex 定时任务";
        m.parts.push_back(part);
        source->emitEvent(m);
        m.parts.front().toolState = MaiConversationToolState::Completed;
        source->emitEvent(m);
    }
    QTRY_COMPARE(sourceRows(view).size(), 2);
    auto* group = view.findChild<QFrame*>("conversationToolRun");
    QVERIFY(group);
    auto* toggle = group->findChild<QPushButton*>("agentToolGroupDisclosure");
    QVERIFY(toggle);
    QVERIFY(!toggle->text().contains("内置"));
    QVERIFY(toggle->text().contains("工具调用 2 次"));
    toggle->click();
    for (auto* row : sourceRows(view)) {
        auto* card = row->findChild<RemoteIMToolCardWidget*>();
        QVERIFY(card);
        QTRY_VERIFY(card->disclosureButton()->isVisible());
        card->disclosureButton()->click();
        QTRY_VERIFY(card->isExpanded());
        for (auto* field : card->findChildren<QLabel*>("remoteAgentToolFieldText"))
            QVERIFY(!field->isVisible());
        bool found = false;
        for (auto* label : card->findChildren<QLabel*>())
            if (label->isVisible() && label->text().startsWith("Codex ")) found = true;
        QVERIFY(found);
    }
    QVERIFY(source->commands.empty());
    if (const auto capture = qEnvironmentVariable("MAICHAT_CAPTURE_CONNECTOR"); !capture.isEmpty()) {
        QCoreApplication::processEvents();
        QVERIFY(view.grab().save(capture + "/search.png"));
    }
}

void ConversationSourceViewTest::stopWaitsForPrompt_data() {
    runningInputEcho_data();
}

void ConversationSourceViewTest::stopWaitsForPrompt() {
    QFETCH(QString, backend);
    auto source = std::make_shared<OwnedSource>();
    ConversationSourceView view;
    view.resize(820, 560);
    view.show();
    view.setSource(source, {backend.toStdString(), "owner", "thread"});
    if (backend == "host-codex") view.enableConnectorCommands({});
    auto* terminal = view.findChild<QPushButton*>("connectorCommandButton");
    QVERIFY(terminal && terminal->isVisible() && !terminal->icon().pixmap(terminal->iconSize()).isNull());
    auto* editor = view.findChild<ComposerTextEdit*>("conversationSourceComposer");
    auto* timeline = view.findChild<MarkdownView*>();
    QPushButton* stop = nullptr;
    for (auto* button : view.findChildren<QPushButton*>())
        if (button->accessibleName() == QStringLiteral("停止当前任务")) stop = button;
    QVERIFY(editor && timeline && stop);
    for (int i = 0; i < 14; ++i) {
        MaiConversationMessage previous;
        previous.id = "previous-" + std::to_string(i);
        previous.turnId = "previous";
        previous.parts.push_back({"text", MaiConversationPartKind::Text, "Earlier answer"});
        source->emitEvent(previous);
    }
    QTRY_COMPARE(sourceRows(view).size(), 14);
    timeline->verticalScrollBar()->setValue(0);
    QVERIFY(!timeline->isAtBottom());
    // Assert at the Show event, not just in a grab after the input handler
    // returns: the latter can hide a premature toolbar update.
    struct StopObserver final : QObject {
        MarkdownView* timeline = nullptr;
        bool mountedAtShow = false;
        bool eventFilter(QObject*, QEvent* event) override {
            if (event->type() == QEvent::Show) {
                const auto rows = sourceRows(*timeline->parentWidget());
                mountedAtShow = rows.size() == 15 && rows.last()->isVisible() && timeline->isAtBottom();
            }
            return false;
        }
    } observer;
    observer.timeline = timeline;
    auto* primary = view.findChild<QPushButton*>("conversationSourceSend");
    QVERIFY(primary);
    const bool connector = backend == "host-codex";
    stop->installEventFilter(&observer);
    const auto prompt = QStringLiteral("请检查最新一条消息。");
    editor->setPlainText(prompt);
    QTest::keyClick(editor, Qt::Key_Return);
    QCOMPARE(source->commands.size(), std::size_t(1));
    QCOMPARE(sourceRows(view).size(), 15);
    QVERIFY(timeline->isAtBottom());
    const auto capture = qEnvironmentVariable("MAICHAT_ECHO_CAPTURE");
    if (!capture.isEmpty()) QVERIFY(view.grab().save(capture + "/pending-" + backend + ".png"));
    // Pending dispatch is not a running task. Delay both admission and body.
    QVERIFY(stop->isHidden() && !stop->isEnabled());
    const auto request = source->commands.back().requestId;
    source->emitEvent(MaiConversationActivity{"current", true});
    source->emitEvent(MaiConversationInputReceipt{request, "user"});
    if (connector) {
        QTRY_COMPARE(primary->accessibleName(), QStringLiteral("停止当前任务"));
        QVERIFY(primary->isVisible() && primary->isEnabled());
        QVERIFY(!stop->isVisible());
        QVERIFY(primary->x() > editor->width() / 2);
    } else {
        QTRY_VERIFY(stop->isVisible() && stop->isEnabled());
        QVERIFY(observer.mountedAtShow);
    }
    QVERIFY(timeline->isAtBottom());
    auto* preview = sourceRows(view).last();
    QVERIFY(preview->isVisible() && timeline->viewport()->rect().intersects(preview->geometry()));
    if (!capture.isEmpty()) QVERIFY(view.grab().save(capture + "/running-" + backend + ".png"));
    MaiConversationMessage message;
    message.id = "user";
    message.turnId = "current";
    message.role = MaiConversationRole::User;
    message.direction = MaiConversationDirection::Outgoing;
    message.parts.push_back({"text", MaiConversationPartKind::Text, prompt.toStdString()});
    source->emitEvent(message);
    QTRY_VERIFY(timeline->contains("creator-turn-notice"));
    QCOMPARE(sourceRows(view).size(), 15);
    if (connector) {
        editor->setPlainText("保留草稿");
        primary->click();
        QVERIFY(std::holds_alternative<MaiConversationInterrupt>(source->commands.back().body));
        QCOMPARE(editor->toPlainText(), QStringLiteral("保留草稿"));
    } else QVERIFY(stop->isVisible());
    source->emitEvent(MaiConversationTurnOutcome{"current", MaiConversationTurnState::Completed});
    QTRY_VERIFY(stop->isHidden() && !stop->isEnabled());
    QTRY_COMPARE(primary->accessibleName(), QStringLiteral("发送消息"));
    QCOMPARE(primary->isEnabled(),connector);
}

void ConversationSourceViewTest::runningInputEcho_data() {
    QTest::addColumn<QString>("backend");
    QTest::newRow("creator") << QString("codex");
    QTest::newRow("connector") << QString("host-codex");
}

void ConversationSourceViewTest::runningInputEcho() {
    QFETCH(QString, backend);
    auto source = std::make_shared<OwnedSource>();
    ConversationSourceView view;
    view.resize(820, 560);
    view.show();
    view.setSource(source, {backend.toStdString(), "owner", "thread"});
    auto* editor = view.findChild<ComposerTextEdit*>("conversationSourceComposer");
    auto* send = view.findChild<QPushButton*>("conversationSourceSend");
    QVERIFY(editor && send);
    MaiConversationMessage body;
    body.id = "progress";
    body.turnId = "ongoing";
    body.parts.push_back({"text", MaiConversationPartKind::Text, "正在检查代码。"});
    source->emitEvent(body);
    source->emitEvent(MaiConversationActivity{"ongoing",true});
    QTRY_VERIFY(view.findChild<QLabel*>("agentThinkingCard"));
    const auto prompt = QStringLiteral("请同时检查连接器。");
    editor->setPlainText(prompt);
    QTRY_VERIFY(send->isEnabled());
    for (int i = 0; i < 3; ++i) QTest::keyClick(editor, Qt::Key_Return);
    QCOMPARE(source->commands.size(), std::size_t(1));
    const auto request = source->commands.front().requestId;
    // No source response yet. The footer must remain after the new user row.
    QCOMPARE(sourceRows(view).size(), qsizetype(2));
    QVERIFY(editor->toPlainText().isEmpty());
    const auto timeline = view.findChild<MarkdownView*>();
    QVERIFY(timeline);
    QCOMPARE(timeline->orderedWidgets().last()->objectName(), QString("agentThinkingCard"));
    auto* preview = sourceRows(view).last()->findChild<MarkdownLabel*>("messageMarkdownView");
    QVERIFY(preview);
    QCOMPARE(preview->markdown(), prompt);
    const auto timestamp = preview->property("messageTimestamp").toString();
    QVERIFY(QTime::fromString(timestamp, "HH:mm").isValid());
    const auto capture = qEnvironmentVariable("MAICHAT_ECHO_CAPTURE");
    if (!capture.isEmpty()) {
        QCoreApplication::processEvents();
        QVERIFY(view.grab().save(capture + "/" + backend + ".png"));
    }
    // Admission can precede the user item. A repeated draft is still new input.
    editor->setPlainText(prompt);
    QTest::keyClick(editor, Qt::Key_Return);
    QCOMPARE(source->commands.size(), std::size_t(1));
    QCOMPARE(editor->toPlainText(), prompt);
    auto* notice = view.findChild<QLabel*>("conversationSourceStatus");
    QVERIFY(notice && notice->isVisible());
    source->emitEvent(MaiConversationInputTurn{request,"ongoing"});
    source->emitEvent(MaiConversationInputReceipt{request,"actual"});
    // Stop is already enabled during a pending follow-up. Wait for admission.
    QTRY_VERIFY(notice->isHidden());
    QVERIFY(send->isEnabled());
    QCOMPARE(sourceRows(view).size(), qsizetype(2));
    QCOMPARE(preview->property("messageTimestamp").toString(), timestamp);
    QCOMPARE(editor->toPlainText(), prompt);
    MaiConversationMessage confirmed;
    confirmed.id = "actual";
    confirmed.turnId = "ongoing";
    confirmed.role = MaiConversationRole::User;
    confirmed.direction = MaiConversationDirection::Outgoing;
    confirmed.delivery = MaiConversationDelivery::Sent;
    confirmed.parts.push_back({"user", MaiConversationPartKind::Text, prompt.toStdString()});
    source->emitEvent(confirmed);
    source->emitEvent(confirmed);
    QTRY_COMPARE(sourceRows(view).last()->logicalMessageId(), QString("actual"));
    QCOMPARE(sourceRows(view).size(), qsizetype(2));
    QCOMPARE(timeline->orderedWidgets().last()->objectName(), QString("agentThinkingCard"));
    QTest::keyClick(editor, Qt::Key_Return);
    QCOMPARE(source->commands.size(), std::size_t(2));
    QCOMPARE(sourceRows(view).size(), qsizetype(3));
    source->emitEvent(MaiConversationFailure{source->commands.back().requestId,"send_failed",{}});
    QTRY_COMPARE(sourceRows(view).size(), qsizetype(2));
    QCOMPARE(editor->toPlainText(), prompt);
}

void ConversationSourceViewTest::connectorEchoesBeforeReceipt() {
    auto source = std::make_shared<OwnedSource>();
    ConversationSourceView view;
    view.resize(800, 540);
    view.show();
    view.setSource(source, {"host-codex", "local-owner", "thread"});
    auto* editor = view.findChild<ComposerTextEdit*>("conversationSourceComposer");
    auto* send = view.findChild<QPushButton*>("conversationSourceSend");
    QVERIFY(editor && send);
    editor->setPlainText("当前工作目录是？");
    QTRY_VERIFY(send->isEnabled());
    QTest::keyClick(editor, Qt::Key_Return);
    QCOMPARE(source->commands.size(), std::size_t(1));
    const auto request = source->commands.front().requestId;
    QVERIFY(editor->toPlainText().isEmpty());
    QCOMPARE(sourceRows(view).size(), qsizetype(1));
    // No host event of any kind has been received yet.
    if (const auto capture = qEnvironmentVariable("MAICHAT_CAPTURE_CONNECTOR"); !capture.isEmpty()) {
        QCoreApplication::processEvents();
        QVERIFY(view.grab().save(capture + "/sending.png"));
    }
    QVERIFY(!send->isEnabled());
    editor->setPlainText("next draft");
    source->emitEvent(MaiConversationInputTurn{request, "turn"});
    source->emitEvent(MaiConversationInputReceipt{"unrelated", "wrong"});
    QCoreApplication::processEvents();
    QCOMPARE(sourceRows(view).size(), qsizetype(1));
    MaiConversationMessage prompt;
    prompt.id = "turn/user";
    prompt.turnId = "turn";
    prompt.role = MaiConversationRole::User;
    prompt.direction = MaiConversationDirection::Outgoing;
    prompt.delivery = MaiConversationDelivery::Sent;
    prompt.parts.push_back({"user", MaiConversationPartKind::Text, "当前工作目录是？"});
    source->emitEvent(prompt);
    source->emitEvent(MaiConversationInputReceipt{request, prompt.id});
    source->emitEvent(prompt);
    QTRY_COMPARE(sourceRows(view).front()->logicalMessageId(), QString("turn/user"));
    QCOMPARE(sourceRows(view).size(), qsizetype(1));
    QCOMPARE(editor->toPlainText(), QString("next draft"));
    // Completion between press and release must not send the next draft.
    QTRY_COMPARE(send->accessibleName(), QStringLiteral("停止当前任务"));
    QTest::mousePress(send, Qt::LeftButton);
    source->emitEvent(MaiConversationTurnOutcome{"turn", MaiConversationTurnState::Completed});
    QTRY_COMPARE(send->accessibleName(), QStringLiteral("发送消息"));
    QTest::mouseRelease(send, Qt::LeftButton);
    QCOMPARE(source->commands.size(), std::size_t(1));
    QCOMPARE(editor->toPlainText(), QString("next draft"));
    QVERIFY(send->isEnabled());
    send->click();
    QCOMPARE(sourceRows(view).size(), qsizetype(2));
    source->emitEvent(MaiConversationFailure{source->commands.back().requestId, "send_failed", {}});
    QTRY_COMPARE(sourceRows(view).size(), qsizetype(1));
    QCOMPARE(editor->toPlainText(), QString("next draft"));
    // Switching away must not retain the provisional row or dispatch it again.
    QTRY_VERIFY(send->isEnabled());
    send->click();
    QCOMPARE(sourceRows(view).size(), qsizetype(2));
    const auto count = source->commands.size();
    view.setSource(std::make_shared<OwnedSource>(), {"host-codex", "local-owner", "other"});
    QVERIFY(sourceRows(view).empty());
    view.setSource(source, {"host-codex", "local-owner", "thread"});
    QTRY_COMPARE(sourceRows(view).size(), qsizetype(1));
    QCOMPARE(editor->toPlainText(), QString("next draft"));
    QCOMPARE(source->commands.size(), count);
}

void ConversationSourceViewTest::receiptOwnsDraftClearingAndBackendOwnsMessageIdentity() {
    auto source = std::make_shared<OwnedSource>();
    ConversationSourceView view;
    view.resize(800, 650);
    view.show();
    view.setSource(source, {"owned-backend", "owned-account", "owned-thread"});
    auto* editor = view.findChild<ComposerTextEdit*>("conversationSourceComposer");
    auto* send = view.findChild<QPushButton*>("conversationSourceSend");
    QVERIFY(editor && send);
    editor->setPlainText("Owned draft");
    QTRY_VERIFY(send->isEnabled());
    send->click();
    QCOMPARE(source->commands.size(), std::size_t(1));
    QCOMPARE(editor->toPlainText(), QString("Owned draft"));
    const auto request = source->commands.front().requestId;
    source->emitEvent(MaiConversationInputReceipt{request, "original-backend-message"});
    QTRY_VERIFY(editor->toPlainText().isEmpty());
    MaiConversationMessage message;
    message.id = "original-backend-message";
    message.role = MaiConversationRole::User;
    message.direction = MaiConversationDirection::Outgoing;
    message.delivery = MaiConversationDelivery::Sent;
    message.parts.push_back({"original-backend-part", MaiConversationPartKind::Text, "Owned draft"});
    source->emitEvent(message);
    QTRY_COMPARE(sourceRows(view).size(), qsizetype(1));
    QCOMPARE(sourceRows(view).front()->logicalMessageId(), QString("original-backend-message"));
    auto* body = sourceRows(view).front()->findChild<MarkdownLabel*>("messageMarkdownView");
    QVERIFY(body);
    QTRY_VERIFY(body->width() > 50);
    if (const auto path = qEnvironmentVariable("MAICHAT_OWNED_SOURCE_VIEW_CAPTURE"); !path.isEmpty())
        QVERIFY(view.grab().save(path));
}
void ConversationSourceViewTest::switchRejectsOldEventsAndRestoresItsOwnDraft() {
    auto a = std::make_shared<OwnedSource>(), b = std::make_shared<OwnedSource>();
    ConversationSourceView view;
    view.setSource(a, {"owned-backend", "owned-account", "A"});
    auto* editor = view.findChild<ComposerTextEdit*>("conversationSourceComposer");
    QVERIFY(editor);
    editor->setPlainText("A draft");
    const auto old = a->handler;
    const auto scope = a->scope;
    view.setSource(b, {"owned-backend", "owned-account", "B"});
    QCOMPARE(editor->toPlainText(), QString());
    editor->setPlainText("B draft");
    MaiConversationMessage stale;
    stale.id = "old-source-message";
    stale.parts.push_back({"old-part", MaiConversationPartKind::Text, "Must not appear"});
    old({scope, 100, std::move(stale)});
    QTest::qWait(30);
    QCOMPARE(sourceRows(view).size(), qsizetype(0));
    view.setSource(a, {"owned-backend", "owned-account", "A"});
    QCOMPARE(editor->toPlainText(), QString("A draft"));
}
void ConversationSourceViewTest::queuedWorkerDeliveryCannotUseADeletedView() {
    auto source = std::make_shared<OwnedSource>();
    auto view = std::make_unique<ConversationSourceView>();
    view->setSource(source, {"owned-backend", "owned-account", "owned-thread"});
    const auto handler = source->handler;
    const auto scope = source->scope;
    std::thread worker([&] { handler({scope, 100, MaiConversationFailure{{}, "owned_failure", "Owned"}}); });
    worker.join();
    view.reset();
    QCoreApplication::processEvents();
}
void ConversationSourceViewTest::questionKeepsItsOriginalChoiceAndCanRetryAfterFailure() {
    auto source = std::make_shared<OwnedSource>();
    ConversationSourceView view;
    view.setSource(source, {"owned", "account", "thread"});
    MaiConversationQuestion question;
    question.questionId = "original-live-reply";
    question.fields.push_back(
        {"original-field", "", "这个会话要改成什么名字？", {{"u3player", ""}, {"Apollo", ""}}, true, false});
    view.resize(820,560);
    view.show();
    auto* editor = view.findChild<ComposerTextEdit*>();
    auto* send = view.findChild<QPushButton*>("conversationSourceSend");
    editor->setPlainText("草稿");
    source->emitEvent(question);
    QTest::qWait(100);
    if (auto file = qEnvironmentVariable("MAICHAT_QUESTION_CAPTURE"); !file.isEmpty())
        QVERIFY(view.grab().save(file));
    QCOMPARE(view.findChildren<QGroupBox*>().size(), qsizetype(0));
    QCOMPARE(sourceRows(view).size(),1);
    QVERIFY(editor->toPlainText().isEmpty());
    editor->setPlainText("Apollo");
    QTest::keyClick(editor, Qt::Key_Return);
    QCOMPARE(source->commands.size(), std::size_t(1));
    const auto& sent = std::get<MaiConversationQuestionAnswer>(source->commands.back().body);
    QCOMPARE(sent.questionId, question.questionId);
    QCOMPARE(sent.answers.front().front(), std::string("Apollo"));
    QVERIFY(!send->isEnabled());
    source->emitEvent(MaiConversationFailure{source->commands.back().requestId, "not_queued", "Owned failure"});
    QTRY_VERIFY(send->isEnabled());
    QCOMPARE(editor->toPlainText(),QString("Apollo"));
    send->click();
    source->emitEvent(MaiConversationQuestionRemoved{question.questionId});
    QTRY_COMPARE(editor->toPlainText(),QString("草稿"));
    QVERIFY(editor->placeholderText().isEmpty());
    QCOMPARE(source->commands.size(), std::size_t(2));
}
void ConversationSourceViewTest::backgroundFailureDoesNotInterruptLiveAnswer() {
    auto source = std::make_shared<OwnedSource>();
    ConversationSourceView view;
    view.setSource(source, {"codex", "account", "thread"});
    view.show();
    auto* status = view.findChild<QLabel*>("conversationSourceStatus");
    source->emitEvent(MaiConversationActivity{"turn",true});
    source->emitEvent(MaiConversationFailure{"other-request","codex_request_failed",{}});
    QTest::qWait(70);
    QVERIFY(status->isHidden());
    auto* editor = view.findChild<ComposerTextEdit*>();
    editor->setPlainText("keep");
    QTest::keyClick(editor,Qt::Key_Return);
    QVERIFY(!source->commands.empty());
    source->emitEvent(MaiConversationFailure{source->commands.back().requestId,"not_queued",{}});
    QTRY_VERIFY(status->isVisible());
    QCOMPARE(editor->toPlainText(),QString("keep"));
}
void ConversationSourceViewTest::captionedImagesKeepNewDraftAndScope() {
    auto source = std::make_shared<OwnedSource>();
    ConversationSourceView view;
    view.resize(760,740);
    view.enableInlineImages();
    view.setSource(source,{"maiagent","owner","one"});
    view.show();
    auto* editor = view.findChild<ComposerTextEdit*>("conversationSourceComposer");
    auto* send = view.findChild<QPushButton*>("conversationSourceSend");
    auto* strip = view.findChild<QScrollArea*>("creatorImageStrip");
    QVERIFY(editor && send && strip);
    QTemporaryDir dir;
    source->storedPath = dir.filePath("one.png");
    const auto other = dir.filePath("two.png");
    QImage sample(70,45,QImage::Format_RGB32);
    sample.fill(Qt::red);
    QVERIFY(sample.save(source->storedPath));
    sample.fill(Qt::green);
    QVERIFY(sample.save(other));
    view.appendFiles({source->storedPath,other});
    QTRY_VERIFY(strip->isVisible() && send->isEnabled());
    editor->setPlainText("两张图片");
    QTest::keyClick(editor,Qt::Key_Return);
    QCOMPARE(source->submittedImages.size(),2);
    QCOMPARE(QString::fromStdString(std::get<MaiConversationSend>(source->commands.back().body).text),
             QString("两张图片"));
    QCOMPARE(sourceRows(view).size(),2);
    auto* caption = sourceRows(view).first()->findChild<MarkdownLabel*>("messageMarkdownView");
    QVERIFY(caption && caption->markdown() == "两张图片");
    QVERIFY(!sourceRows(view).last()->findChild<MarkdownLabel*>("messageMarkdownView"));
    QVERIFY(editor->toPlainText().isEmpty() && !strip->isVisible());
    const auto request = source->commands.back().requestId;
    // A new draft and its own pixels must not be merged into a failed batch.
    view.appendFiles({other});
    editor->setPlainText("下一条");
    QTRY_VERIFY(strip->isVisible());
    source->emitEvent(MaiConversationFailure{request,"send_failed",{}});
    QTRY_VERIFY(send->isEnabled());
    const auto failed = sourceRows(view);
    QCOMPARE(failed.size(),2);
    for (int i : {0,1}) {
        auto* badge = failed.at(i)->findChild<QLabel*>("messageStatusLabel");
        QVERIFY(badge && badge->isVisible() && badge->styleSheet().contains("#e53935"));
        QVERIFY(!failed.at(i)->findChild<QLabel*>("messageImageLabel")->pixmap().isNull());
    }
    QCOMPARE(editor->toPlainText(),QString("下一条"));
    QTest::keyClick(editor,Qt::Key_Return);
    QCOMPARE(source->submittedImages.size(),1);
    QCOMPARE(source->submittedImages.front().pixelColor(0,0), QColor(Qt::green));
    const auto next = source->commands.back().requestId;
    auto otherSource = std::make_shared<OwnedSource>();
    view.setSource(otherSource,{"maiagent","owner","two"});
    source->emitEvent(MaiConversationInputReceipt{next,"stale"});
    QCoreApplication::processEvents();
    QVERIFY(sourceRows(view).isEmpty());
    QVERIFY(!view.hasDraftText());
    view.setSource(source,{"maiagent","owner","one"});
    QTRY_VERIFY(strip->isVisible());
    QCOMPARE(editor->toPlainText(),QString("下一条"));
    QVERIFY(sourceRows(view).isEmpty());
}

void ConversationSourceViewTest::lateImageKeepsOriginalMessagePosition() {
    QTemporaryDir dir;
    auto source = std::make_shared<OwnedSource>();
    ConversationSourceView view;
    view.resize(820,600);
    view.enableInlineImages();
    view.setSource(source,{"maiagent","owner","one"});
    view.show();
    MaiConversationMessage first;
    first.id = "first";
    first.role = MaiConversationRole::User;
    first.direction = MaiConversationDirection::Outgoing;
    first.createdMillis = QDateTime::currentMSecsSinceEpoch();
    first.parts = {{"caption", MaiConversationPartKind::Text, "Same text"},
                   {"photo", MaiConversationPartKind::Image, {}}};
    first.parts.back().attachmentId = "fixture-image";
    source->emitEvent(first);
    QTRY_COMPARE(sourceRows(view).size(), 1);
    auto* body = sourceRows(view).first()->findChild<MarkdownLabel*>("messageMarkdownView");
    QVERIFY(body && body->markdown() == "Same text" && !body->property("messageTimestamp").toString().isEmpty());
    QVERIFY(!sourceRows(view).first()->findChild<QLabel*>("messageImageLabel"));

    // Identical text and clock do not make the next send part of the first.
    auto next = first;
    next.id = "next";
    next.parts.pop_back();
    source->emitEvent(next);
    QTRY_COMPARE(sourceRows(view).size(), 2);
    source->storedPath = dir.filePath("available.png");
    QImage photo(120,80,QImage::Format_RGB32);
    photo.fill(Qt::green);
    QVERIFY(photo.save(source->storedPath));
    source->emitEvent(first);
    QTRY_VERIFY(view.findChild<QLabel*>("messageImageLabel"));
    const auto rows = sourceRows(view);
    QCOMPARE(rows.size(), 2);
    QCOMPARE(rows.first()->logicalMessageId(), QString("first"));
    QVERIFY(rows.first()->findChild<QLabel*>("messageImageLabel"));
    QVERIFY(rows.first()->findChild<MarkdownLabel*>("messageMarkdownView"));
    QCOMPARE(rows.last()->logicalMessageId(), QString("next"));
    QVERIFY(!rows.last()->findChild<QLabel*>("messageImageLabel"));

    // When an earlier photo resolves, only that photo keeps the caption.
    auto earlier = first.parts.back();
    earlier.id = "earlier";
    first.parts.insert(first.parts.begin(), earlier);
    source->emitEvent(first);
    QTRY_COMPARE(sourceRows(view).size(), 3);
    QCOMPARE(sourceRows(view).last()->logicalMessageId(), QString("next"));
    QVERIFY(sourceRows(view).first()->findChild<MarkdownLabel*>("messageMarkdownView"));
    int captions = 0;
    for (auto* row : sourceRows(view))
        if (row->logicalMessageId() == "first" && row->findChild<MarkdownLabel*>("messageMarkdownView"))
            ++captions;
    QCOMPARE(captions, 1);
}

void ConversationSourceViewTest::imageEchoBeforeReceipt_data() {
    QTest::addColumn<QString>("backend");
    QTest::addColumn<QString>("caption");
    for (const char* name : {"maiagent", "codex", "host-codex"}) {
        QTest::newRow(name) << QString::fromLatin1(name) << QString();
        QTest::newRow(qPrintable(QString(name) + "-caption"))
            << QString::fromLatin1(name) << QString("升级到这个版本可以吗？");
    }
}

void ConversationSourceViewTest::imageEchoBeforeReceipt() {
    QFETCH(QString, backend);
    QFETCH(QString, caption);
    QTemporaryDir dir;
    auto source = std::make_shared<OwnedSource>();
    source->storedPath = dir.filePath("sample.png");
    QImage sample(960,540,QImage::Format_RGB32);
    sample.fill(QColor("#3899aa"));
    QVERIFY(sample.save(source->storedPath));
    ConversationSourceView view;
    view.resize(820,600);
    view.enableInlineImages();
    QString previewPath;
    QPointer<QWidget> previewOrigin;
    view.setConversationHostBinder([&](ConversationMessageView* row, ConversationMessageView::Actions actions,
                                       ConversationMessageView::ForwardPreparer) {
        actions.previewImage = [&](const QString& path, QWidget* origin) {
            previewPath = path;
            previewOrigin = origin;
        };
        row->updateActions(std::move(actions));
    });
    view.setSource(source,{backend.toStdString(),"owner","thread"});
    view.show();
    QVERIFY(QTest::qWaitForWindowExposed(&view));
    auto* editor = view.findChild<ComposerTextEdit*>("conversationSourceComposer");
    auto* send = view.findChild<QPushButton*>("conversationSourceSend");
    auto* strip = view.findChild<QScrollArea*>("creatorImageStrip");
    QVERIFY(editor && send && strip);
    auto capture = [&](QString phase) {
        const auto base = qEnvironmentVariable("MAICHAT_CREATOR_ECHO");
        if (!base.isEmpty()) QVERIFY(view.grab().save(base+"/"+QString::fromLatin1(QTest::currentDataTag())+"-"+phase+".png"));
    };
    auto checkBubble = [&] {
        const auto rows = sourceRows(view);
        QCOMPARE(rows.size(), 1);
        auto* row = rows.first();
        auto* photo = row->findChild<QLabel*>("messageImageLabel");
        QVERIFY(photo);
        auto* label = row->findChild<MarkdownLabel*>("messageMarkdownView");
        QCOMPARE(bool(label), !caption.isEmpty());
        if (label) {
            QCOMPARE(label->markdown(), caption);
            QVERIFY(!label->property("messageTimestamp").toString().isEmpty());
            QVERIFY(!row->findChild<QLabel*>("messageTimeLabel"));
            QTRY_VERIFY(label->mapTo(row, QPoint()).y() < photo->mapTo(row, QPoint()).y());
        }
    };
    editor->setPlainText(caption);
    view.appendFiles({source->storedPath});
    QTRY_VERIFY(strip->isVisible() && send->isEnabled());
    QTest::keyClick(editor,Qt::Key_Return);
    QCOMPARE(source->commands.size(),1u);
    QCOMPARE(source->submittedImages.size(),1);
    QCOMPARE(QString::fromStdString(std::get<MaiConversationSend>(source->commands.back().body).text), caption);
    // The source intentionally sends neither a body nor a receipt yet.
    QCoreApplication::processEvents();
    capture("pending");
    checkBubble();
    QCOMPARE(sourceRows(view).size(),1);
    auto* preview = sourceRows(view).first();
    auto* image = preview->findChild<QLabel*>("messageImageLabel");
    QVERIFY(image && !image->pixmap().isNull());
    QVERIFY(!strip->isVisible());
    QVERIFY(!preview->findChild<QLabel*>("messageStatusLabel"));
    const auto request = source->commands.back().requestId;
    source->emitEvent(MaiConversationFailure{"other","send_failed",{}});
    QCoreApplication::processEvents();
    QVERIFY(!preview->findChild<QLabel*>("messageStatusLabel"));
    source->emitEvent(MaiConversationFailure{request,"image_unavailable",{}});
    QTRY_VERIFY(strip->isVisible() && send->isEnabled());
    QCOMPARE(sourceRows(view).size(),1);
    QCOMPARE(sourceRows(view).first(),preview);
    QTRY_VERIFY(preview->findChild<QLabel*>("messageStatusLabel"));
    QVERIFY(!image->pixmap().isNull());
    capture("failed");
    checkBubble();
    QTest::keyClick(editor,Qt::Key_Return);
    QCOMPARE(source->commands.size(),2u);
    QCOMPARE(sourceRows(view).size(),1);
    checkBubble();
    const auto retry = source->commands.back().requestId;
    QVERIFY(retry != request);
    editor->setPlainText("下一条");
    source->emitEvent(MaiConversationInputReceipt{retry,"stored"});
    QCoreApplication::processEvents();
    QCOMPARE(sourceRows(view).size(),1);
    MaiConversationMessage confirmed;
    confirmed.id = "stored";
    confirmed.role = MaiConversationRole::User;
    confirmed.direction = MaiConversationDirection::Outgoing;
    confirmed.delivery = MaiConversationDelivery::Sent;
    MaiConversationPart part;
    part.id = "image";
    part.kind = MaiConversationPartKind::Image;
    part.attachmentId = "fixture-image";
    confirmed.createdMillis = QDateTime::currentMSecsSinceEpoch();
    if (!caption.isEmpty())
        confirmed.parts.push_back({"caption", MaiConversationPartKind::Text, caption.toStdString()});
    confirmed.parts.push_back(part);
    source->emitEvent(confirmed);
    QTRY_COMPARE(sourceRows(view).first()->logicalMessageId(),QString("stored"));
    QCOMPARE(sourceRows(view).size(),1);
    QVERIFY(!sourceRows(view).first()->findChild<QLabel*>("messageStatusLabel"));
    QCOMPARE(editor->toPlainText(),QString("下一条"));
    auto* ready = sourceRows(view).first()->findChild<QLabel*>("messageImageLabel");
    QVERIFY(ready);
    QTRY_VERIFY(!ready->pixmap().isNull());
    capture("sent");
    checkBubble();

    // A reopened store may supply the image before its caption.
    auto history = std::make_shared<OwnedSource>();
    history->history = true;
    history->storedPath = source->storedPath;
    view.setSource(history,{backend.toStdString(),"owner","history"});
    QTRY_VERIFY(!history->commands.empty());
    std::reverse(confirmed.parts.begin(), confirmed.parts.end());
    history->emitEvent(MaiConversationHistoryResult{history->commands.back().requestId, {confirmed}, {}, false});
    QTRY_COMPARE(sourceRows(view).size(), 1);
    checkBubble();
    auto* restored = sourceRows(view).first()->findChild<QLabel*>("messageImageLabel");
    QVERIFY(restored);
    QTRY_VERIFY(!restored->pixmap().isNull());
    QTest::mouseClick(restored, Qt::LeftButton);
    QCOMPARE(previewOrigin.data(), static_cast<QWidget*>(restored));
    QCOMPARE(previewPath, history->storedPath);
}

void ConversationSourceViewTest::pastedImageStaysInItsDraft() {
    if (QGuiApplication::platformName() != "offscreen") QSKIP("Uses isolated clipboard");
    auto source = std::make_shared<OwnedSource>();
    ConversationSourceView view;
    view.resize(820,560);
    view.enableFileReferences();
    view.setSource(source, {"codex", "account", "thread"});
    view.show();
    auto* editor = view.findChild<ComposerTextEdit*>();
    auto* send = view.findChild<QPushButton*>("conversationSourceSend");
    QImage sample(120,80,QImage::Format_RGB32);
    sample.fill(Qt::blue);
    QApplication::clipboard()->setImage(sample);
    editor->paste();
    QTest::qWait(120);
    if (auto file = qEnvironmentVariable("MAICHAT_PASTE_CAPTURE"); !file.isEmpty())
        QVERIFY(view.grab().save(file));
    QVERIFY(send->isEnabled());
    QCOMPARE(source->commands.size(),0u);
    view.setSource(std::make_shared<OwnedSource>(), {"codex","account","second"});
    QTRY_VERIFY(!send->isEnabled());
    view.setSource(source, {"codex","account","thread"});
    QTRY_VERIFY(send->isEnabled());
    auto* remove = view.findChild<QPushButton*>("removeDraftImage");
    QVERIFY(remove && remove->isVisible());
    remove->click();
    QVERIFY(!send->isEnabled());
}
void ConversationSourceViewTest::settingsMoveFromCommandsToHeader() {
    const std::vector<MaiConversationModelOption> catalog{
        {"glm-5.4", {}, {}, "GLM"}, {"deepseek-flash", {}, {}, "DeepSeek"},
        {"deepseek-v4-pro", {}, {}, "DeepSeek"}, {"gpt-6.3-astra", {}, {}, "OpenAI"}};
    ConversationSourceView view;
    view.setLocalCatalog(catalog);
    view.resize(880, 630);
    view.show();
    auto* editor = view.findChild<ComposerTextEdit*>("conversationSourceComposer");
    auto* send = view.findChild<QPushButton*>("conversationSourceSend");
    auto* header = view.findChild<QLabel*>("agentModelProvider");
    QVERIFY(editor && send && header);
    QStringList requests;
    ConnectorCommandButton::Reply ack;
    view.setAgentCommands([&](QString name, QString argument, auto reply) {
        QCOMPARE(name, QString("mode"));
        requests.append(argument);
        if (argument.isEmpty()) reply({{"ok",true},{"mode","default"}});
        else ack = std::move(reply);
    });
    auto source = std::make_shared<OwnedSource>();
    source->models = true;
    view.setSource(source, {"codex", "account", "deepseek"});
    source->emitEvent(MaiConversationModelState{"", "deepseek-flash", "", {catalog[1], catalog[2]}});
    QTRY_COMPARE(header->text(), QString("DeepSeek"));
    auto* origin = view.findChild<QLabel*>("sessionOriginIcon");
    QVERIFY(origin && origin->isVisible() && !origin->pixmap().isNull());
    QCOMPARE(origin->accessibleName(), QString("本机会话"));
    QVERIFY(origin->geometry().right() < header->geometry().left());
    for (const auto& old : {"/models", "/model foo high", "/plan", "/build", "/permissions"}) {
        editor->setPlainText(old);
        QTRY_VERIFY(send->isEnabled());
        send->click();
        QVERIFY(editor->toPlainText().isEmpty());
        QVERIFY(requests.isEmpty() && source->commands.empty());
    }
    editor->setPlainText("keep draft");
    auto* more = view.findChild<QPushButton*>("conversationSourceMore");
    more->click();
    auto* section = view.findChild<QPushButton*>("conversationModePicker");
    QTRY_VERIFY(section && section->isEnabled() && section->isVisible());
    section->click();
    auto* plan = view.findChild<QPushButton*>("workModeOption-plan");
    QVERIFY(plan && plan->isVisible() && !plan->isChecked());
    auto dir = qEnvironmentVariable("MAICHAT_AGY_SHOTS");
    if (!dir.isEmpty()) QVERIFY(section->window()->grab().save(dir + "/creator-mode.png"));
    plan->click();
    QVERIFY(ack && requests.last() == "plan" && !plan->isChecked());
    QCOMPARE(editor->toPlainText(),QString("keep draft"));
    view.setSource(std::make_shared<OwnedSource>(), {"codex","account","other"});
    ack({{"ok",true},{"mode","plan"}});
    QVERIFY(section->isHidden());
    QVERIFY(source->commands.empty());
}

void ConversationSourceViewTest::goalCommandsAreScopedToTheActiveThread() {
    auto source=std::make_shared<OwnedSource>();
    ConversationSourceView view;
    QStringList actions;
    view.setAgentCommands([&](QString name,QString arg,ConnectorCommandButton::Reply reply){
        QCOMPARE(name,QString("goal"));
        actions.append(arg);
        reply({{"ok",true},{"text",arg}});
    });
    view.setSource(source,{"codex","account","owned-goal"});
    view.resize(860,680);
    view.show();
    auto* editor=view.findChild<ComposerTextEdit*>();
    auto* send=view.findChild<QPushButton*>("conversationSourceSend");
    for(const QString& arg:QStringList{"review owned files","status","pause","resume"}) {
        editor->setPlainText("/goal "+arg);
        QTRY_VERIFY(send->isEnabled());
        send->click();
        QTRY_VERIFY(!actions.isEmpty() && actions.last()==arg);
        QVERIFY(editor->toPlainText().isEmpty());
    }
    QCOMPARE(actions.size(),4);
}

void ConversationSourceViewTest::nativeCommandRepliesStayInTheirTranscript() {
    auto source = std::make_shared<OwnedSource>();
    ConversationSourceView view;
    view.resize(880,680);
    ConnectorCommandButton::Reply reply;
    view.setAgentCommands([&](QString name, QString, ConnectorCommandButton::Reply done) {
        QCOMPARE(name, QString("status"));
        reply = std::move(done);
    });
    view.setSource(source, {"codex","account","thread"});
    view.show();
    auto* editor = view.findChild<ComposerTextEdit*>();
    auto* send = view.findChild<QPushButton*>("conversationSourceSend");
    auto* commands = view.findChild<QPushButton*>("connectorCommandButton");
    QTRY_VERIFY(editor && send && commands && commands->isVisible());
    QVERIFY(!view.findChild<QPushButton*>("conversationSourceAttach"));
    editor->setPlainText("/status");
    QTRY_VERIFY(send->isEnabled());
    send->click();
    QVERIFY(reply && editor->toPlainText().isEmpty());
    editor->setPlainText("new draft");
    reply({{"ok",true},{"text","### MaiChat Agent\n- **模式**　Plan"}});
    QTRY_COMPARE(sourceRows(view).size(),2);
    QCOMPARE(editor->toPlainText(),QString("new draft"));
    QVERIFY(source->commands.empty());
    editor->setPlainText("/status");
    QTRY_VERIFY(send->isEnabled());
    send->click();
    view.setSource(std::make_shared<OwnedSource>(), {"codex","account","another"});
    reply({{"ok",true},{"text","not-for-this-room"}});
    QTRY_VERIFY(sourceRows(view).isEmpty());
}

void ConversationSourceViewTest::localFileDrop_data() {
    QTest::addColumn<bool>("withImage");
    QTest::newRow("desktop-file") << false;
    QTest::newRow("file-and-image") << true;
}

void ConversationSourceViewTest::localFileDrop() {
    QFETCH(bool, withImage);
    QTemporaryDir folder;
    QFile file(folder.filePath(QStringLiteral("scheduled_定时 任务.json")));
    QVERIFY(file.open(QIODevice::WriteOnly));
    QVERIFY(file.write("private-fixture-content") > 0);
    file.close();
    QList<QUrl> urls{QUrl::fromLocalFile(file.fileName())};
    if (withImage) {
        const auto path = folder.filePath("sample.png");
        QImage image(60, 40, QImage::Format_RGB32);
        image.fill(Qt::green);
        QVERIFY(image.save(path));
        urls.append(QUrl::fromLocalFile(path));
    }
    auto source = std::make_shared<OwnedSource>();
    ConversationSourceView view;
    view.resize(820, 560);
    view.enableFileReferences([withImage](const QString&) { return withImage; });
    view.setSource(source, {"codex", "account", "thread"});
    view.show();
    auto* editor = view.findChild<ComposerTextEdit*>();
    auto* attach = view.findChild<QAction*>("conversationSourceAttach");
    auto* notice = view.findChild<QLabel*>("conversationSourceStatus");
    editor->setPlainText("keep this draft");
    QMimeData mime;
    mime.setUrls(urls);
    QWidget* target = withImage ? editor->viewport() : editor;
    const auto actions = Qt::CopyAction | Qt::MoveAction;
    QDragEnterEvent enter(QPoint(8, 8), actions, &mime, Qt::LeftButton, Qt::NoModifier);
    QApplication::sendEvent(target, &enter);
    QVERIFY(enter.isAccepted());
    QDropEvent drop(QPointF(8, 8), actions, &mime, Qt::LeftButton, Qt::NoModifier);
    QApplication::sendEvent(target, &drop);
    QVERIFY(drop.isAccepted());
    QCOMPARE(drop.dropAction(), Qt::CopyAction);
    QTRY_VERIFY(attach->isEnabled());
    if (const auto capture = qEnvironmentVariable("MAICHAT_DROP_CAPTURE"); !capture.isEmpty())
        QVERIFY(view.grab().save(capture + QTest::currentDataTag() + ".png"));
    QVERIFY2(notice->isHidden() || notice->text().isEmpty(), qPrintable(notice->text()));
    const auto draft = editor->toPlainText();
    QVERIFY(draft.startsWith("keep this draft"));
    QCOMPARE(draft, QString("keep this draft"));
    auto* tag = view.findChild<QLabel*>("draftFileThumbnail");
    QVERIFY(tag && tag->isVisible());
    QCOMPARE(tag->accessibleName(), QFileInfo(file).fileName());
    QCOMPARE(view.findChildren<QLabel*>("draftImageThumbnail").size(), withImage ? 1 : 0);
    QVERIFY(!draft.contains("private-fixture-content"));
    QVERIFY(!draft.contains("file://"));
    QVERIFY(!draft.contains("sample.png"));
    QVERIFY(source->commands.empty());
    QVERIFY(file.open(QIODevice::ReadOnly));
    QCOMPARE(file.readAll(), QByteArray("private-fixture-content"));
    view.findChild<QPushButton*>("conversationSourceSend")->click();
    QCOMPARE(source->commands.size(), 1u);
    QCOMPARE(source->submittedImages.size(), withImage ? 1 : 0);
    const auto& sent = std::get<MaiConversationSend>(source->commands.front().body);
    QCOMPARE(QString::fromStdString(sent.text), draft + "\n本地路径：" +
             QDir::toNativeSeparators(QFileInfo(file).canonicalFilePath()));
    QVERIFY(sent.attachmentIds.empty());
}

void ConversationSourceViewTest::connectorFileTagKeepsPathOutOfEditor() {
    QTemporaryDir folder, workspace;
    QVERIFY(folder.isValid() && workspace.isValid());
    QFile file(folder.filePath("时光胶囊-mac-multi-ai-code-20261228-201720.md"));
    QVERIFY(file.open(QIODevice::WriteOnly));
    file.write("private fixture");
    file.close();
    auto source = std::make_shared<OwnedSource>();
    ConversationSourceView view;
    view.resize(860, 610);
    view.enableInlineImages([&] { return workspace.path(); });
    view.setSource(source, {"host-codex", "account", "session"});
    view.show();
    QVERIFY(QTest::qWaitForWindowExposed(&view));
    auto* editor = view.findChild<ComposerTextEdit*>();
    auto* send = view.findChild<QPushButton*>("conversationSourceSend");
    auto* attach = view.findChild<QAction*>("conversationSourceAttach");
    QVERIFY(editor && send && attach);
    view.appendFiles({file.fileName()});
    QTRY_VERIFY(attach->isEnabled() && send->isEnabled());
    const auto capture = qEnvironmentVariable("MAICHAT_FILE_TAGS");
    if (!capture.isEmpty()) QVERIFY(view.grab().save(capture + "/connector.png"));
    QVERIFY(editor->toPlainText().isEmpty());
    auto* tag = view.findChild<QLabel*>("draftFileThumbnail");
    const auto path = QFileInfo(file).canonicalFilePath();
    QVERIFY(tag && tag->isVisible());
    QCOMPARE(tag->accessibleName(), QFileInfo(file).fileName());
    QVERIFY(tag->text().endsWith(".md"));
    QVERIFY(tag->toolTip().contains(QDir::toNativeSeparators(path)));
    QVERIFY(view.hasDraftText());
    QTest::keyClick(editor, Qt::Key_Return);
    QCOMPARE(source->commands.size(), 1u);
    const auto wire = QStringLiteral("本地路径：") + QDir::toNativeSeparators(path);
    QCOMPARE(QString::fromStdString(std::get<MaiConversationSend>(source->commands.front().body).text), wire);
    auto* strip = view.findChild<QScrollArea*>("creatorImageStrip");
    QVERIFY(strip && !strip->isVisible());
    source->emitEvent(MaiConversationFailure{source->commands.front().requestId,"send_failed",{}});
    QTRY_VERIFY(strip->isVisible() && send->isEnabled());
    QVERIFY(editor->toPlainText().isEmpty());
    editor->setPlainText("请检查");
    QTest::keyClick(editor, Qt::Key_Return);
    QCOMPARE(source->commands.size(), 2u);
    QCOMPARE(QString::fromStdString(std::get<MaiConversationSend>(source->commands.back().body).text),
             QStringLiteral("请检查\n") + wire);
    editor->setPlainText("下一条");
    source->emitEvent(MaiConversationInputReceipt{source->commands.back().requestId,"accepted"});
    QTRY_COMPARE(editor->toPlainText(), QString("下一条"));
    QVERIFY(!strip->isVisible());
}

void ConversationSourceViewTest::pastedReferencesKeepTheirOwnDraft() {
    if (QGuiApplication::platformName() != "offscreen") QSKIP("Requires isolated clipboard");
    QTemporaryDir workspace;
    QVERIFY(workspace.isValid());
    auto source = std::make_shared<OwnedSource>();
    ConversationSourceView view;
    view.enableInlineImages([&]{ return workspace.path(); });
    view.setSource(source, {"maiagent","account","first"});
    view.show();
    auto* editor = view.findChild<ComposerTextEdit*>();
    auto* send = view.findChild<QPushButton*>("conversationSourceSend");
    auto* strip = view.findChild<QScrollArea*>("creatorImageStrip");
    QVERIFY(editor && send && strip);
    auto* mime = new QMimeData;
    QList<QUrl> urls;
    for (const auto& name : {QString("first.txt"), QString("second.md")}) {
        QFile file(workspace.filePath(name));
        QVERIFY(file.open(QIODevice::WriteOnly));
        urls.append(QUrl::fromLocalFile(file.fileName()));
    }
    mime->setUrls(urls);
    QApplication::clipboard()->setMimeData(mime);
    editor->setPlainText("原始配文");
    editor->paste();
    QTRY_COMPARE(strip->findChildren<QLabel*>("draftFileThumbnail").size(), 2);
    QCOMPARE(editor->toPlainText(), QString("原始配文"));
    auto* remove = strip->findChild<QPushButton*>("removeDraftFile");
    QVERIFY(remove);
    remove->click();
    QTRY_COMPARE(strip->findChildren<QLabel*>("draftFileThumbnail").size(), 1);
    view.setSource(std::make_shared<OwnedSource>(), {"maiagent","account","second"});
    QVERIFY(!view.hasDraftText() && !strip->isVisible());
    view.setSource(source, {"maiagent","account","first"});
    QTRY_VERIFY(strip->isVisible() && send->isEnabled());
    QCOMPARE(editor->toPlainText(), QString("原始配文"));
    send->click();
    QCOMPARE(source->commands.size(), 1u);
    QCOMPARE(QString::fromStdString(std::get<MaiConversationSend>(source->commands.back().body).text),
             QString("原始配文\n工作区附件：second.md"));
    editor->setPlainText("新草稿");
    source->emitEvent(MaiConversationFailure{source->commands.front().requestId,"send_failed",{}});
    QTRY_VERIFY(send->isEnabled());
    QVERIFY(!strip->isVisible());
    QCOMPARE(editor->toPlainText(), QString("新草稿"));
}

void ConversationSourceViewTest::fileReferencesStayInLocalDraft_data() {
    QTest::addColumn<QString>("name");
    QTest::newRow("short") << QStringLiteral("a.db");
    QTest::newRow("platform-font") << QStringLiteral("scheduled_tasks.db");
    QTest::newRow("long") << QStringLiteral("scheduled_tasks_backup_2026_12_29_with_full_history.db");
}

void ConversationSourceViewTest::fileReferencesStayInLocalDraft() {
    QFETCH(QString, name);
    QTemporaryDir folder;
    QFile file(folder.filePath(name));
    QVERIFY(file.open(QIODevice::WriteOnly));
    file.close();
    ConversationSourceView view;
    view.enableFileReferences({}, [&] { return folder.path(); });
    view.beginDraft({"codex", "account", {}}, {});
    view.show();
    auto* editor = view.findChild<ComposerTextEdit*>();
    auto* attach = view.findChild<QAction*>("conversationSourceAttach");
    view.appendFiles({file.fileName()});
    QTRY_VERIFY(attach->isEnabled());
    QVERIFY(editor->toPlainText().isEmpty());
    auto* fileTag = view.findChild<QLabel*>("draftFileThumbnail");
    QVERIFY(fileTag && fileTag->isVisible());
    // Only the painted label is width-limited. The same name can fit on
    // Cocoa and be elided with the Windows offscreen font.
    QCOMPARE(fileTag->accessibleName(), name);
    QCOMPARE(fileTag->toolTip(), QDir::toNativeSeparators(QFileInfo(file).canonicalFilePath()).toHtmlEscaped());
    const auto metrics = fileTag->fontMetrics();
    QCOMPARE(fileTag->text(), metrics.elidedText(name, Qt::ElideMiddle, UiZoom::s(151)));
    QVERIFY(fileTag->text().endsWith(".db"));
    QVERIFY(metrics.horizontalAdvance(fileTag->text()) <= fileTag->contentsRect().width());
    auto* remove = fileTag->findChild<QPushButton*>("removeDraftFile");
    QVERIFY(remove);
    remove->click();
    QVERIFY(!view.hasDraftText() && file.exists());
    view.appendFiles({file.fileName()});
    QTRY_VERIFY(attach->isEnabled() && view.hasDraftText());

    // Switch before the queued completion can insert anything into the next thread.
    view.appendFiles({folder.path()});
    auto* pending = view.findChild<QFutureWatcherBase*>();
    QVERIFY(pending);
    view.setSource(std::make_shared<OwnedSource>(), {"codex", "account", "other"});
    QPointer<QFutureWatcherBase> guard(pending);
    QTRY_VERIFY(guard.isNull());
    QVERIFY(editor->toPlainText().isEmpty());
    QVERIFY(attach->isEnabled());
    QVERIFY(!view.hasDraftText());
    MaiConversationModelState model{"","owned-one","high",{{"owned-one",{"low","high"}}}};
    view.beginDraft({"codex","account",{}},model);
    QVERIFY(view.hasDraftText() && editor->toPlainText().isEmpty());
    QSignalSpy requested(&view,&ConversationSourceView::draftRequested);
    view.findChild<QPushButton*>("conversationSourceSend")->click();
    QCOMPARE(requested.size(),1);
    auto source = std::make_shared<OwnedSource>();
    source->models = true;
    view.acceptDraft(source,{"codex","account","created"},"owned-one",requested.first()[1].toString());
    source->emitEvent(model);
    QTRY_COMPARE(source->commands.size(),1u);
    QCOMPARE(QString::fromStdString(std::get<MaiConversationSend>(source->commands.front().body).text),
             QStringLiteral("工作区附件：") + name);
}

void ConversationSourceViewTest::fileSelectionRejectsInvalidInput() {
    QTemporaryDir folder;
    QFile file(folder.filePath("scheduled.txt"));
    QVERIFY(file.open(QIODevice::WriteOnly));
    file.close();
    QFile damaged(folder.filePath("broken.png"));
    QVERIFY(damaged.open(QIODevice::WriteOnly));
    damaged.close();
    ConversationSourceView view;
    view.enableFileReferences();
    view.setSource(std::make_shared<OwnedSource>(), {"codex", "account", "thread"});
    view.show();
    auto* editor = view.findChild<ComposerTextEdit*>();
    auto* attach = view.findChild<QAction*>("conversationSourceAttach");
    auto* notice = view.findChild<QLabel*>("conversationSourceStatus");
    editor->setPlainText("preserved");
    view.appendFiles({file.fileName(), damaged.fileName()});
    QTRY_VERIFY(attach->isEnabled());
    QVERIFY(notice->text().contains(QStringLiteral("图片读取失败")));
    QCOMPARE(editor->toPlainText(), QString("preserved"));
    view.appendFiles({folder.filePath("missing.db")});
    QTRY_VERIFY(attach->isEnabled());
    QVERIFY(notice->text().contains(QStringLiteral("可读取的本地文件")));
    QCOMPARE(editor->toPlainText(), QString("preserved"));

    // An image-only connector must never forward a local filename as text.
    view.enableInlineImages();
    view.appendFiles({file.fileName()});
    QTRY_VERIFY(attach->isEnabled());
    QVERIFY(notice->text().contains(QStringLiteral("仅支持添加图片")));
    QCOMPARE(editor->toPlainText(), QString("preserved"));
}

void ConversationSourceViewTest::firstImageOnlyAndFileSelection() {
    QTemporaryDir folder;
    QImage sample(90,60,QImage::Format_RGB32);
    sample.fill(Qt::green);
    const auto path = folder.filePath("fixture.png");
    QVERIFY(sample.save(path));
    ConversationSourceView view;
    view.resize(820,560);
    bool vision = false;
    view.enableFileReferences([&](const QString&) { return vision; });
    view.show();
    MaiConversationModelState model{"","owned-one","high",{{"owned-one",{"low","high"}}}};
    view.beginDraft({"codex","account",{}},model);
    auto* send = view.findChild<QPushButton*>("conversationSourceSend");
    auto* strip = view.findChild<QScrollArea*>("creatorImageStrip");
    QSignalSpy requested(&view,&ConversationSourceView::draftRequested);
    view.appendFiles({path});
    QTRY_VERIFY(strip->isVisible() && send->isEnabled());
    send->click();
    QCOMPARE(requested.size(),0);
    QVERIFY(strip->isVisible());
    vision = true;
    send->click();
    QCOMPARE(requested.size(),1);
    auto source = std::make_shared<OwnedSource>();
    source->models = true;
    view.acceptDraft(source,{"codex","account","new-thread"},"owned-one",requested.first()[1].toString());
    source->emitEvent(model);
    QTRY_COMPARE(source->commands.size(),1u);
    QCOMPARE(source->submittedImages.size(),1);
    source->emitEvent(MaiConversationFailure{source->commands.front().requestId,"not_queued",{}});
    QTRY_VERIFY(strip->isVisible() && send->isEnabled());
    send->click();
    QCOMPARE(source->commands.size(),2u);
    source->emitEvent(MaiConversationInputReceipt{source->commands.back().requestId,"stored"});
    QTRY_VERIFY(!strip->isVisible());
}
void ConversationSourceViewTest::toolActivityEndsOnlyAfterTheLastRunningItem() {
    auto source = std::make_shared<OwnedSource>();
    ConversationSourceView view;
    view.setSource(source,{"owned","account","A"});
    view.show();
    source->emitEvent(MaiConversationActivity{"turn",true});
    auto tool = [&](const std::string& id, MaiConversationToolState status) {
        MaiConversationMessage item;
        item.turnId = "turn";
        item.id = id;
        item.parts.push_back({id,MaiConversationPartKind::Tool,{},"exec_command",status});
        source->emitEvent(item);
    };
    tool("A",MaiConversationToolState::Running);
    tool("B",MaiConversationToolState::Running);
    QTRY_VERIFY(view.findChild<QLabel*>("agentThinkingCard"));
    auto* line = view.findChild<QLabel*>("agentThinkingCard");
    QTRY_VERIFY(line->text().startsWith(QStringLiteral("正在使用工具")));
    tool("B",MaiConversationToolState::Completed);
    QCoreApplication::processEvents();
    QVERIFY(line->text().startsWith(QStringLiteral("正在使用工具")));
    tool("A",MaiConversationToolState::Failed);
    QTRY_VERIFY(line->text().startsWith(QStringLiteral("正在执行")));
    source->emitEvent(MaiConversationActivity{"turn",false});
    auto* timeline = view.findChild<MarkdownView*>();
    QTRY_VERIFY(!timeline->contains("creator-turn-notice"));
}
void ConversationSourceViewTest::multipleQuestionsKeepOrderAndSecretsPrivate() {
    auto source = std::make_shared<OwnedSource>();
    ConversationSourceView view;
    view.setSource(source,{"owned","account","A"});
    view.show();
    MaiConversationQuestion q;
    q.questionId = "q";
    q.fields = {{"one","","Pick",{{"A",""},{"B",""}},false,false},{"two","","Private",{},true,true}};
    auto* editor = view.findChild<ComposerTextEdit*>();
    auto* secret = view.findChild<QLineEdit*>();
    source->emitEvent(q);
    source->emitEvent(q);
    QTRY_COMPARE(sourceRows(view).size(),1);
    editor->setPlainText("2");
    QTest::keyClick(editor,Qt::Key_Return);
    QVERIFY(secret->isVisible() && secret->echoMode()==QLineEdit::Password && editor->isHidden());
    secret->setText("private-test");
    QTest::keyClick(secret,Qt::Key_Return);
    QCOMPARE(source->commands.size(),1u);
    const auto& response = std::get<MaiConversationQuestionAnswer>(source->commands[0].body);
    QCOMPARE(response.answers.size(),2u);
    QCOMPARE(response.answers[0][0],std::string("B"));
    QCOMPARE(response.answers[1][0],std::string("private-test"));
    source->emitEvent(MaiConversationQuestionRemoved{"q"});
    QTRY_VERIFY(editor->isVisible() && secret->text().isEmpty());
    for (auto* label : view.findChildren<MarkdownLabel*>())
        QVERIFY(!label->markdown().contains("private-test"));
}

void ConversationSourceViewTest::equalPartIdsFromDifferentMessagesRemainSeparate() {
    auto source = std::make_shared<OwnedSource>();
    ConversationSourceView view;
    view.setSource(source, {"owned", "account", "thread"});
    for (const auto* id : {"message-A", "message-B"}) {
        MaiConversationMessage message;
        message.id = id;
        message.parts.push_back({"same-part", MaiConversationPartKind::Text, id});
        source->emitEvent(std::move(message));
    }
    QTRY_COMPARE(sourceRows(view).size(), qsizetype(2));
    source->emitEvent(MaiConversationMessageRemoved{"message-A"});
    QTRY_VERIFY(sourceRows(view).size() <= 1);
    QCOMPARE(sourceRows(view).front()->logicalMessageId(), QString("message-B"));
}
void ConversationSourceViewTest::draftSubmissionWaitsForTheChosenModel() {
    for (int scenario = 0; scenario < 3; ++scenario) {
        ConversationSourceView view;
        view.resize(900, 700);
        view.show();
        MaiConversationModelState model{"", "owned-one", "high", {{"owned-one", {"low", "high"}}}};
        view.beginDraft({"owned", "account", {}}, model);
        auto* editor = view.findChild<ComposerTextEdit*>("conversationSourceComposer");
        auto* send = view.findChild<QPushButton*>("conversationSourceSend");
        QVERIFY(editor && send);
        view.appendDraft("first message");
        QSignalSpy requested(&view, &ConversationSourceView::draftRequested);
        send->click();
        QCOMPARE(requested.size(), 1);
        QCOMPARE(requested.first()[0].toString(), QString("owned-one"));
        auto source = std::make_shared<OwnedSource>();
        source->models = true;
        view.acceptDraft(source, {"owned", "account", "fresh"}, "owned-one", "first message");
        QVERIFY(source->commands.empty());
        if (scenario == 1) editor->setPlainText("changed draft");
        if (scenario == 2) model.modelId = "owned-two";
        source->emitEvent(model);
        QCoreApplication::processEvents();
        source->emitEvent(model);
        QCoreApplication::processEvents();
        QCOMPARE(source->commands.size(), scenario == 0 ? std::size_t(1) : std::size_t(0));
        QCOMPARE(editor->toPlainText(), scenario == 1 ? QString("changed draft") : QString("first message"));
        if (scenario != 0) continue;
        QVERIFY(std::holds_alternative<MaiConversationSend>(source->commands.front().body));
        source->emitEvent(MaiConversationActivity{"turn", true});
        source->emitEvent(MaiConversationInputReceipt{source->commands.front().requestId, "user"});
        MaiConversationMessage message;
        message.direction = MaiConversationDirection::Outgoing;
        message.id = "user";
        message.parts.push_back({"part", MaiConversationPartKind::Text, "first message"});
        source->emitEvent(message);
        QTRY_COMPARE(sourceRows(view).size(), qsizetype(1));
        auto* timeline = view.findChild<MarkdownView*>();
        QTRY_VERIFY(timeline->contains("creator-turn-notice"));
        QTRY_VERIFY(view.findChild<QLabel*>("agentThinkingCard") && editor->document()->isEmpty());
        auto* activity = view.findChild<QLabel*>("agentThinkingCard");
        QVERIFY(activity->accessibleName().startsWith(QStringLiteral("正在执行")));
        QVERIFY(activity->accessibleName().contains(QStringLiteral("，任务总耗时")));
        const auto first = activity->accessibleName();
        MaiConversationMessage answer;
        answer.id = "answer";
        answer.turnId = "turn";
        answer.direction = MaiConversationDirection::Incoming;
        answer.parts.push_back({"part", MaiConversationPartKind::Text, "working"});
        source->emitEvent(answer);
        QTRY_COMPARE(sourceRows(view).size(), qsizetype(2));
        QCOMPARE(timeline->orderedWidgets().last(), activity);
        source->emitEvent(MaiConversationActivity{"turn", true});
        QTRY_VERIFY_WITH_TIMEOUT(view.findChild<QLabel*>("agentThinkingCard") == activity &&
                                 activity->accessibleName() != first, 2200);
        if (const auto path = qEnvironmentVariable("MAICHAT_TEST_PACKAGED_CREATOR"); !path.isEmpty())
            QVERIFY(view.grab().save(path + ".working.png"));
        source->emitEvent(MaiConversationTurnOutcome{"turn", MaiConversationTurnState::Canceled});
        QTRY_VERIFY(!timeline->contains("creator-turn-notice"));
    }
}

void ConversationSourceViewTest::failedTurnRestoresComposerWithoutEndingAnotherTurn() {
    auto source = std::make_shared<OwnedSource>();
    ConversationSourceView view;
    view.setSource(source, {"owned", "account", "thread"});
    auto* editor = view.findChild<ComposerTextEdit*>("conversationSourceComposer");
    auto* send = view.findChild<QPushButton*>("conversationSourceSend");
    QPushButton* stop = nullptr;
    for (auto* button : view.findChildren<QPushButton*>())
        if (button->accessibleName() == QStringLiteral("停止当前任务")) stop = button;
    QVERIFY(editor && send && stop);
    editor->setPlainText("send once");
    QTRY_VERIFY(send->isEnabled());
    send->click();
    QCOMPARE(source->commands.size(), std::size_t(1));
    // Admission, activity and the rendered user row may arrive in any order.
    // Neither a click nor a receipt alone is a visible transcript row.
    QVERIFY(!view.findChild<QLabel*>("agentThinkingCard"));
    source->emitEvent(MaiConversationActivity{"turn-a", true});
    source->emitEvent(MaiConversationInputReceipt{source->commands.back().requestId, "real-user-id"});
    QTRY_VERIFY(editor->toPlainText().isEmpty());
    QVERIFY(!view.findChild<QLabel*>("agentThinkingCard"));
    QVERIFY(stop->isHidden() && !stop->isEnabled());
    MaiConversationMessage prompt;
    prompt.id = "real-user-id";
    prompt.turnId = "turn-a";
    prompt.direction = MaiConversationDirection::Outgoing;
    prompt.role = MaiConversationRole::User;
    prompt.parts.push_back({"part",MaiConversationPartKind::Text,"send once"});
    source->emitEvent(prompt);
    QTRY_COMPARE(sourceRows(view).size(),qsizetype(1));
    QTRY_VERIFY(view.findChild<QLabel*>("agentThinkingCard"));
    editor->setPlainText("next draft");
    source->emitEvent(MaiConversationFailure{{}, "model_request_failed", "server_is_overloaded"});
    source->emitEvent(MaiConversationTurnOutcome{"turn-a", MaiConversationTurnState::Failed});
    QTRY_VERIFY(stop->isHidden() && !stop->isEnabled() && send->isEnabled());
    QTRY_VERIFY(!view.findChild<QLabel*>("agentThinkingCard"));
    QCOMPARE(editor->toPlainText(), QString("next draft"));
    send->click();
    QCOMPARE(source->commands.size(), std::size_t(2));
    source->emitEvent(MaiConversationActivity{"turn-b", true});
    source->emitEvent(MaiConversationInputReceipt{source->commands.back().requestId, "second-id"});
    source->emitEvent(MaiConversationTurnOutcome{"turn-a", MaiConversationTurnState::Failed});
    QTRY_VERIFY(editor->toPlainText().isEmpty());
    QCoreApplication::processEvents();
    QVERIFY(stop->isHidden() && !stop->isEnabled());
    prompt.id = "second-id";
    prompt.turnId = "turn-b";
    source->emitEvent(prompt);
    QTRY_VERIFY(stop->isEnabled() && !stop->isHidden());
}

void ConversationSourceViewTest::enterSubmitsOnlyAfterInputMethodCompositionAndFailurePreservesDraft() {
    auto source = std::make_shared<OwnedSource>();
    ConversationSourceView view;
    view.setSource(source, {"owned", "account", "thread"});
    auto* editor = view.findChild<ComposerTextEdit*>("conversationSourceComposer");
    auto* send = view.findChild<QPushButton*>("conversationSourceSend");
    QVERIFY(editor && send);
    QCoreApplication::processEvents();
    QVERIFY(!send->isEnabled());
    editor->setPlainText("Owned composed draft");
    QInputMethodEvent composing(QStringLiteral("owned-preedit"), {});
    QCoreApplication::sendEvent(editor, &composing);
    QTest::keyClick(editor, Qt::Key_Return);
    QCOMPARE(source->commands.size(), std::size_t(0));
    QInputMethodEvent committed;
    QCoreApplication::sendEvent(editor, &committed);
    editor->setPlainText("Owned composed draft");
    QTest::keyClick(editor, Qt::Key_Return);
    QCOMPARE(source->commands.size(), std::size_t(1));
    source->emitEvent(MaiConversationFailure{source->commands.back().requestId, "not_queued", "Owned failure"});
    QTRY_VERIFY(send->isEnabled());
    QCOMPARE(editor->toPlainText(), QStringLiteral("Owned composed draft"));
}
void ConversationSourceViewTest::delayedHistoryCannotRewindLiveTextOrRestoreRemovedContent() {
    auto source = std::make_shared<OwnedSource>();
    source->history = true;
    ConversationSourceView view;
    view.setSource(source, {"owned", "account", "thread"});
    QTRY_COMPARE(source->commands.size(), std::size_t(1));
    QVERIFY(std::holds_alternative<MaiConversationHistoryRead>(source->commands.front().body));
    const auto request = source->commands.front().requestId;
    MaiConversationMessage live;
    live.id = "original-message";
    live.parts.push_back({"original-part", MaiConversationPartKind::Text, "New live body"});
    source->emitEvent(live);
    source->emitEvent(MaiConversationMessageRemoved{"removed-message"});
    auto old = live;
    old.parts.front().text = "Old stored body";
    auto hidden = live;
    hidden.id = "removed-message";
    hidden.parts.front().id = "removed-part";
    hidden.parts.front().text = "Must remain removed";
    source->emitEvent(MaiConversationHistoryResult{request, {old, hidden}, {}, false});
    QTRY_COMPARE(sourceRows(view).size(), qsizetype(1));
    auto* body = sourceRows(view).front()->findChild<MarkdownLabel*>("messageMarkdownView");
    QVERIFY(body);
    QCOMPARE(body->markdown(), QStringLiteral("New live body"));
}
void ConversationSourceViewTest::displaySnapshotAndAnOlderOutcomeCannotAdmitANewDraft() {
    auto source = std::make_shared<OwnedSource>();
    ConversationSourceView view;
    view.setSource(source, {"owned", "account", "thread"});
    auto* editor = view.findChild<ComposerTextEdit*>("conversationSourceComposer");
    auto* send = view.findChild<QPushButton*>("conversationSourceSend");
    QVERIFY(editor && send);
    editor->setPlainText("Owned new draft");
    QTRY_VERIFY(send->isEnabled());
    send->click();
    const auto request = source->commands.back().requestId;
    MaiConversationMessage prior;
    prior.id = "owned-prior-input";
    prior.parts.push_back({"owned-prior-part", MaiConversationPartKind::Text, "Owned prior body"});
    MaiConversationLiveSnapshot snapshot;
    snapshot.messages.push_back(prior);
    snapshot.activity = {"owned-prior-turn", true};
    QSignalSpy finished(&view, &ConversationSourceView::turnFinished);
    source->emitEvent(snapshot);
    QTRY_COMPARE(sourceRows(view).size(), qsizetype(1));
    QCOMPARE(editor->toPlainText(), QStringLiteral("Owned new draft"));
    QVERIFY(!send->isEnabled());
    QCOMPARE(finished.size(), 0);
    source->emitEvent(MaiConversationTurnOutcome{"owned-prior-turn", MaiConversationTurnState::Completed});
    QTRY_COMPARE(finished.size(), 1);
    QCOMPARE(editor->toPlainText(), QStringLiteral("Owned new draft"));
    QVERIFY(!send->isEnabled());
    source->emitEvent(MaiConversationInputReceipt{request, "owned-new-core-input"});
    QTRY_VERIFY(editor->toPlainText().isEmpty());
}
void ConversationSourceViewTest::permissionChoicesAdaptWithoutChangingScope() {
    auto source = std::make_shared<OwnedSource>();
    source->approvals = true;
    ConversationSourceView view;
    view.setSource(source, {"owned", "account", "thread"});
    view.resize(820, 560);
    view.show();
    QCoreApplication::processEvents();
    MaiConversationApproval approval;
    approval.permissionId = "write-scope";
    approval.title = "修改文件";
    approval.summary = "docs/README.md\n更新项目的运行说明";
    approval.choices = {{"once", "允许一次", MaiConversationPermissionChoiceKind::Approve},
                        {"session", "本会话允许此操作", MaiConversationPermissionChoiceKind::Remember},
                        {"deny", "拒绝", MaiConversationPermissionChoiceKind::Reject}};
    source->emitEvent(approval);
    QTRY_VERIFY(view.findChild<QPushButton*>("approvalApproveOnceButton"));
    auto* once = view.findChild<QPushButton*>("approvalApproveOnceButton");
    auto* session = view.findChild<QPushButton*>("approvalApprovePrefixButton");
    auto* deny = view.findChild<QPushButton*>("approvalRejectButton");
    auto* area = view.findChild<QScrollArea*>("approvalArea");
    QVERIFY(once && session && deny && area);
    QTRY_VERIFY(once->isVisible() && once->y() == deny->y() && once->width() < 180);
    auto* body = view.findChild<QPlainTextEdit*>("approvalDescription");
    QVERIFY(body);
    QCoreApplication::processEvents();
    QTRY_COMPARE(body->verticalScrollBar()->maximum(), 0);
    QTRY_VERIFY(area->height() <= area->widget()->sizeHint().height() + 1);
    QTRY_VERIFY(area->height() - deny->mapTo(area, QPoint(0, deny->height())).y() < 18);
    QTRY_VERIFY(area->parentWidget()->height() - area->geometry().bottom() <= 10);
    const auto path = qEnvironmentVariable("MAICHAT_SCOPE_PREVIEW");
    if (!path.isEmpty()) QVERIFY(view.grab().save(path + ".wide.png"));
    view.resize(320, 560);
    QTRY_VERIFY(once->geometry().bottom() < session->y() && session->geometry().bottom() < deny->y());
    QTRY_COMPARE(once->width(), session->width());
    QTRY_COMPARE(area->verticalScrollBar()->maximum(), 0);
    for (auto* button : {once, session, deny}) {
        QTRY_VERIFY(area->viewport()->rect().contains(QRect(button->mapTo(area->viewport(), QPoint()), button->size())));
    }
    if (!path.isEmpty()) QVERIFY(view.grab().save(path + ".narrow.png"));
    view.resize(820, 560);
    QTRY_COMPARE(once->y(), deny->y());
    session->click();
    QCOMPARE(source->commands.size(), std::size_t(1));
    QCOMPARE(std::get<MaiConversationPermissionDecision>(source->commands.back().body).choiceKey, std::string("session"));
}

void ConversationSourceViewTest::sendApprovalShowsMessageAndNoWireArguments() {
    auto source = std::make_shared<OwnedSource>();
    source->approvals = true;
    ConversationSourceView view;
    view.resize(810, 510);
    view.setSource(source, {"owned", "account", "thread"});
    view.show();
    QCoreApplication::processEvents();
    MaiConversationApproval approval;
    approval.permissionId = "review-send";
    approval.title = "工具审批";
    approval.summary = "maichat_send_text\n"
        R"({"peer_id":"测试电脑","text":"请在新分支继续验证，旧分支不用再更新。\n\n完成后把测试结果和代码链接发给我。如果遇到问题，请先告诉我。"})";
    approval.choices.push_back({"allow", "仅允许本次", MaiConversationPermissionChoiceKind::Approve});
    approval.choices.push_back({"deny", "拒绝", MaiConversationPermissionChoiceKind::Reject});
    source->emitEvent(approval);
    QTRY_VERIFY(view.findChild<QLabel*>("approvalRecipient"));
    auto* body = view.findChild<QPlainTextEdit*>("approvalDescription");
    QVERIFY(body && body->isVisible() && body->isReadOnly());
    QCOMPARE(body->toPlainText(), QStringLiteral("请在新分支继续验证，旧分支不用再更新。\n\n"
                                                "完成后把测试结果和代码链接发给我。如果遇到问题，请先告诉我。"));
    QVERIFY(!view.findChild<QPushButton*>("approvalShowParameters"));
    auto* refuse = view.findChild<QPushButton*>("approvalRejectButton");
    QVERIFY(refuse && refuse->isVisible());
    auto* area = view.findChild<QScrollArea*>("approvalArea");
    QVERIFY(area);
    auto* allow = view.findChild<QPushButton*>("approvalApproveOnceButton");
    QVERIFY(allow && allow->isVisible());
    QTRY_VERIFY(area->height() <= area->widget()->sizeHint().height() + 1);
    QVERIFY(allow->width() + refuse->width() < area->width() / 2);
    QVERIFY(allow->height() < UiZoom::s(38));
    QCOMPARE(allow->height(), refuse->height());
    QVERIFY(allow->geometry().right() < refuse->geometry().left());
    QVERIFY(refuse->mapTo(area, QPoint(refuse->width(), 0)).x() > area->width() - UiZoom::s(42));
    QTRY_VERIFY(area->parentWidget()->height() - area->geometry().bottom() <= 10);
    QVERIFY(area->height() - refuse->mapTo(area, QPoint(0, refuse->height())).y() < 18);
    if (const QString path = qEnvironmentVariable("MAICHAT_SEND_PREVIEW"); !path.isEmpty()) {
        QCoreApplication::processEvents();
        QVERIFY(view.grab().save(path));
    }
    refuse->click();
    QCOMPARE(source->commands.size(), std::size_t(1));
    const auto& choice = std::get<MaiConversationPermissionDecision>(source->commands.back().body);
    QCOMPARE(choice.permissionId, approval.permissionId);
    QCOMPARE(choice.choiceKey, std::string("deny"));
}

void ConversationSourceViewTest::approvalControlUsesTheOriginalTargetAndDoesNotCreateAMessage() {
    auto source = std::make_shared<OwnedSource>();
    source->approvals = true;
    ConversationSourceView view;
    view.setSource(source, {"owned", "account", "thread"});
    QCoreApplication::processEvents();
    MaiConversationApproval approval;
    approval.permissionId = "original-core-callback";
    approval.title = "Owned approval";
    approval.summary = "Owned exact command and scope";
    approval.choices.push_back({"original-choice", "Owned allow once", MaiConversationPermissionChoiceKind::Approve});
    QSignalSpy finished(&view, &ConversationSourceView::turnFinished);
    auto* timeline = view.findChild<MarkdownView*>();
    source->emitEvent(MaiConversationActivity{"owned", true});
    QCoreApplication::processEvents();
    QVERIFY(!timeline->contains("creator-turn-notice"));
    MaiConversationMessage input;
    input.id = "remote-user";
    input.turnId = "owned";
    input.role = MaiConversationRole::User;
    input.direction = MaiConversationDirection::Outgoing;
    input.parts.push_back({"part", MaiConversationPartKind::Text, "remote input"});
    source->emitEvent(input);
    QTRY_VERIFY(timeline->contains("creator-turn-notice"));
    source->emitEvent(approval);
    QTRY_VERIFY(view.findChild<QPushButton*>("approvalApproveOnceButton"));
    QVERIFY(!timeline->contains("creator-turn-notice"));
    auto* details = view.findChild<QPlainTextEdit*>("approvalDescription");
    QVERIFY(details && details->isReadOnly());
    QVERIFY(details->toPlainText().contains(QString::fromStdString(approval.summary)));
    const auto rows = sourceRows(view);
    QCOMPARE(rows.size(), qsizetype(2));
    QCOMPARE(std::count_if(rows.cbegin(),rows.cend(),[](auto* row) { return row->logicalMessageId().isEmpty(); }),1);
    view.findChild<QPushButton*>("approvalApproveOnceButton")->click();
    QCOMPARE(source->commands.size(), std::size_t(1));
    const auto& decision = std::get<MaiConversationPermissionDecision>(source->commands.back().body);
    QCOMPARE(decision.permissionId, approval.permissionId);
    QCOMPARE(decision.choiceKey, std::string("original-choice"));
    QCOMPARE(finished.size(), 0);
    source->emitEvent(MaiConversationApprovalRemoved{approval.permissionId});
    QTRY_VERIFY(!view.findChild<QPlainTextEdit*>("approvalDescription"));
    QTRY_VERIFY(timeline->contains("creator-turn-notice"));
    QCOMPARE(finished.size(), 0);  // Prompt withdrawal is not task completion.
    source->emitEvent(MaiConversationTurnOutcome{"owned", MaiConversationTurnState::Completed});
    QTRY_VERIFY(!timeline->contains("creator-turn-notice"));
    QCOMPARE(finished.size(), 1);
}
void ConversationSourceViewTest::switchingSourcesPermanentlyExpiresTheOldApprovalLease() {
    auto a = std::make_shared<OwnedSource>(), b = std::make_shared<OwnedSource>();
    a->approvals = b->approvals = true;
    ConversationSourceView view;
    view.setSource(a, {"owned", "account", "A"});
    QCoreApplication::processEvents();
    MaiConversationApproval approval;
    approval.permissionId = "original-core-callback";
    approval.choices.push_back({"original-choice", "Owned allow", MaiConversationPermissionChoiceKind::Approve});
    a->emitEvent(approval);
    QTRY_COMPARE(sourceRows(view).size(), qsizetype(1));
    const auto lease = sourceRows(view).front()->actionLease();
    QVERIFY(lease());
    const auto stale = a->handler;
    const auto scope = a->scope;
    view.setSource(b, {"owned", "account", "B"});
    QVERIFY(!lease());
    stale({scope, 100, approval});
    QCoreApplication::processEvents();
    QVERIFY(!view.findChild<QPushButton*>("approvalApproveOnceButton"));
    view.setSource(a, {"owned", "account", "A"});
    QCoreApplication::processEvents();
    QVERIFY(!lease());
    QCOMPARE(a->commands.size(), std::size_t(0));
}
QTEST_MAIN(ConversationSourceViewTest)
#include "ConversationSourceViewTest.moc"

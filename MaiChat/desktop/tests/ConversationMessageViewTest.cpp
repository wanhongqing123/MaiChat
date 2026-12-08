// Owned widget contracts only: never show a window, capture a screen, start an
// App, touch real account data or call a model provider.
#include "ui/ConversationMessageView.h"

#include <QAction>
#include <QApplication>
#include <QClipboard>
#include <QFile>
#include <QImage>
#include <QLabel>
#include <QLayout>
#include <QMimeData>
#include <QPushButton>
#include <QTemporaryDir>
#include <QTest>
#include <QThreadPool>
#include <QSemaphore>
#include <QScopeGuard>
#include <QFutureWatcher>
#include <type_traits>
#include <QMouseEvent>
#include <QtMath>
#include <QDesktopServices>
#include <QUrl>

#include "agent/RemoteIMToolCardWidget.h"
#include "agent/AgentToolDetailRow.h"
#include "markdown/MarkdownLabel.h"
#include "markdown/MarkdownCodeCopyButtons.h"
#include "markdown/MarkdownLayout.h"
#include "ui/ConversationMessageActions.h"
#include "widgets/ActionPopup.h"

class OwnedFileUrlReceiver final : public QObject {
    Q_OBJECT
public:
    QUrl value;
public slots:
    void receive(const QUrl& url) {
        value = url;
    }
};

class ConversationMessageViewTest : public QObject {
    Q_OBJECT
private slots:
    void textKeepsItsIdentityRawSourceAndInlineTime();
    void attachmentsKeepTimeInsideTheSameBubble_data();
    void attachmentsKeepTimeInsideTheSameBubble();
    void quoteAndToolDisclosureAreOwnedByTheRow();
    void approvalsUseProjectedState_data();
    void approvalsUseProjectedState();
    void menuOrderAndOwnerLifetimeAreShared();
    void clipboardPreparationUsesOwnedFiles();
    void lateCaptionKeepsTheAttachmentAndTimestamp();
    void retainedOwnerCannotInvokeActionsForAnOldSource();
    void asynchronousCopiesRecheckTheSource_data();
    void asynchronousCopiesRecheckTheSource();
    void streamingCodePreservesReadingState_data();
    void streamingCodePreservesReadingState();
    void replacementDoesNotRetainAnOldSelection();
    void opaqueSourceTargetsDoNotRequireSdkIds_data();
    void opaqueSourceTargetsDoNotRequireSdkIds();
    void rebindExpiresOldActionsAndCopies_data();
    void rebindExpiresOldActionsAndCopies();
    void timestampMovesOnlyBetweenLogicalTailFragments();
    void permissionStateUpdatesKeepTheBody();
    void deferredQuoteDoesNotReviveAfterRebind();
    void typedToolFieldsUseTheHostPagingBoundary();
    void pendingImageHasAnExplicitStablePlaceholder();
    void lateAttachmentValuesKeepTheirRow_data();
    void lateAttachmentValuesKeepTheirRow();
    void livePermissionAttachesAndRetractsWithoutRebuildingContent();
    void latePermissionMovesInlineTimeWithoutReplacingBody();
};

static ConversationMessageView::Presentation textPresentation();

namespace {
template <class Actions, class = void>
struct HasSourceGuard : std::false_type {};
template <class Actions>
struct HasSourceGuard<Actions, std::void_t<decltype(std::declval<Actions&>().isCurrent)>> : std::true_type {};
template <class Actions>
void sourceGuard(Actions& actions, const std::function<bool()>& current) {
    if constexpr (HasSourceGuard<Actions>::value) actions.isCurrent = current;
}
// Run the same stale-owner behavior against the former two-argument boundary
// and the new source-aware one; availability of a field is not the assertion.
template <class Copy>
void invokeCopy(Copy copy, const QString& path, QWidget* owner, const std::function<bool()>& current) {
    if constexpr (std::is_invocable_v<Copy, const QString&, QWidget*, const std::function<bool()>&>)
        copy(path, owner, current);
    else
        copy(path, owner);
}
}  // namespace

void ConversationMessageViewTest::latePermissionMovesInlineTimeWithoutReplacingBody() {
    auto value = textPresentation();
    value.message.direction = RemoteIMMessageDirection::Incoming;
    ConversationMessageView::Actions actions;
    actions.isCurrent = [] { return true; };
    ConversationMessageView row(value, actions);
    auto* body = row.findChild<MarkdownLabel*>();
    QVERIFY(body->plainText().endsWith(value.timestamp));
    ConversationMessageView::Permission permission;
    permission.targetId = "per_late_source";
    permission.choices = {{ConversationMessageView::PermissionChoiceKind::Approve, "approved", "同意本次"},
                          {ConversationMessageView::PermissionChoiceKind::Reject, "denied", "拒绝"}};
    row.updatePermission(permission);
    QCOMPARE(row.findChild<MarkdownLabel*>(), body);
    QVERIFY(!body->plainText().contains(value.timestamp));
    QVERIFY(row.findChild<QLabel*>(QStringLiteral("messageTimeLabel")));
    row.updatePermission(std::nullopt);
    QCOMPARE(row.findChild<MarkdownLabel*>(), body);
    QVERIFY(body->plainText().endsWith(value.timestamp));
    QVERIFY(!row.findChild<QLabel*>(QStringLiteral("messageTimeLabel")));
}

void ConversationMessageViewTest::livePermissionAttachesAndRetractsWithoutRebuildingContent() {
    auto value = textPresentation();
    value.message.direction = RemoteIMMessageDirection::Incoming;
    ConversationToolPresentation tool;
    tool.messageId = "msg_real";
    tool.partId = value.message.id;
    tool.toolName = "exec_command";
    tool.state = "running";
    tool.fields[ConversationToolField::Output].text = "owned output";
    value.tool = tool;
    value.quote = ConversationMessageView::Quote{"msg_quote", {}, "owned snapshot"};
    QStringList targets;
    ConversationMessageView::Actions actions;
    actions.isCurrent = [] { return true; };
    actions.decidePermission = [&](const auto& decision) { targets.append(decision.targetId); };
    ConversationMessageView row(value, actions);
    auto* card = row.findChild<RemoteIMToolCardWidget*>();
    auto* time = row.findChild<QLabel*>(QStringLiteral("messageTimeLabel"));
    auto* quote = row.findChild<QWidget*>(QStringLiteral("messageQuoteBlock"));
    QVERIFY(card && time && quote);
    const auto before = row.actionLease();
    ConversationMessageView::Permission permission;
    permission.targetId = "per_live_actual";
    permission.choices = {{ConversationMessageView::PermissionChoiceKind::Approve, "approved", "同意本次"},
                          {ConversationMessageView::PermissionChoiceKind::Reject, "denied", "拒绝"}};
    row.updatePermission(permission);
    QVERIFY(!before());
    auto* old = row.findChild<QPushButton*>(QStringLiteral("approvalApproveOnceButton"));
    QVERIFY(old);
    old->click();
    QCOMPARE(targets, QStringList({permission.targetId}));
    const auto lease = row.actionLease();
    permission.targetId = "per_second_actual";
    row.updatePermission(permission);
    QVERIFY(!lease());
    old->click();
    QCOMPARE(targets.size(), 1);
    row.findChild<QPushButton*>(QStringLiteral("approvalApproveOnceButton"))->click();
    QCOMPARE(targets.last(), permission.targetId);
    const auto active = row.actionLease();
    row.updatePermission(std::nullopt);
    QVERIFY(!active());
    QVERIFY(!row.findChild<QPushButton*>(QStringLiteral("approvalApproveOnceButton")));
    QCOMPARE(row.findChild<RemoteIMToolCardWidget*>(), card);
    QCOMPARE(row.findChild<QLabel*>(QStringLiteral("messageTimeLabel")), time);
    QCOMPARE(row.findChild<QWidget*>(QStringLiteral("messageQuoteBlock")), quote);
}

void ConversationMessageViewTest::lateAttachmentValuesKeepTheirRow_data() {
    QTest::addColumn<int>("kind");
    QTest::newRow("image") << 0;
    QTest::newRow("voice") << 1;
    QTest::newRow("video") << 2;
    QTest::newRow("file") << 3;
}

void ConversationMessageViewTest::lateAttachmentValuesKeepTheirRow() {
    QFETCH(int, kind);
    QTemporaryDir directory;
    const QString imagePath = directory.filePath(QStringLiteral("owned.png"));
    QImage image(12, 8, QImage::Format_ARGB32);
    image.fill(Qt::green);
    QVERIFY(image.save(imagePath));
    auto value = textPresentation();
    value.message.hasImage = kind == 0;
    value.message.hasVoice = kind == 1;
    value.message.hasVideo = kind == 2;
    value.message.hasFile = kind == 3;
    value.attachmentState = ConversationMessageView::AttachmentState::Pending;
    const QString object = kind == 0   ? QStringLiteral("messageImageLabel")
                           : kind == 1 ? QStringLiteral("messageVoiceButton")
                           : kind == 2 ? QStringLiteral("messageVideoButton")
                                       : QStringLiteral("messageFileButton");
    RemoteIMMessage ready = value.message;
    QString expected;
    if (kind == 0) {
        ready.image = {imagePath, 12, 8, 100};
        expected = imagePath;
    }
    if (kind == 1) {
        expected = directory.filePath(QStringLiteral("owned.wav"));
        QVERIFY(QFile::copy(QFINDTESTDATA("../../../MaiAgent/third_party/lame/testcase.wav"), expected));
        ready.voice = {expected, 17};
    }
    if (kind == 2) {
        expected = directory.filePath(QStringLiteral("owned.mp4"));
        QVERIFY(QFile::copy(QFINDTESTDATA("../../../MaiAgent/Graphics/tests/fixtures/tiny-red.mp4"), expected));
        ready.video = {expected, QStringLiteral("late.mp4"), imagePath, 42, 100};
    }
    if (kind == 3) {
        expected = directory.filePath(QStringLiteral("owned.md"));
        QFile file(expected);
        QVERIFY(file.open(QIODevice::WriteOnly));
        file.write("owned attachment");
        file.close();
        ready.file = {expected, QStringLiteral("late.md"), QStringLiteral("text/markdown"), 16};
    }
    int previews = 0, retries = 0;
    ConversationMessageView::Actions actions;
    actions.isCurrent = [] { return true; };
    actions.previewImage = [&](const QString& path, QWidget*) {
        QCOMPARE(path, expected);
        ++previews;
    };
    actions.previewVideo = [&](const auto& file) {
        QCOMPARE(file.localPath, expected);
        ++previews;
    };
    actions.previewFile = [&](const auto& file) {
        QCOMPARE(file.localPath, expected);
        QCOMPARE(file.fileName, QStringLiteral("late.md"));
        ++previews;
    };
    actions.retryAttachment = [&] { ++retries; };
    ConversationMessageView row(value, actions);
    auto* control = row.findChild<QWidget*>(object);
    QVERIFY(control);
    auto* time = row.findChild<QLabel*>(QStringLiteral("messageTimeLabel"));
    QVERIFY(time);
    auto* body = row.findChild<MarkdownLabel*>();
    const auto lease = row.actionLease();
    QVERIFY(row.updateAttachment(ready, ConversationMessageView::AttachmentState::Ready));
    QCOMPARE(row.findChild<QWidget*>(object), control);
    QCOMPARE(row.findChild<QLabel*>(QStringLiteral("messageTimeLabel")), time);
    QCOMPARE(row.findChild<MarkdownLabel*>(), body);
    QVERIFY(lease());
    OwnedFileUrlReceiver receiver;
    if (kind == 1) QDesktopServices::setUrlHandler(QStringLiteral("file"), &receiver, "receive");
    const auto reset = qScopeGuard([&] {
        if (kind == 1) QDesktopServices::unsetUrlHandler(QStringLiteral("file"));
    });
    const auto activate = [&] {
        if (auto* button = qobject_cast<QPushButton*>(control))
            button->click();
        else {
            QMouseEvent event(QEvent::MouseButtonRelease, QPointF(1, 1), QPointF(1, 1), Qt::LeftButton, Qt::NoButton,
                              Qt::NoModifier);
            QApplication::sendEvent(control, &event);
        }
    };
    if (kind == 0) {
        auto* label = qobject_cast<QLabel*>(control);
        QTRY_VERIFY(!label->pixmap().isNull());
    }
    activate();
    if (kind == 1)
        QCOMPARE(receiver.value.toLocalFile(), expected);
    else
        QCOMPARE(previews, 1);
    auto foreign = ready;
    foreign.id = QStringLiteral("different-fragment");
    QVERIFY(!row.updateAttachment(foreign, ConversationMessageView::AttachmentState::Ready));
    QVERIFY(row.updateAttachment(ready, ConversationMessageView::AttachmentState::Failed));
    activate();
    QCOMPARE(retries, 1);
    QCOMPARE(row.findChild<QWidget*>(object), control);
    QCOMPARE(row.findChild<QLabel*>(QStringLiteral("messageTimeLabel")), time);
    if (kind == 0)
        QCOMPARE(qobject_cast<QLabel*>(control)->text(), QStringLiteral("图片加载失败"));
    else if (kind == 2)
        QVERIFY(control->toolTip().contains(QStringLiteral("视频加载失败")));
    else
        QVERIFY(qobject_cast<QPushButton*>(control)->text().contains(QStringLiteral("加载失败")));
}

void ConversationMessageViewTest::pendingImageHasAnExplicitStablePlaceholder() {
    auto value = textPresentation();
    value.message.hasImage = true;
    value.message.text.clear();
    value.attachmentState = ConversationMessageView::AttachmentState::Pending;
    ConversationMessageView row(value, {});
    auto* image = row.findChild<QLabel*>(QStringLiteral("messageImageLabel"));
    QVERIFY(image);
    QCOMPARE(image->text(), QStringLiteral("正在加载图片…"));
    QVERIFY(image->minimumWidth() > 0 && image->minimumHeight() > 0);
}

void ConversationMessageViewTest::typedToolFieldsUseTheHostPagingBoundary() {
    auto value = textPresentation();
    QVERIFY(!value.message.hasToolCard);
    QVERIFY(value.toolCard.isEmpty());
    ConversationToolPresentation tool;
    tool.messageId = "msg_real_source";
    tool.partId = "prt_real_source";
    tool.toolName = "exec_command";
    tool.displayName = "Shell";
    tool.state = "completed";
    const QString first = QStringLiteral("owned-first-") + QStringLiteral("x").repeated(9000);
    tool.fields[ConversationToolField::Output] = {first, QStringLiteral("继续加载"), true, true, true, false};
    value.tool = tool;
    value.toolExpanded = true;
    int reads = 0;
    bool current = true;
    ConversationMessageView* target = nullptr;
    ConversationMessageView::Actions actions;
    actions.isCurrent = [&] { return current; };
    actions.loadToolField = [&](const ConversationToolFieldRequest& request) {
        QCOMPARE(request.messageId, tool.messageId);
        QCOMPARE(request.partId, tool.partId);
        QCOMPARE(request.field, ConversationToolField::Output);
        ++reads;
        auto page = tool;
        page.fields[ConversationToolField::Output].text += QStringLiteral("-owned-backend-next-page");
        page.fields[ConversationToolField::Output].canLoad = false;
        target->updateToolPresentation(page);
    };
    ConversationMessageView row(value, actions);
    target = &row;
    auto* card = row.findChild<RemoteIMToolCardWidget*>();
    QVERIFY(card);
    QVERIFY(card->card().isEmpty());
    QLabel* output = nullptr;
    QPushButton* more = nullptr;
    for (auto* label : row.findChildren<QLabel*>(QStringLiteral("remoteAgentToolFieldText")))
        if (label->property("detailField") == QStringLiteral("output")) output = label;
    for (auto* button : row.findChildren<QPushButton*>(QStringLiteral("remoteAgentToolFieldMore")))
        if (button->property("detailField") == QStringLiteral("output")) more = button;
    QVERIFY(output && more);
    QCOMPARE(output->text(), first);
    output->setSelection(0, 5);
    current = false;
    more->click();
    QCOMPARE(reads, 0);
    current = true;
    more->click();
    QCOMPARE(reads, 1);
    QCOMPARE(row.findChild<RemoteIMToolCardWidget*>(), card);
    QCOMPARE(output->selectedText(), QStringLiteral("owned"));
    QVERIFY(output->text().endsWith(QStringLiteral("-owned-backend-next-page")));
    QVERIFY(more->isHidden());
    auto foreign = tool;
    foreign.partId = "prt_foreign";
    row.updateToolPresentation(foreign);
    QVERIFY(output->text().endsWith(QStringLiteral("-owned-backend-next-page")));
    QCOMPARE(AgentToolDetailRow::displayFields(), QStringList({"input", "cwd", "output", "error"}));
    QCOMPARE(AgentToolDetailRow::fields(), QStringList({"input", "output", "error"}));
}

void ConversationMessageViewTest::opaqueSourceTargetsDoNotRequireSdkIds_data() {
    QTest::addColumn<bool>("permission");
    QTest::newRow("core-quote") << false;
    QTest::newRow("core-permission") << true;
}

void ConversationMessageViewTest::opaqueSourceTargetsDoNotRequireSdkIds() {
    QFETCH(bool, permission);
    auto value = textPresentation();
    value.message.direction = RemoteIMMessageDirection::Incoming;
    QVERIFY(!value.message.hasQuote && !value.message.hasApprovalRequest);
    QVERIFY(value.message.quote.msgId.isEmpty() && value.message.approvalRequest.token.isEmpty());
    if (permission) {
        ConversationMessageView::Permission request;
        request.targetId = QStringLiteral("per_actual-core-request");
        request.choices = {
            {ConversationMessageView::PermissionChoiceKind::Approve, QStringLiteral("approved"),
             QStringLiteral("同意本次")},
            {ConversationMessageView::PermissionChoiceKind::Reject, QStringLiteral("denied"), QStringLiteral("拒绝")}};
        value.permission = request;
    } else
        value.quote = ConversationMessageView::Quote{QStringLiteral("msg_actual-core-target"), QStringLiteral("source"),
                                                     QStringLiteral("real source snapshot")};
    ConversationMessageView::Actions actions;
    actions.isCurrent = [] { return true; };
    ConversationMessageView row(value, actions);
    if (permission)
        QVERIFY(row.findChild<QPushButton*>(QStringLiteral("approvalApproveOnceButton")));
    else
        QVERIFY(row.findChild<QWidget*>(QStringLiteral("messageQuoteBlock")));
}

void ConversationMessageViewTest::rebindExpiresOldActionsAndCopies_data() {
    QTest::addColumn<bool>("image");
    QTest::newRow("image-aba") << true;
    QTest::newRow("file-aba") << false;
}

void ConversationMessageViewTest::rebindExpiresOldActionsAndCopies() {
    QFETCH(bool, image);
    QTemporaryDir directory;
    const QString path = directory.filePath(QStringLiteral("owned.png"));
    QImage pixels(2, 3, QImage::Format_ARGB32);
    pixels.fill(Qt::blue);
    QVERIFY(pixels.save(path));
    bool available = true;
    int oldReplies = 0, newReplies = 0;
    ConversationMessageView::Actions first;
    first.isCurrent = [&] { return available; };
    first.reply = [&] { ++oldReplies; };
    ConversationMessageView row(textPresentation(), first);
    auto* body = row.findChild<MarkdownLabel*>();
    body->selectAll();
    const QString selection = body->selectedText();
    const QPointer<QAction> oldRaw = row.findChild<QAction*>(QStringLiteral("copyOriginalDataAction"));
    const auto oldLease = row.actionLease();
    ActionPopup oldMenu(&row);
    ConversationMessageActions::Callbacks oldCallbacks;
    oldCallbacks.isCurrent = oldLease;
    oldCallbacks.reply = first.reply;
    ConversationMessageActions::populate(oldMenu, &row, oldCallbacks);
    auto* oldReply = oldMenu.findChild<QAction*>(QStringLiteral("messageReplyAction"));
    QVERIFY(oldReply);
    auto* pool = QThreadPool::globalInstance();
    const int threads = pool->maxThreadCount();
    pool->setMaxThreadCount(1);
    QSemaphore entered, release;
    pool->start([&] {
        entered.release();
        release.acquire();
    });
    const auto finish = qScopeGuard([&] {
        release.release();
        pool->waitForDone();
        pool->setMaxThreadCount(threads);
    });
    QVERIFY(entered.tryAcquire(1, 2000));
    QApplication::clipboard()->setText(QStringLiteral("owned sentinel"));
    if (image)
        ConversationMessageActions::copyImage(path, &row, oldLease);
    else
        ConversationMessageActions::copyFile(path, &row, oldLease);
    available = false;
    ConversationMessageView::Actions next;
    next.isCurrent = [&] { return available; };
    next.reply = [&] { ++newReplies; };
    row.updateActions(next);
    available = true;  // retained A->B->A, same mutable predicate returns true again
    QVERIFY(!oldLease());
    QVERIFY(row.actionLease()());
    QCOMPARE(row.findChild<MarkdownLabel*>(), body);
    QCOMPARE(body->selectedText(), selection);
    oldReply->trigger();
    QCOMPARE(oldReplies, 0);
    QCOMPARE(newReplies, 0);
    if (oldRaw) oldRaw->trigger();
    QCOMPARE(QApplication::clipboard()->text(), QStringLiteral("owned sentinel"));
    auto* raw = row.findChild<QAction*>(QStringLiteral("copyOriginalDataAction"));
    QVERIFY(raw);
    QVERIFY(raw != oldRaw.data());
    raw->trigger();
    QCOMPARE(QApplication::clipboard()->text(), textPresentation().message.text);
    QApplication::clipboard()->setText(QStringLiteral("owned sentinel"));
    release.release();
    QTRY_VERIFY(row.findChildren<QFutureWatcherBase*>().isEmpty());
    QCOMPARE(QApplication::clipboard()->text(), QStringLiteral("owned sentinel"));
    ActionPopup fresh(&row);
    ConversationMessageActions::Callbacks freshCallbacks;
    freshCallbacks.isCurrent = row.actionLease();
    freshCallbacks.reply = next.reply;
    ConversationMessageActions::populate(fresh, &row, freshCallbacks);
    fresh.findChild<QAction*>(QStringLiteral("messageReplyAction"))->trigger();
    QCOMPARE(newReplies, 1);
    if (image)
        ConversationMessageActions::copyImage(path, &row, row.actionLease());
    else
        ConversationMessageActions::copyFile(path, &row, row.actionLease());
    QTRY_VERIFY(QApplication::clipboard()->mimeData() && QApplication::clipboard()->mimeData()->hasUrls());
}

void ConversationMessageViewTest::timestampMovesOnlyBetweenLogicalTailFragments() {
    auto first = textPresentation();
    auto second = first;
    second.message.id = "part-tail";
    second.timestamp.clear();
    ConversationMessageView a(first, {}), b(second, {});
    auto* bodyA = a.findChild<MarkdownLabel*>();
    auto* bodyB = b.findChild<MarkdownLabel*>();
    a.setTimestamp({});
    b.setTimestamp(first.timestamp);
    QCOMPARE(a.findChild<MarkdownLabel*>(), bodyA);
    QCOMPARE(b.findChild<MarkdownLabel*>(), bodyB);
    QVERIFY(!bodyA->plainText().contains(first.timestamp));
    QVERIFY(bodyB->plainText().endsWith(first.timestamp));
}

void ConversationMessageViewTest::permissionStateUpdatesKeepTheBody() {
    auto value = textPresentation();
    value.message.direction = RemoteIMMessageDirection::Incoming;
    ConversationMessageView::Permission permission;
    permission.targetId = "per_actual-request";
    permission.choices = {{ConversationMessageView::PermissionChoiceKind::Approve, "approved", "同意本次"},
                          {ConversationMessageView::PermissionChoiceKind::Reject, "denied", "拒绝"}};
    value.permission = permission;
    int decisions = 0;
    ConversationMessageView::Actions actions;
    actions.isCurrent = [] { return true; };
    actions.decidePermission = [&](const auto& decision) {
        QCOMPARE(decision.targetId, permission.targetId);
        QCOMPARE(decision.choiceKey, QStringLiteral("approved"));
        ++decisions;
    };
    ConversationMessageView row(value, actions);
    auto* body = row.findChild<MarkdownLabel*>();
    auto* old = row.findChild<QPushButton*>(QStringLiteral("approvalApproveOnceButton"));
    QVERIFY(old);
    old->click();
    QCOMPARE(decisions, 1);
    row.setPermissionState(ConversationMessageView::ApprovalState::Sending);
    QCOMPARE(row.findChild<MarkdownLabel*>(), body);
    QVERIFY(!row.findChild<QPushButton*>(QStringLiteral("approvalApproveOnceButton")));
    QVERIFY(row.findChild<QLabel*>(QStringLiteral("approvalSentLabel")));
    old->click();
    QCOMPARE(decisions, 1);
    row.setPermissionState(ConversationMessageView::ApprovalState::Available);
    row.findChild<QPushButton*>(QStringLiteral("approvalApproveOnceButton"))->click();
    QCOMPARE(decisions, 2);
}

void ConversationMessageViewTest::deferredQuoteDoesNotReviveAfterRebind() {
    auto value = textPresentation();
    value.quote = ConversationMessageView::Quote{"msg_actual-core", {}, "source snapshot"};
    int oldCalls = 0, newCalls = 0;
    ConversationMessageView::Actions actions;
    actions.isCurrent = [] { return true; };
    actions.openQuote = [&](const QString&) { ++oldCalls; };
    ConversationMessageView row(value, actions);
    auto* quote = row.findChild<QWidget*>(QStringLiteral("messageQuoteBlock"));
    QVERIFY(quote);
    const auto release = [&] {
        QMouseEvent event(QEvent::MouseButtonRelease, QPointF(1, 1), QPointF(1, 1), Qt::LeftButton, Qt::NoButton,
                          Qt::NoModifier);
        QApplication::sendEvent(quote, &event);
    };
    release();
    actions.openQuote = [&](const QString& target) {
        QCOMPARE(target, value.quote->targetId);
        ++newCalls;
    };
    row.updateActions(actions);
    QCoreApplication::processEvents();
    QCOMPARE(oldCalls, 0);
    QCOMPARE(newCalls, 0);
    release();
    QCoreApplication::processEvents();
    QCOMPARE(newCalls, 1);
}

void ConversationMessageViewTest::streamingCodePreservesReadingState_data() {
    QTest::addColumn<bool>("keepSelection");
    QTest::newRow("existing-selection") << true;
    QTest::newRow("existing-horizontal-offset") << false;
}

void ConversationMessageViewTest::streamingCodePreservesReadingState() {
    QFETCH(bool, keepSelection);
    auto value = textPresentation();
    value.timestamp.clear();
    value.message.text = QStringLiteral("Before\n\n```text\nHEAD_") + QStringLiteral("0123456789").repeated(12) +
                         QStringLiteral("_TAIL_MARKER\n");  // streaming, unclosed fenced block
    ConversationMessageView::Actions actions;
    actions.isCurrent = [] { return true; };
    ConversationMessageView row(value, actions);
    auto* body = row.findChild<MarkdownLabel*>();
    QVERIFY(body);
    body->resize(260, body->heightForWidth(260));
    MarkdownLayout reference;
    reference.layout(MarkdownDocument::parse(value.message.text), body->theme(), body->width());
    QCOMPARE(reference.codeBlocks().size(), 1);
    const auto& code = reference.codeBlocks().first();
    QVERIFY(code.maximumOffset() > 0);
    const auto mouse = [&](QEvent::Type type, const QPoint& point, Qt::MouseButton button, Qt::MouseButtons buttons) {
        QMouseEvent event(type, QPointF(point), QPointF(point), button, buttons, Qt::NoModifier);
        QApplication::sendEvent(body, &event);
    };
    const auto click = [&](const QPoint& point) {
        mouse(QEvent::MouseButtonPress, point, Qt::LeftButton, Qt::LeftButton);
        mouse(QEvent::MouseButtonRelease, point, Qt::LeftButton, Qt::NoButton);
    };
    click(QPoint(qFloor(code.scrollTrack().right()), qRound(code.scrollTrack().center().y())));
    const QHash<int, qreal> offsets{{0, code.maximumOffset()}};
    const int start = reference.selectableText().indexOf(QStringLiteral("TAIL_MARKER"));
    const auto pointFor = [&](int position) {
        for (int y = qCeil(code.viewport.top()); y <= qFloor(code.viewport.bottom()); ++y)
            for (int x = qCeil(code.viewport.left()); x <= qFloor(code.viewport.right()); ++x)
                if (reference.positionAt(QPointF(x, y), offsets) == position) return QPoint(x, y);
        return QPoint(-1, -1);
    };
    const QPoint from = pointFor(start), to = pointFor(start + 11);
    QVERIFY(from.x() >= 0 && to.x() >= 0);
    const auto selectTail = [&] {
        mouse(QEvent::MouseButtonPress, from, Qt::LeftButton, Qt::LeftButton);
        mouse(QEvent::MouseMove, to, Qt::NoButton, Qt::LeftButton);
        mouse(QEvent::MouseButtonRelease, to, Qt::LeftButton, Qt::NoButton);
    };
    selectTail();
    QCOMPARE(body->selectedText(), QStringLiteral("TAIL_MARKER"));
    if (!keepSelection) body->clearSelection();
    row.updateText(value.message.text + QStringLiteral("owned streamed second line\n"));
    body->resize(260, body->heightForWidth(260));
    if (!keepSelection) selectTail();  // same visible pixels must still address the old tail
    QCOMPARE(body->selectedText(), QStringLiteral("TAIL_MARKER"));
}

void ConversationMessageViewTest::replacementDoesNotRetainAnOldSelection() {
    auto value = textPresentation();
    ConversationMessageView::Actions actions;
    actions.isCurrent = [] { return true; };
    ConversationMessageView row(value, actions);
    auto* body = row.findChild<MarkdownLabel*>();
    body->selectAll();
    QVERIFY(body->hasSelection());
    row.updateText(QStringLiteral("Different replacement"));
    QVERIFY(!body->hasSelection());
    QCOMPARE(body->markdown(), QStringLiteral("Different replacement"));
}

void ConversationMessageViewTest::retainedOwnerCannotInvokeActionsForAnOldSource() {
    bool current = false;
    QWidget owner;
    ActionPopup popup(&owner);
    ConversationMessageActions::Callbacks callbacks;
    int replies = 0;
    callbacks.reply = [&] { ++replies; };
    sourceGuard(callbacks, [&] { return current; });
    ConversationMessageActions::populate(popup, &owner, callbacks);
    auto* reply = popup.findChild<QAction*>(QStringLiteral("messageReplyAction"));
    QVERIFY(reply);
    reply->trigger();
    QCOMPARE(replies, 0);
    current = true;
    reply->trigger();
    QCOMPARE(replies, 1);
    current = false;
    reply->trigger();
    QCOMPARE(replies, 1);

    auto value = textPresentation();
    ConversationMessageView::Actions actions;
    sourceGuard(actions, [&] { return current; });
    ConversationMessageView row(value, actions);
    auto* original = row.findChild<QAction*>(QStringLiteral("copyOriginalDataAction"));
    QVERIFY(original);
    QApplication::clipboard()->setText(QStringLiteral("owned sentinel"));
    original->trigger();
    QCOMPARE(QApplication::clipboard()->text(), QStringLiteral("owned sentinel"));
    auto* body = row.findChild<MarkdownLabel*>();
    QVERIFY(body);
    current = true;
    body->selectAll();
    QVERIFY(body->hasSelection());
    current = false;
    body->copySelection();
    QCOMPARE(QApplication::clipboard()->text(), QStringLiteral("owned sentinel"));
    MarkdownCodeCopyButton code(&owner);
    code.configure(QStringLiteral("owned code"), body->theme(), 1, [&] { return current; });
    code.click();
    QCOMPARE(QApplication::clipboard()->text(), QStringLiteral("owned sentinel"));
    current = true;
    code.click();
    QCOMPARE(QApplication::clipboard()->text(), QStringLiteral("owned code"));
}

void ConversationMessageViewTest::asynchronousCopiesRecheckTheSource_data() {
    QTest::addColumn<bool>("image");
    QTest::newRow("image-retained-owner") << true;
    QTest::newRow("file-retained-owner") << false;
}

void ConversationMessageViewTest::asynchronousCopiesRecheckTheSource() {
    QFETCH(bool, image);
    QTemporaryDir directory;
    const QString path = directory.filePath(QStringLiteral("owned.png"));
    QImage pixels(2, 3, QImage::Format_ARGB32);
    pixels.fill(Qt::blue);
    QVERIFY(pixels.save(path));
    QWidget owner;
    bool current = true;
    auto* pool = QThreadPool::globalInstance();
    const int before = pool->maxThreadCount();
    pool->setMaxThreadCount(1);
    QSemaphore entered, release;
    pool->start([&] {
        entered.release();
        release.acquire();
    });
    const auto finish = qScopeGuard([&] {
        release.release();
        pool->waitForDone();
        pool->setMaxThreadCount(before);
    });
    QVERIFY(entered.tryAcquire(1, 2000));
    QApplication::clipboard()->setText(QStringLiteral("owned sentinel"));
    if (image)
        invokeCopy(&ConversationMessageActions::copyImage, path, &owner, [&] { return current; });
    else
        invokeCopy(&ConversationMessageActions::copyFile, path, &owner, [&] { return current; });
    QVERIFY(!owner.findChildren<QFutureWatcherBase*>().isEmpty());
    current = false;  // same QWidget, different account/session generation
    release.release();
    QTRY_VERIFY(owner.findChildren<QFutureWatcherBase*>().isEmpty());
    QCOMPARE(QApplication::clipboard()->text(), QStringLiteral("owned sentinel"));
    if (image)
        invokeCopy(&ConversationMessageActions::copyImage, path, &owner, [&] { return current; });
    else
        invokeCopy(&ConversationMessageActions::copyFile, path, &owner, [&] { return current; });
    QVERIFY(owner.findChildren<QFutureWatcherBase*>().isEmpty());  // reject before I/O, too
}

static ConversationMessageView::Presentation textPresentation() {
    ConversationMessageView::Presentation value;
    value.message.id = QStringLiteral("part-owned");
    value.logicalMessageId = QStringLiteral("logical-owned");
    value.message.direction = RemoteIMMessageDirection::Outgoing;
    value.message.text = QStringLiteral("**owned text** and `source`");
    value.timestamp = QStringLiteral("12:34");
    value.availableWidth = 720;
    return value;
}

void ConversationMessageViewTest::textKeepsItsIdentityRawSourceAndInlineTime() {
    auto value = textPresentation();
    ConversationMessageView::Actions owned;
    owned.isCurrent = [] { return true; };
    ConversationMessageView row(value, owned);
    QCOMPARE(row.logicalMessageId(), value.logicalMessageId);
    auto* body = row.findChild<MarkdownLabel*>(QStringLiteral("messageMarkdownView"));
    QVERIFY(body);
    QCOMPARE(body->markdown(), value.message.text);
    QCOMPARE(body->property("messageTimestamp").toString(), value.timestamp);
    QVERIFY(body->plainText().contains(QStringLiteral("owned text")));
    QVERIFY(body->plainText().endsWith(value.timestamp));
    QVERIFY(!row.findChild<QLabel*>(QStringLiteral("messageTimeLabel")));
    auto* bubble = row.findChild<QWidget*>(QStringLiteral("messageBubbleOutgoing"));
    QVERIFY(bubble);
    QVERIFY(bubble->maximumWidth() <= value.availableWidth);
    const QString updated = QStringLiteral("**next** `Prepare`` raw");
    row.updateText(updated);
    QCOMPARE(row.findChild<MarkdownLabel*>(QStringLiteral("messageMarkdownView")), body);
    QCOMPARE(body->markdown(), updated);
    auto* original = body->findChild<QAction*>(QStringLiteral("copyOriginalDataAction"));
    QVERIFY(original);
    original->trigger();
    QCOMPARE(QApplication::clipboard()->text(), updated);
    row.setAvailableWidth(340);
    QVERIFY(bubble->maximumWidth() <= 340);
}

void ConversationMessageViewTest::attachmentsKeepTimeInsideTheSameBubble_data() {
    QTest::addColumn<int>("kind");
    QTest::addColumn<bool>("outgoing");
    for (int kind = 0; kind < 3; ++kind) {
        QTest::newRow(qPrintable(QStringLiteral("incoming-%1").arg(kind))) << kind << false;
        QTest::newRow(qPrintable(QStringLiteral("outgoing-%1").arg(kind))) << kind << true;
    }
}

void ConversationMessageViewTest::attachmentsKeepTimeInsideTheSameBubble() {
    QFETCH(int, kind);
    QFETCH(bool, outgoing);
    auto value = textPresentation();
    value.message.direction = outgoing ? RemoteIMMessageDirection::Outgoing : RemoteIMMessageDirection::Incoming;
    value.message.hasImage = kind == 0;
    value.message.hasVideo = kind == 1;
    value.message.hasFile = kind == 2;
    value.message.file.fileName = QStringLiteral("owned-attachment.txt");
    value.message.file.sizeBytes = 1024;
    ConversationMessageView row(value, {});
    auto* bubble = row.findChild<QWidget*>(outgoing ? QStringLiteral("messageBubbleOutgoing")
                                                    : QStringLiteral("messageBubbleIncoming"));
    auto* date = row.findChild<QLabel*>(QStringLiteral("messageTimeLabel"));
    QVERIFY(bubble);
    QVERIFY(date);
    QCOMPARE(date->parentWidget(), bubble);
    QCOMPARE(date->property("messageTimestamp").toString(), value.timestamp);
    row.setAvailableWidth(360);
    QVERIFY(bubble->maximumWidth() <= 360);
    QVERIFY(bubble->maximumWidth() >= 280);
    QVERIFY(!row.findChild<QPushButton*>(QStringLiteral("loadEarlierButton")));
}

void ConversationMessageViewTest::quoteAndToolDisclosureAreOwnedByTheRow() {
    auto value = textPresentation();
    value.quote =
        ConversationMessageView::Quote{QStringLiteral("original-owned"), {}, QStringLiteral("original snapshot")};
    value.message.hasToolCard = true;
    value.toolCard =
        QJsonObject{{QStringLiteral("toolType"), QStringLiteral("commandExecution")},
                    {QStringLiteral("item"), QJsonObject{{QStringLiteral("command"), QStringLiteral("owned command")},
                                                         {QStringLiteral("status"), QStringLiteral("completed")}}}};
    int expansions = 0;
    ConversationMessageView::Actions actions;
    actions.isCurrent = [] { return true; };
    actions.toolExpansionChanged = [&](bool) { ++expansions; };
    ConversationMessageView row(value, actions);
    auto* quote = row.findChild<QWidget*>(QStringLiteral("messageQuoteBlock"));
    QVERIFY(quote);
    QCOMPARE(quote->property("quoteTargetId").toString(), value.quote->targetId);
    auto* card = row.findChild<RemoteIMToolCardWidget*>();
    QVERIFY(card);
    QCOMPARE(card->card(), value.toolCard);
    card->disclosureButton()->click();
    QCOMPARE(expansions, 1);
    QVERIFY(card->isExpanded());
    auto updated = value.toolCard;
    auto item = updated.value(QStringLiteral("item")).toObject();
    item.insert(QStringLiteral("aggregatedOutput"), QStringLiteral("streamed owned output"));
    updated.insert(QStringLiteral("item"), item);
    row.updateToolCard(updated);
    QCOMPARE(row.findChild<RemoteIMToolCardWidget*>(), card);
    QCOMPARE(card->card(), updated);
    QVERIFY(card->isExpanded());
    QCOMPARE(expansions, 1);
}

void ConversationMessageViewTest::approvalsUseProjectedState_data() {
    QTest::addColumn<int>("state");
    for (int state = 0; state < 5; ++state)
        QTest::newRow(qPrintable(QStringLiteral("approval-%1").arg(state))) << state;
}

void ConversationMessageViewTest::approvalsUseProjectedState() {
    QFETCH(int, state);
    auto value = textPresentation();
    value.message.direction = RemoteIMMessageDirection::Incoming;
    ConversationMessageView::Permission permission;
    permission.targetId = QStringLiteral("per-owned");
    permission.choices = {
        {ConversationMessageView::PermissionChoiceKind::Approve, QStringLiteral("approved"),
         QStringLiteral("同意本次")},
        {ConversationMessageView::PermissionChoiceKind::Reject, QStringLiteral("denied"), QStringLiteral("拒绝")}};
    permission.state = static_cast<ConversationMessageView::ApprovalState>(state);
    value.permission = permission;
    int decisions = 0;
    ConversationMessageView::Actions actions;
    actions.isCurrent = [] { return true; };
    actions.decidePermission = [&](const ConversationMessageView::PermissionDecision& decision) {
        QCOMPARE(decision.targetId, QStringLiteral("per-owned"));
        QCOMPARE(decision.choiceKey, QStringLiteral("approved"));
        ++decisions;
    };
    ConversationMessageView row(value, actions);
    auto* approve = row.findChild<QPushButton*>(QStringLiteral("approvalApproveOnceButton"));
    QCOMPARE(approve != nullptr, state == 0);
    if (approve) {
        approve->click();
        QCOMPARE(decisions, 1);
    } else {
        QVERIFY(row.findChild<QLabel*>(QStringLiteral("approvalSentLabel")));
        QCOMPARE(decisions, 0);
    }
}

void ConversationMessageViewTest::menuOrderAndOwnerLifetimeAreShared() {
    auto* owner = new QWidget;
    ActionPopup popup(owner);
    ConversationMessageActions::Callbacks callbacks;
    int replies = 0;
    callbacks.reply = [&] { ++replies; };
    callbacks.isCurrent = [] { return true; };
    callbacks.forward = [] {};
    callbacks.copy = [] {};
    callbacks.copySource = [] {};
    callbacks.copyLink = [] {};
    callbacks.selectAll = [] {};
    ConversationMessageActions::populate(popup, owner, callbacks);
    const auto actions = popup.findChildren<QAction*>(QString(), Qt::FindDirectChildrenOnly);
    QStringList names;
    for (const auto* action : actions) names.append(action->objectName());
    QCOMPARE(names, QStringList({"messageReplyAction", "messageForwardAction", "messageCopyAction",
                                 "copyOriginalDataAction", "messageCopyLinkAction", "messageSelectAllAction"}));
    QVERIFY(!actions.first()->icon().isNull());
    actions.first()->trigger();
    QCOMPARE(replies, 1);
    delete owner;
    actions.first()->trigger();
    QCOMPARE(replies, 1);
}

void ConversationMessageViewTest::clipboardPreparationUsesOwnedFiles() {
    QTemporaryDir directory;
    const QString imagePath = directory.filePath(QStringLiteral("owned.png"));
    QImage image(2, 3, QImage::Format_ARGB32);
    image.fill(Qt::blue);
    QVERIFY(image.save(imagePath));
    QWidget owner;
    QApplication::clipboard()->clear();
    ConversationMessageActions::copyImage(imagePath, &owner, [] { return true; });
    QTRY_VERIFY(QApplication::clipboard()->mimeData() && QApplication::clipboard()->mimeData()->hasImage());
    QCOMPARE(qvariant_cast<QImage>(QApplication::clipboard()->mimeData()->imageData()).size(), image.size());
    QApplication::clipboard()->clear();
    ConversationMessageActions::copyFile(imagePath, &owner, [] { return true; });
    QTRY_VERIFY(QApplication::clipboard()->mimeData() && QApplication::clipboard()->mimeData()->hasUrls());
    QCOMPARE(QApplication::clipboard()->mimeData()->urls().first().toLocalFile(), imagePath);
}

void ConversationMessageViewTest::lateCaptionKeepsTheAttachmentAndTimestamp() {
    auto value = textPresentation();
    value.message.text.clear();
    value.message.hasFile = true;
    value.message.file.fileName = QStringLiteral("owned.txt");
    ConversationMessageView row(value, {});
    auto* file = row.findChild<QPushButton*>(QStringLiteral("messageFileButton"));
    auto* time = row.findChild<QLabel*>(QStringLiteral("messageTimeLabel"));
    QVERIFY(file);
    QVERIFY(time);
    row.updateText(QStringLiteral("late **owned caption**"));
    QCOMPARE(row.findChild<QPushButton*>(QStringLiteral("messageFileButton")), file);
    QCOMPARE(row.findChild<QLabel*>(QStringLiteral("messageTimeLabel")), time);
    auto* caption = row.findChild<MarkdownLabel*>(QStringLiteral("messageMarkdownView"));
    QVERIFY(caption);
    QCOMPARE(caption->markdown(), QStringLiteral("late **owned caption**"));
}

QTEST_MAIN(ConversationMessageViewTest)
#include "ConversationMessageViewTest.moc"

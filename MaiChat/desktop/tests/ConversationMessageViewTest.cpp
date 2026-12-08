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

#include "agent/RemoteIMToolCardWidget.h"
#include "markdown/MarkdownLabel.h"
#include "markdown/MarkdownCodeCopyButtons.h"
#include "markdown/MarkdownLayout.h"
#include "ui/ConversationMessageActions.h"
#include "widgets/ActionPopup.h"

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
    value.message.hasQuote = true;
    value.message.quote.msgId = QStringLiteral("original-owned");
    value.message.quote.digest = QStringLiteral("original snapshot");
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
    QCOMPARE(quote->property("quoteMsgId").toString(), value.message.quote.msgId);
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
    value.message.hasApprovalRequest = true;
    value.message.approvalRequest.token = QStringLiteral("approval-owned");
    value.message.approvalRequest.actions = {RemoteIMApprovalAction::ApproveOnce, RemoteIMApprovalAction::Reject};
    value.approval = static_cast<ConversationMessageView::ApprovalState>(state);
    int decisions = 0;
    ConversationMessageView::Actions actions;
    actions.isCurrent = [] { return true; };
    actions.approve = [&](RemoteIMApprovalAction action) {
        QCOMPARE(action, RemoteIMApprovalAction::ApproveOnce);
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

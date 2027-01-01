// 文件作用：验证桌面端Markdown 选择、链接、滚动定位和内容更新。
// 运行边界：由测试进程驱动实际组件或替身，不作为正式 App 的用户入口。
#include <QLabel>
#include <QFrame>
#include <QTimer>
#include <QVBoxLayout>
#include <QClipboard>
#include <QLineEdit>
#include <QPointer>
#include <QScrollBar>
#include <QSignalSpy>
#include <QWindow>
#include <QToolButton>
#include <QScopeGuard>
#include <QtTest>
#include <QtMath>
#include <functional>
#include <limits>

#include "markdown/MarkdownView.h"
#include "markdown/MarkdownLayout.h"
#include "widgets/ActionPopup.h"

// 消息展示区的测试。
//
// 这里守的是**换掉「一条消息一个部件」之后新拿到的那些能力**：跨消息选区、
// 短气泡按内容收窄、贴底跟随、嵌进来的部件跟着滚。这几条都是回归起来最不容易
// 被发现的——看一眼界面「好像没问题」，实际已经坏了。

namespace {

MarkdownTheme testTheme() {
    return MarkdownTheme::standard(1.0);
}

// Natural hints may be measured at a narrow default width. Once a wrapped
// card has an assigned column width, its valid HFW result is authoritative.
class WrappedHeightWidget final : public QWidget {
public:
    int wrappedHeight = 64;
    QSize sizeHint() const override { return QSize(80, 500); }
    bool hasHeightForWidth() const override { return true; }
    int heightForWidth(int) const override { return wrappedHeight; }
};

// A real height-for-width card observes the body geometry offered during a
// restore. An unchanged page must not transiently shape all text wider merely
// because its empty placeholder hid the scrollbar.
class PageWidthProbe final : public QWidget {
public:
    std::function<void()> observe;
    QSize sizeHint() const override { return QSize(80, 32); }
    bool hasHeightForWidth() const override { return true; }
    int heightForWidth(int) const override {
        if (observe) observe();
        return 32;
    }
};

}  // namespace

class MarkdownViewTest : public QObject {
    Q_OBJECT

private slots:
    void cursorDoesNotLeakAcrossMessagesOrPages();
    void actionPopupShadowMarginDismissesWithoutChoosing();
    void initTestCase();
    void structuralNotificationsAreBatchedAndContentIndependent();
    void codeCopyButtonsFollowScrollAndRetainedPages();
    void retainedCostTracksOnlyItsOwnTextAndLatePixels();
    void selectsAcrossMessages();
    void shortBubbleIsNarrowerThanLongOne();
    void followsBottomUntilTheUserScrollsUp();
    void shortBottomAlignmentBelongsToThePageAndDoesNotInventScrollRange();
    void embeddedWidgetMovesWithTheContent();
    void updatingOneItemMovesTheOnesAfterIt();
    void emitsLinkActivatedOnClick();
    void localFileReferenceMenuRejectsRestoredPageCommands();
    void clearDropsEverything();
    void readingColumnStaysCenteredAndCapped();
    void embeddedWidgetGrowingPushesTheRestDown();
    void wrappedWidgetUsesAssignedWidthHeight_data();
    void wrappedWidgetUsesAssignedWidthHeight();
    void wrappedWidgetSkipsUnusedNaturalHeight();
    void batchedHistoryMatchesImmediateLayout();
    void movingExistingItemsPreservesWidgetsSelectionAndScroll();
    void movingItemsSupportsBatchingAndRejectsMissingIds();
    void draggingSecondTableCellCopiesVisibleText();
    void scrollingCodeKeepsSelectionAndCopiesVisibleTail();
    void streamingEarlierItemsKeepsLaterSelection_data();
    void streamingEarlierItemsKeepsLaterSelection();
    void detachedPageRetainsWidgetsSelectionAndReadingPosition();
    void detachedPageUsesCurrentWidthAndTheme();
    void detachedPageIsConsumedAndSafeAfterOwnerDestruction();
    void detachedPageKeepsWidgetParentAndBlocksInactiveShow();
    void detachedPageKeepsCachedColumnWidthDuringRestore();
    void releaseFromAnotherPageDoesNotActivateRestoredLink();
    void actionPopupNavigatesEnabledActionsAndTriggersOnce();
    void actionPopupEscapeDismissesWithoutChoosing();
    void actionPopupOwnerDestructionDismissesWithoutChoosing();
    void actionPopupOutsidePressDismissesWithoutChoosing();

private:
    void prepare(MarkdownView& view);
};

void MarkdownViewTest::cursorDoesNotLeakAcrossMessagesOrPages() {
    MarkdownView view;
    prepare(view);
    auto* viewport = view.viewport();
    const auto hover = [&](QPoint pos) {
        QMouseEvent move(QEvent::MouseMove, pos, viewport->mapToGlobal(pos), Qt::NoButton, Qt::NoButton, Qt::NoModifier);
        QApplication::sendEvent(viewport, &move);
        return viewport->cursor().shape();
    };
    QCOMPARE(hover({8, 8}), Qt::ArrowCursor);
    QVERIFY(viewport->hasMouseTracking());
    view.addItem("text", MarkdownView::Style::Document, "hello");
    view.addItem("link", MarkdownView::Style::Document, "[link](https://example.com)");
    const auto a = view.itemRect("text").toRect();
    const auto b = view.itemRect("link").toRect();
    QCOMPARE(hover(a.topLeft() + QPoint(4, 8)), Qt::IBeamCursor);
    QCOMPARE(hover(a.topRight() + QPoint(-4, 8)), Qt::ArrowCursor);
    QCOMPARE(hover({a.left() + 4, (a.bottom() + b.top()) / 2}), Qt::ArrowCursor);
    QCOMPARE(hover(b.topLeft() + QPoint(4, 8)), Qt::PointingHandCursor);
    auto page = view.takePage();
    QCOMPARE(viewport->cursor().shape(), Qt::ArrowCursor);
    view.restorePage(page);
    QCOMPARE(hover(a.topLeft() + QPoint(4, 8)), Qt::IBeamCursor);
    view.clear();
    QCOMPARE(viewport->cursor().shape(), Qt::ArrowCursor);
}

void MarkdownViewTest::wrappedWidgetSkipsUnusedNaturalHeight() {
    class CountingCard final : public QWidget {
    public:
        mutable int naturalQueries = 0;
        mutable int wrappedQueries = 0;
        int wrappedHeight = 64;
        QSize sizeHint() const override { ++naturalQueries; return QSize(80, 500); }
        bool hasHeightForWidth() const override { return true; }
        int heightForWidth(int) const override { ++wrappedQueries; return wrappedHeight; }
    };
    MarkdownView view;
    prepare(view);
    auto* card = new CountingCard;
    view.addWidget("wrapped", card);
    QCoreApplication::processEvents();
    card->naturalQueries = card->wrappedQueries = 0;
    // Reordering/adding a sibling does not change this card's column width.
    // Its valid width-specific height is authoritative; the natural height
    // should only be queried when the HFW implementation declines the width.
    view.addItem("after", MarkdownView::Style::Document, "Owned following context");
    QVERIFY(card->wrappedQueries > 0);
    QCOMPARE(card->naturalQueries, 0);
    QCOMPARE(view.itemRect("wrapped").height(), qreal(64));
    card->wrappedHeight = -1;
    view.updateItem("after", "Owned changed context");
    QVERIFY(card->naturalQueries > 0);
    QCOMPARE(view.itemRect("wrapped").height(), qreal(500));
    card->setFixedHeight(42);
    view.updateItem("after", "Owned changed context again");
    QCOMPARE(view.itemRect("wrapped").height(), qreal(42));
}

void MarkdownViewTest::structuralNotificationsAreBatchedAndContentIndependent() {
    MarkdownView view;
    QSignalSpy changed(&view, &MarkdownView::itemsChanged);
    auto* a = new QLabel("a");
    auto* b = new QLabel("b");
    view.beginBatchUpdates();
    view.addWidget("a", a);
    view.addItem("notice", MarkdownView::Style::Notice, "notice");
    view.addWidget("b", b);
    view.endBatchUpdates();
    QCOMPARE(changed.count(), 1);
    QCOMPARE(view.orderedWidgets(), QList<QWidget*>({a, b}));
    changed.clear();
    view.updateItem("notice", "streamed notice");
    a->setText("longer content without structural change");
    view.resize(850, 500);
    QCoreApplication::processEvents();
    QCOMPARE(changed.count(), 0);
    QVERIFY(view.moveItemBefore("b", "a"));
    QCOMPARE(changed.count(), 1);
    QCOMPARE(view.orderedWidgets(), QList<QWidget*>({b, a}));
    view.removeItem("b");
    QCOMPARE(changed.count(), 2);
    auto page = view.takePage();
    QCOMPARE(changed.count(), 3);
    QVERIFY(view.orderedWidgets().isEmpty());
    view.restorePage(page);
    QCOMPARE(changed.count(), 4);
    QCOMPARE(view.orderedWidgets(), QList<QWidget*>({a}));
}

void MarkdownViewTest::codeCopyButtonsFollowScrollAndRetainedPages() {
    MarkdownView view;
    prepare(view);
    const QString code = QStringLiteral("    retained code\n\nlast line\n");
    const QString source = QStringLiteral("```text\n") + code + QStringLiteral("```");
    view.addItem(QStringLiteral("code"), MarkdownView::Style::Document, source);
    auto visibleButtons = [&] {
        QList<QToolButton*> result;
        for (auto* button : view.findChildren<QToolButton*>(QStringLiteral("markdownCodeCopyButton")))
            if (button->isVisible()) result.append(button);
        return result;
    };
    QTRY_COMPARE(visibleButtons().size(), 1);
    const QString capture = qEnvironmentVariable("MAICHAT_CODE_COPY_VIEW_IMAGE");
    if (!capture.isEmpty()) QVERIFY(view.grab().save(capture));
    for (int iteration = 0; iteration < 5; ++iteration) {
        auto page = view.takePage();
        QCOMPARE(visibleButtons().size(), 0); // No previous-session copy target remains active.
        view.addItem(QStringLiteral("other"), MarkdownView::Style::Document,
                     QStringLiteral("```text\ndifferent page\n```"));
        QTRY_COMPARE(visibleButtons().size(), 1);
        if (QGuiApplication::platformName() == QStringLiteral("offscreen")) {
            QTest::mouseClick(visibleButtons().first(), Qt::LeftButton);
            QCOMPARE(QApplication::clipboard()->text(), QStringLiteral("different page\n"));
        }
        view.restorePage(page);
        QTRY_COMPARE(visibleButtons().size(), 1);
        QCOMPARE(view.findChildren<QToolButton*>(QStringLiteral("markdownCodeCopyButton")).size(), 1);
    }
    if (QGuiApplication::platformName() == QStringLiteral("offscreen")) {
        QTest::mouseClick(visibleButtons().first(), Qt::LeftButton);
        QCOMPARE(QApplication::clipboard()->text(), code);
    }
    view.addItem(QStringLiteral("spacer"), MarkdownView::Style::Document,
                 QStringLiteral("Owned scrolling line\n\n").repeated(80));
    view.scrollToBottom();
    QTRY_COMPARE(visibleButtons().size(), 0);
    view.verticalScrollBar()->setValue(0);
    QTRY_COMPARE(visibleButtons().size(), 1);
    view.updateItem(QStringLiteral("code"), QStringLiteral("No code remains"));
    QTRY_COMPARE(visibleButtons().size(), 0);
    view.clear();
    QCOMPARE(visibleButtons().size(), 0);
}

void MarkdownViewTest::actionPopupShadowMarginDismissesWithoutChoosing() {
    QWidget owner;
    owner.resize(320, 200);
    owner.show();
    QVERIFY(QTest::qWaitForWindowExposed(&owner));
    ActionPopup popup(&owner);
    auto* command = popup.addAction(QStringLiteral("Owned action"));
    QSignalSpy triggered(command, &QAction::triggered);
    bool dismissed = false;
    QTimer::singleShot(50, [&] {
        QTest::mouseClick(&popup, Qt::LeftButton, Qt::NoModifier, QPoint(1, 1));
        dismissed = !popup.isVisible();
        popup.close(); // Bound a missing decoration-margin dismissal implementation.
    });
    QCOMPARE(popup.exec(owner.mapToGlobal(QPoint(30, 30))), nullptr);
    QVERIFY(dismissed);
    QCOMPARE(triggered.size(), 0);
}

void MarkdownViewTest::initTestCase() {
    // 字体量不出来的话所有几何断言都没意义，先确认平台插件带字体。
    QVERIFY(!QGuiApplication::platformName().isEmpty());
}

void MarkdownViewTest::actionPopupNavigatesEnabledActionsAndTriggersOnce() {
    // Custom menus must retain the keyboard behavior users had with QMenu.
    QWidget owner;
    owner.resize(320, 200);
    owner.show();
    QVERIFY(QTest::qWaitForWindowExposed(&owner));
    ActionPopup popup(&owner);
    popup.addAction(QStringLiteral("Unavailable"))->setEnabled(false);
    auto* copy = popup.addAction(QStringLiteral("Owned copy"));
    popup.addSeparator();
    popup.addAction(QStringLiteral("Owned select all"));
    QSignalSpy triggered(copy, &QAction::triggered);
    bool skippedDisabled = false;
    QTimer driver;
    driver.setSingleShot(true);
    connect(&driver, &QTimer::timeout, [&] {
        QTest::keyClick(&popup, Qt::Key_Down);
        auto* focused = qobject_cast<QToolButton*>(QApplication::focusWidget());
        skippedDisabled = focused && focused->defaultAction() == copy;
        QTest::keyClick(QApplication::focusWidget(), Qt::Key_Down);
        QTest::keyClick(QApplication::focusWidget(), Qt::Key_Up);
        QTest::keyClick(QApplication::focusWidget(), Qt::Key_Return);
        // Close on a missing keyboard implementation so failures stay bounded.
        popup.close();
    });
    driver.start(50);
    QCOMPARE(popup.exec(owner.mapToGlobal(QPoint(20, 20))), copy);
    QVERIFY(skippedDisabled);
    QCOMPARE(triggered.size(), 1);
    QVERIFY(!popup.isVisible());
}

void MarkdownViewTest::actionPopupEscapeDismissesWithoutChoosing() {
    QWidget owner;
    owner.show();
    QVERIFY(QTest::qWaitForWindowExposed(&owner));
    ActionPopup popup(&owner);
    auto* action = popup.addAction(QStringLiteral("Owned action"));
    QSignalSpy triggered(action, &QAction::triggered);
    bool dismissed = false;
    QTimer driver;
    driver.setSingleShot(true);
    connect(&driver, &QTimer::timeout, [&] {
        QTest::keyClick(&popup, Qt::Key_Escape);
        dismissed = !popup.isVisible();
        popup.close();
    });
    driver.start(50);
    QVERIFY(popup.exec(owner.mapToGlobal(QPoint(20, 20))) == nullptr);
    QVERIFY(dismissed);
    QCOMPARE(triggered.size(), 0);
}

void MarkdownViewTest::actionPopupOwnerDestructionDismissesWithoutChoosing() {
    // A conversation can disappear while the synchronous popup is open.
    auto owner = std::make_unique<QWidget>();
    owner->show();
    QVERIFY(QTest::qWaitForWindowExposed(owner.get()));
    const QPoint position = owner->mapToGlobal(QPoint(20, 20));
    ActionPopup popup(owner.get());
    auto* action = new QAction(QStringLiteral("Borrowed owned action"), owner.get());
    popup.addAction(action);
    QTimer driver;
    driver.setSingleShot(true);
    connect(&driver, &QTimer::timeout, [&] { owner.reset(); });
    driver.start(50);
    QVERIFY(popup.exec(position) == nullptr);
    QVERIFY(!popup.isVisible());
}

void MarkdownViewTest::actionPopupOutsidePressDismissesWithoutChoosing() {
    QWidget owner;
    owner.resize(500, 300);
    owner.show();
    QVERIFY(QTest::qWaitForWindowExposed(&owner));
    ActionPopup popup(&owner);
    auto* action = popup.addAction(QStringLiteral("Owned action"));
    QSignalSpy triggered(action, &QAction::triggered);
    bool dismissed = false;
    QTimer driver;
    driver.setSingleShot(true);
    connect(&driver, &QTimer::timeout, [&] {
        // Use the window-system event path, outside the owned popup bounds.
        QTest::mouseClick(owner.windowHandle(), Qt::LeftButton, Qt::NoModifier, QPoint(480, 280));
        QCoreApplication::processEvents();
        dismissed = !popup.isVisible();
        popup.close();
    });
    driver.start(50);
    QVERIFY(popup.exec(owner.mapToGlobal(QPoint(20, 20))) == nullptr);
    QVERIFY(dismissed);
    QCOMPARE(triggered.size(), 0);
}

void MarkdownViewTest::prepare(MarkdownView& view) {
    view.setTheme(testTheme());
    view.resize(520, 260);
    view.show();
    QVERIFY(QTest::qWaitForWindowExposed(&view));
}

void MarkdownViewTest::selectsAcrossMessages() {
    // 这是这次重写最主要的收益。原来每条消息各是一个 QTextBrowser，
    // 选区过不了界，想连着复制两条只能分两次。
    MarkdownView view;
    prepare(view);
    view.addItem(QStringLiteral("a"), MarkdownView::Style::Bubble, QStringLiteral("第一条"));
    view.addItem(QStringLiteral("b"), MarkdownView::Style::Document, QStringLiteral("第二条"));
    view.addItem(QStringLiteral("c"), MarkdownView::Style::Document, QStringLiteral("第三条"));

    view.selectAll();
    const QString selected = view.selectedText();
    QVERIFY(selected.contains(QStringLiteral("第一条")));
    QVERIFY(selected.contains(QStringLiteral("第二条")));
    QVERIFY(selected.contains(QStringLiteral("第三条")));
    // 消息之间要断开，复制出来不能糊成一行。
    QVERIFY(selected.contains(QLatin1Char('\n')));

    view.clearSelection();
    QVERIFY(view.selectedText().isEmpty());
}

void MarkdownViewTest::detachedPageRetainsWidgetsSelectionAndReadingPosition() {
    MarkdownView view;
    prepare(view);
    view.beginBatchUpdates();
    view.addItem(QStringLiteral("body"), MarkdownView::Style::Document,
                 QStringLiteral("Retained first page paragraph.\n\n").repeated(18));
    auto* editor = new QLineEdit(QStringLiteral("Unsent question answer"));
    editor->setFixedHeight(36);
    view.addWidget(QStringLiteral("question"), editor);
    view.endBatchUpdates();
    // Qt shows an AsNeeded scrollbar through a queued layout. Capture the
    // settled initial column rather than its pre-scrollbar placeholder width.
    QCoreApplication::processEvents();
    QPointer<QLineEdit> retained = editor;
    QSignalSpy destroyed(editor, &QObject::destroyed);
    editor->setSelection(0, 6);
    view.selectAll();
    const QString selection = view.selectedText();
    view.verticalScrollBar()->setValue(80);
    const int readingPosition = view.verticalScrollBar()->value();
    const QRectF bodyRect = view.itemRect(QStringLiteral("body"));

    auto first = view.takePage();
    QVERIFY(first);
    QVERIFY(view.isEmpty());
    QVERIFY(view.selectedText().isEmpty());
    QVERIFY(retained);
    QVERIFY(!editor->isVisible());
    QCOMPARE(editor->parentWidget(), view.viewport());
    view.addItem(QStringLiteral("other"), MarkdownView::Style::Document,
                 QStringLiteral("An unrelated second session"));
    QVERIFY(view.selectedText().isEmpty());
    auto second = view.takePage();
    view.restorePage(first);
    QCOMPARE(view.itemCount(), 2);
    QCOMPARE(view.itemRect(QStringLiteral("body")), bodyRect);
    QCOMPARE(view.selectedText(), selection);
    QCOMPARE(view.verticalScrollBar()->value(), readingPosition);
    QCOMPARE(editor->parentWidget(), view.viewport());
    QCOMPARE(editor->text(), QStringLiteral("Unsent question answer"));
    QCOMPARE(editor->selectedText(), QStringLiteral("Unsent"));
    QCOMPARE(destroyed.count(), 0);

    // Reinstalling event filters must retain dynamic tool-card geometry.
    view.scrollToBottom();
    QCoreApplication::processEvents();
    editor->setFixedHeight(90);
    QTRY_COMPARE(qRound(view.itemRect(QStringLiteral("question")).height()), 90);
    auto restoredFirst = view.takePage();
    view.restorePage(second);
    QCOMPARE(view.itemCount(), 1);
    QVERIFY(view.contains(QStringLiteral("other")));
    QVERIFY(view.selectedText().isEmpty());
    QVERIFY(retained && !retained->isVisible());
    restoredFirst.reset();
    QVERIFY(retained.isNull());
    QCOMPARE(destroyed.count(), 1);
}

void MarkdownViewTest::detachedPageUsesCurrentWidthAndTheme() {
    MarkdownView view;
    prepare(view);
    const QString text = QStringLiteral("A long retained paragraph reflows after changing its reading column. ")
        .repeated(12);
    view.addItem(QStringLiteral("body"), MarkdownView::Style::Document, text);
    view.addItem(QStringLiteral("bubble"), MarkdownView::Style::Bubble, QStringLiteral("Short message"));
    view.addItem(QStringLiteral("notice"), MarkdownView::Style::Notice, QStringLiteral("Waiting for input"));
    const qreal oldHeight = view.itemRect(QStringLiteral("body")).height();
    auto saved = view.takePage();
    MarkdownTheme changed = testTheme();
    changed.bodyPixelSize += 5;
    changed.viewMargin = 24; // Same zoom is deliberately not an IM cache key.
    changed.text = QColor(Qt::darkRed);
    view.setTheme(changed);
    view.setMaxContentWidth(240);
    view.resize(400, 260);
    QCoreApplication::processEvents();
    view.restorePage(saved);
    QCOMPARE(view.theme().bodyPixelSize, changed.bodyPixelSize);
    QCOMPARE(view.theme().viewMargin, changed.viewMargin);
    QCOMPARE(qRound(view.itemRect(QStringLiteral("body")).width()), 240);
    QVERIFY(view.itemRect(QStringLiteral("body")).height() > oldHeight);

    MarkdownView reference;
    prepare(reference);
    reference.resize(400, 260);
    reference.setTheme(changed);
    reference.setMaxContentWidth(240);
    reference.addItem(QStringLiteral("body"), MarkdownView::Style::Document, text);
    reference.addItem(QStringLiteral("bubble"), MarkdownView::Style::Bubble, QStringLiteral("Short message"));
    reference.addItem(QStringLiteral("notice"), MarkdownView::Style::Notice, QStringLiteral("Waiting for input"));
    QCoreApplication::processEvents();
    QCOMPARE(view.itemRect(QStringLiteral("body")), reference.itemRect(QStringLiteral("body")));
    QCOMPARE(view.itemRect(QStringLiteral("bubble")), reference.itemRect(QStringLiteral("bubble")));
    QCOMPARE(view.itemRect(QStringLiteral("notice")), reference.itemRect(QStringLiteral("notice")));
    QCOMPARE(view.contentHeight(), reference.contentHeight());
}

void MarkdownViewTest::detachedPageKeepsWidgetParentAndBlocksInactiveShow() {
    MarkdownView view;
    prepare(view);
    auto* card = new QFrame;
    card->setFixedHeight(40);
    auto* layout = new QVBoxLayout(card);
    auto* status = new QLabel(QStringLiteral("Before background update"), card);
    layout->addWidget(status);
    view.addWidget(QStringLiteral("card"), card);
    QVERIFY(card->isVisible());
    auto saved = view.takePage();
    // Stable Qt ancestry avoids repolishing every descendant of hundreds of
    // retained tool cards during an otherwise unchanged session switch.
    QCOMPARE(card->parentWidget(), view.viewport());
    view.addItem(QStringLiteral("other"), MarkdownView::Style::Document, QStringLiteral("Active second page"));
    QTimer::singleShot(0, card, [card, status] {
        status->setText(QStringLiteral("Changed asynchronously while inactive"));
        status->show();
        card->show(); // An old queued callback must not expose a dormant root.
    });
    QCoreApplication::processEvents();
    QVERIFY(!card->isVisible());
    QVERIFY(!status->isVisible());
    view.restorePage(saved);
    QVERIFY(card->isVisible());
    QVERIFY(status->isVisible());
    QCOMPARE(status->text(), QStringLiteral("Changed asynchronously while inactive"));
}

void MarkdownViewTest::detachedPageKeepsCachedColumnWidthDuringRestore() {
    QVector<qreal> offeredWidths;
    MarkdownView view;
    prepare(view);
    view.addItem(QStringLiteral("body"), MarkdownView::Style::Document,
                 QStringLiteral("A retained overflowing paragraph keeps its shaped width.\n\n").repeated(24));
    auto* probe = new PageWidthProbe;
    probe->observe = [&] {
        const qreal width = view.itemRect(QStringLiteral("body")).width();
        if (width > 0) offeredWidths.push_back(width);
    };
    view.addWidget(QStringLiteral("card"), probe);
    QCoreApplication::processEvents();
    const qreal cachedWidth = view.itemRect(QStringLiteral("body")).width();
    QVERIFY(view.verticalScrollBar()->maximum() > 0);
    auto saved = view.takePage();
    QCoreApplication::processEvents();
    offeredWidths.clear();
    view.restorePage(saved);
    QCoreApplication::processEvents();
    QVERIFY(!offeredWidths.isEmpty());
    for (qreal width : offeredWidths) QCOMPARE(width, cachedWidth);
}

void MarkdownViewTest::releaseFromAnotherPageDoesNotActivateRestoredLink() {
    MarkdownView view;
    prepare(view);
    const QString linkSource = QStringLiteral("[Restored link](https://example.com/restored)");
    view.addItem(QStringLiteral("link"), MarkdownView::Style::Document, linkSource);
    MarkdownLayout reference;
    reference.layout(MarkdownDocument::parse(linkSource), testTheme(), view.itemRect(QStringLiteral("link")).width());
    QPoint linkPosition(-1, -1);
    for (int y = 0; y <= qCeil(reference.height()) && linkPosition.x() < 0; ++y)
        for (int x = 0; x <= qCeil(reference.width()); ++x)
            if (!reference.linkAt(QPointF(x, y)).isEmpty()) {
                linkPosition = (QPointF(x, y) + view.itemRect(QStringLiteral("link")).topLeft()).toPoint();
                break;
            }
    QVERIFY(linkPosition.x() >= 0);
    QSignalSpy activated(&view, &MarkdownView::linkActivated);
    QTest::mouseClick(view.viewport(), Qt::LeftButton, Qt::NoModifier, linkPosition);
    QCOMPARE(activated.count(), 1);
    activated.clear();
    auto linkPage = view.takePage();
    view.addItem(QStringLiteral("other"), MarkdownView::Style::Document, QStringLiteral("Different page"));
    QTest::mousePress(view.viewport(), Qt::LeftButton, Qt::NoModifier, linkPosition);
    auto otherPage = view.takePage();
    view.restorePage(linkPage);
    QTest::mouseRelease(view.viewport(), Qt::LeftButton, Qt::NoModifier, linkPosition);
    QCOMPARE(activated.count(), 0);
    QVERIFY(view.selectedText().isEmpty());
}

void MarkdownViewTest::detachedPageIsConsumedAndSafeAfterOwnerDestruction() {
    auto* view = new MarkdownView;
    prepare(*view);
    auto* editor = new QLineEdit(QStringLiteral("Saved draft"));
    editor->setFixedHeight(36);
    QPointer<QLineEdit> retained = editor;
    view->addWidget(QStringLiteral("card"), editor);
    auto saved = view->takePage();
    MarkdownView unrelated;
    prepare(unrelated);
    unrelated.addItem(QStringLiteral("existing"), MarkdownView::Style::Document, QStringLiteral("Keep me"));
    unrelated.restorePage(saved);
    QVERIFY(unrelated.contains(QStringLiteral("existing")));
    QVERIFY(retained);
    view->restorePage(saved);
    QCOMPARE(editor->parentWidget(), view->viewport());
    view->restorePage(saved); // A consumed state must not clear the installed page.
    QCOMPARE(view->itemCount(), 1);
    auto detached = view->takePage();
    delete view;
    QVERIFY(retained.isNull());
    unrelated.restorePage(detached); // State can safely outlive its owning view.
    QVERIFY(unrelated.contains(QStringLiteral("existing")));
    detached.reset();
}

void MarkdownViewTest::streamingEarlierItemsKeepsLaterSelection_data() {
    QTest::addColumn<bool>("upsert");
    QTest::addColumn<bool>("batched");
    QTest::newRow("update") << false << false;
    QTest::newRow("upsert-existing") << true << false;
    QTest::newRow("batched-update") << false << true;
    QTest::newRow("batched-upsert-existing") << true << true;
}

void MarkdownViewTest::streamingEarlierItemsKeepsLaterSelection() {
    QFETCH(bool, upsert);
    QFETCH(bool, batched);
    MarkdownView view;
    prepare(view);
    const QString firstId = QStringLiteral("streaming-assistant");
    const QString selectedId = QStringLiteral("submitted-user");
    const QString original = QStringLiteral("Earlier assistant");
    const QString later = QStringLiteral("Later selected text");
    view.addItem(firstId, MarkdownView::Style::Document, original);
    view.addItem(selectedId, MarkdownView::Style::Document, later);
    auto* editor = new QLineEdit(QStringLiteral("Retained widget draft"));
    editor->setFixedHeight(30);
    view.addWidget(QStringLiteral("quote-footer"), editor);
    QPointer<QLineEdit> retained = editor;
    QSignalSpy destroyed(editor, &QObject::destroyed);

    MarkdownLayout reference;
    reference.layout(MarkdownDocument::parse(later), testTheme(), view.itemRect(selectedId).width());
    const QString expected = QStringLiteral("selected");
    const int start = reference.selectableText().indexOf(expected);
    QVERIFY(start >= 0);
    const auto pointerForPosition = [&](int position) {
        for (int y = 0; y <= qCeil(reference.height()); ++y)
            for (int x = 0; x <= qCeil(reference.width()); ++x)
                if (reference.positionAt(QPointF(x, y)) == position) return QPoint(x, y);
        return QPoint(-1, -1);
    };
    const QPoint first = pointerForPosition(start), last = pointerForPosition(start + expected.size());
    QVERIFY(first.x() >= 0 && last.x() >= 0);
    auto* window = view.windowHandle();
    QVERIFY(window);
    const auto windowPoint = [&](QPoint local) {
        const QPoint viewportPoint = (QPointF(local) + view.itemRect(selectedId).topLeft()
            - QPointF(0, view.verticalScrollBar()->value())).toPoint();
        return window->mapFromGlobal(view.viewport()->mapToGlobal(viewportPoint));
    };
    QTest::mousePress(window, Qt::LeftButton, Qt::NoModifier, windowPoint(first));
    QTest::mouseMove(window, windowPoint(last));
    QTest::mouseRelease(window, Qt::LeftButton, Qt::NoModifier, windowPoint(last));
    QCOMPARE(view.selectedText(), expected);

    // Busy input can already be below a still-streaming assistant. Growing an
    // earlier item changes the later item's global textStart, not its selection.
    const auto append = [&](const QString& source) {
        if (upsert) view.addItem(firstId, MarkdownView::Style::Document, source);
        else view.updateItem(firstId, source);
    };
    if (batched) view.beginBatchUpdates();
    append(original + QStringLiteral(" appended context").repeated(12));
    if (batched) {
        append(original + QStringLiteral(" appended context").repeated(16));
        view.endBatchUpdates();
    }
    QCOMPARE(view.selectedText(), expected);
    QTest::keySequence(&view, QKeySequence(QKeySequence::Copy));
    QCOMPARE(QApplication::clipboard()->text(), expected);
    QVERIFY(retained && retained == editor);
    QCOMPARE(destroyed.count(), 0);
    QCOMPARE(editor->text(), QStringLiteral("Retained widget draft"));
    QCOMPARE(editor->parentWidget(), view.viewport());
}

void MarkdownViewTest::scrollingCodeKeepsSelectionAndCopiesVisibleTail() {
    MarkdownView view;
    prepare(view);
    const QString source = QStringLiteral("Body before\n\n```text\nHEAD_")
        + QStringLiteral("0123456789").repeated(16) + QStringLiteral("_TAIL_MARKER\n```\n\nBody after");
    view.addItem(QStringLiteral("code"), MarkdownView::Style::Document, source);
    MarkdownLayout reference;
    reference.layout(MarkdownDocument::parse(source), testTheme(), view.itemRect(QStringLiteral("code")).width());
    QCOMPARE(reference.codeBlocks().size(), 1);
    const auto code = reference.codeBlocks().first();
    QVERIFY(code.maximumOffset() > 0);
    const auto viewportPoint = [&](QPointF local) {
        return (local + view.itemRect(QStringLiteral("code")).topLeft()
            - QPointF(0, view.verticalScrollBar()->value())).toPoint();
    };
    auto* window = view.windowHandle();
    QVERIFY(window);
    const auto windowPoint = [&](QPointF local) {
        return window->mapFromGlobal(view.viewport()->mapToGlobal(viewportPoint(local)));
    };
    view.selectAll();
    const QString all = view.selectedText();
    const QPointF track(qFloor(code.scrollTrack().right()), code.scrollTrack().center().y());
    QTest::mouseClick(window, Qt::LeftButton, Qt::NoModifier, windowPoint(track));
    QCOMPARE(view.selectedText(), all);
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
    QTest::mousePress(window, Qt::LeftButton, Qt::NoModifier, windowPoint(from));
    QTest::mouseMove(window, windowPoint(to));
    QTest::mouseRelease(window, Qt::LeftButton, Qt::NoModifier, windowPoint(to));
    QCOMPARE(view.selectedText(), QStringLiteral("TAIL_MARKER"));
    auto retainedPage = view.takePage();
    view.addItem(QStringLiteral("other"), MarkdownView::Style::Document, QStringLiteral("Other page"));
    QVERIFY(view.selectedText().isEmpty());
    view.restorePage(retainedPage);
    QCoreApplication::processEvents();
    QCOMPARE(view.selectedText(), QStringLiteral("TAIL_MARKER"));
    // The same visible-tail coordinates must still address the horizontally
    // scrolled code after restore, rather than selecting the hidden HEAD text.
    QTest::mousePress(window, Qt::LeftButton, Qt::NoModifier, windowPoint(from));
    QTest::mouseMove(window, windowPoint(to));
    QTest::mouseRelease(window, Qt::LeftButton, Qt::NoModifier, windowPoint(to));
    QCOMPARE(view.selectedText(), QStringLiteral("TAIL_MARKER"));
    QTest::keySequence(&view, QKeySequence(QKeySequence::Copy));
    QCOMPARE(QApplication::clipboard()->text(), QStringLiteral("TAIL_MARKER"));
    view.updateItem(QStringLiteral("code"), source + QStringLiteral("\n\nStreaming body"));
    QCOMPARE(view.selectedText(), QStringLiteral("TAIL_MARKER"));
    QVERIFY(view.horizontalScrollBar()->maximum() == 0); // Only code moves, never the message column.
}

void MarkdownViewTest::movingExistingItemsPreservesWidgetsSelectionAndScroll() {
    MarkdownView view;
    prepare(view);
    view.addItem(QStringLiteral("start"), MarkdownView::Style::Document, QStringLiteral("Beginning"));
    auto* editor = new QLineEdit(QStringLiteral("Unsent widget draft"));
    editor->setFixedHeight(36);
    view.addWidget(QStringLiteral("footer"), editor);
    QPointer<QLineEdit> kept = editor;
    QSignalSpy destroyed(editor, &QObject::destroyed);
    for (int index = 0; index < 20; ++index)
        view.addItem(QStringLiteral("body-%1").arg(index), MarkdownView::Style::Document,
                     QStringLiteral("Body paragraph %1").arg(index));
    editor->setSelection(7, 6);
    view.selectAll();
    const QString selected = view.selectedText();
    view.verticalScrollBar()->setValue(view.verticalScrollBar()->maximum() / 2);
    const int offset = view.verticalScrollBar()->value();
    QVERIFY(!view.isAtBottom());

    QVERIFY(view.moveItemAfter(QStringLiteral("footer"), QStringLiteral("body-19")));
    QVERIFY(kept && kept == editor);
    QCOMPARE(destroyed.count(), 0);
    QCOMPARE(editor->parentWidget(), view.viewport());
    QCOMPARE(editor->text(), QStringLiteral("Unsent widget draft"));
    QCOMPARE(editor->selectedText(), QStringLiteral("widget"));
    QCOMPARE(view.selectedText(), selected);
    QCOMPARE(view.verticalScrollBar()->value(), offset);
    QVERIFY(!view.isAtBottom());
    QVERIFY(view.itemRect(QStringLiteral("footer")).top() > view.itemRect(QStringLiteral("body-19")).bottom());
    QCOMPARE(view.itemCount(), 22);

    view.scrollToBottom();
    QVERIFY(view.moveItemAfter(QStringLiteral("footer"), QStringLiteral("body-18")));
    QVERIFY(view.isAtBottom());
    QVERIFY(view.itemRect(QStringLiteral("footer")).bottom() < view.itemRect(QStringLiteral("body-19")).top());
}

void MarkdownViewTest::movingItemsSupportsBatchingAndRejectsMissingIds() {
    MarkdownView view;
    prepare(view);
    view.addItem(QStringLiteral("a"), MarkdownView::Style::Document, QStringLiteral("Alpha"));
    view.addItem(QStringLiteral("b"), MarkdownView::Style::Document, QStringLiteral("Bravo"));
    view.addItem(QStringLiteral("c"), MarkdownView::Style::Document, QStringLiteral("Charlie"));
    const QRectF before = view.itemRect(QStringLiteral("b"));
    QVERIFY(!view.moveItemAfter(QStringLiteral("missing"), QStringLiteral("a")));
    QVERIFY(!view.moveItemAfter(QStringLiteral("b"), QStringLiteral("missing")));
    QVERIFY(view.moveItemAfter(QStringLiteral("b"), QStringLiteral("b")));
    QVERIFY(view.moveItemAfter(QStringLiteral("b"), QStringLiteral("a")));
    QCOMPARE(view.itemRect(QStringLiteral("b")), before);

    view.selectAll();
    view.beginBatchUpdates();
    QVERIFY(view.moveItemAfter(QStringLiteral("a"), QStringLiteral("c")));
    QCOMPARE(view.itemRect(QStringLiteral("b")), before);
    view.endBatchUpdates();
    QVERIFY(view.itemRect(QStringLiteral("b")).top() < view.itemRect(QStringLiteral("c")).top());
    QVERIFY(view.itemRect(QStringLiteral("c")).top() < view.itemRect(QStringLiteral("a")).top());
    const QString selected = view.selectedText();
    QVERIFY(selected.contains(QStringLiteral("Alpha")) && selected.contains(QStringLiteral("Bravo")) &&
            selected.contains(QStringLiteral("Charlie")));
    QVERIFY(selected.indexOf(QStringLiteral("Bravo")) < selected.indexOf(QStringLiteral("Charlie")));
    QVERIFY(selected.indexOf(QStringLiteral("Charlie")) < selected.indexOf(QStringLiteral("Alpha")));
}

void MarkdownViewTest::draggingSecondTableCellCopiesVisibleText() {
    MarkdownView view;
    prepare(view);
    view.resize(1220, 260);
    QVERIFY(QTest::qWaitForWindowExposed(&view));
    const QString markdown = QStringLiteral(
        "| 尝试 | 结果 |\n| --- | --- |\n"
        "| PowerShell + `System.Drawing` | 失败：PowerShell处于受限语言模式，`Add-Type`被拒绝 |\n");
    const QString expected = QStringLiteral("失败：PowerShell处于受限语言模式，Add-Type被拒绝");
    view.addItem(QStringLiteral("table"), MarkdownView::Style::Document, markdown);
    const QRectF frame = view.itemRect(QStringLiteral("table"));
    MarkdownLayout reference;
    reference.layout(MarkdownDocument::parse(markdown), testTheme(), frame.width());
    const int start = reference.selectableText().indexOf(expected);
    QVERIFY(start >= 0);
    const auto pointerForPosition = [&](int position) {
        for (int y = 0; y <= qCeil(reference.height()); ++y)
            for (int x = 0; x <= qFloor(frame.width()); ++x)
                if (reference.positionAt(QPointF(x, y)) == position)
                    return QPoint(qRound(frame.left()) + x,
                                  qRound(frame.top()) + y - view.verticalScrollBar()->value());
        return QPoint(-1, -1);
    };
    const QPoint first = pointerForPosition(start);
    const QPoint last = pointerForPosition(start + expected.size());
    QVERIFY(first.x() >= 0 && last.x() >= 0);
    for (bool reverse : {false, true}) {
        // Keep press/move/release in the same QPA event stream. The QWidget
        // mouseMove overload merely moves the OS cursor on Qt 5 and is not a
        // reliable drag when another owned fixture is in the foreground.
        auto* window = view.windowHandle();
        QVERIFY(window);
        const QPoint from = reverse ? last : first;
        const QPoint to = reverse ? first : last;
        const QPoint windowFrom = window->mapFromGlobal(view.viewport()->mapToGlobal(from));
        const QPoint windowTo = window->mapFromGlobal(view.viewport()->mapToGlobal(to));
        qInfo() << "table-view drag" << view.viewport()->size() << frame << from << to
                << windowFrom << windowTo;
        QTest::mousePress(window, Qt::LeftButton, Qt::NoModifier, windowFrom);
        QTest::mouseMove(window, windowTo);
        QTest::mouseRelease(window, Qt::LeftButton, Qt::NoModifier, windowTo);
        QCOMPARE(view.selectedText(), expected);
        QTest::keySequence(&view, QKeySequence(QKeySequence::Copy));
        QCOMPARE(QApplication::clipboard()->text(), expected);
    }
}

void MarkdownViewTest::shortBubbleIsNarrowerThanLongOne() {
    // 气泡按内容收窄。「好」和一整段话占一样宽的话，界面会很空。
    MarkdownView view;
    prepare(view);
    view.addItem(QStringLiteral("short"), MarkdownView::Style::Bubble, QStringLiteral("好"));
    view.addItem(QStringLiteral("long"), MarkdownView::Style::Bubble,
                 QStringLiteral("这是一条长得多的消息，长到需要占满允许的最大宽度还要折行"));

    const QRectF shortRect = view.itemRect(QStringLiteral("short"));
    const QRectF longRect = view.itemRect(QStringLiteral("long"));
    QVERIFY(shortRect.width() > 0);
    QVERIFY(shortRect.width() < longRect.width());

    // 两个都贴右边。气泡是「我发的」，靠右是这个语义的全部表达。
    QVERIFY(qAbs(shortRect.right() - longRect.right()) < 1.5);

    // 再长也不能占满整行。
    QVERIFY(longRect.width() < view.viewport()->width());
}

void MarkdownViewTest::shortBottomAlignmentBelongsToThePageAndDoesNotInventScrollRange() {
    MarkdownView view;
    prepare(view);
    const auto margin = view.theme().viewMargin;
    view.addItem("body", MarkdownView::Style::Document, "A short body");
    const auto normalTop = view.itemRect("body").top();
    auto* card = new QLabel("Embedded");
    card->setFixedHeight(35);
    view.addWidget("tail", card);
    const auto naturalHeight = view.contentHeight();
    view.setAlignShortContentToBottom(true);
    QCOMPARE(view.contentHeight(), naturalHeight);
    QCOMPARE(view.verticalScrollBar()->maximum(), 0);
    QCOMPARE(view.itemRect("tail").bottom(), view.viewport()->height() - margin);
    QCOMPARE(card->geometry(), view.itemRect("tail").toRect());
    QVERIFY(view.itemRect("body").top() > normalTop);

    auto saved = view.takePage();
    view.addItem("ordinary", MarkdownView::Style::Document, "Ordinary");
    QCOMPARE(view.itemRect("ordinary").top(), normalTop);
    view.resize(view.width(), view.height() + 80);
    view.restorePage(saved);
    QCOMPARE(view.itemRect("tail").bottom(), view.viewport()->height() - margin);
    QCOMPARE(view.verticalScrollBar()->maximum(), 0);
    view.clear();
    view.addItem("cleared", MarkdownView::Style::Document, "Fresh page");
    QCOMPARE(view.itemRect("cleared").top(), normalTop);
}

void MarkdownViewTest::followsBottomUntilTheUserScrollsUp() {
    MarkdownView view;
    prepare(view);
    for (int index = 0; index < 20; ++index) {
        view.addItem(QStringLiteral("m%1").arg(index), MarkdownView::Style::Document,
                     QStringLiteral("第 %1 条消息").arg(index));
    }
    QVERIFY(view.contentHeight() > view.viewport()->height());
    // 内容在长的时候默认贴底，新消息才看得见。
    QVERIFY(view.isAtBottom());

    // 用户往上翻之后就不许再被拽回去——正在看历史时被拉到底是很烦的。
    view.verticalScrollBar()->setValue(0);
    QVERIFY(!view.isAtBottom());
    view.addItem(QStringLiteral("new"), MarkdownView::Style::Document, QStringLiteral("又一条"));
    QVERIFY(!view.isAtBottom());

    view.scrollToBottom();
    QVERIFY(view.isAtBottom());
}

void MarkdownViewTest::embeddedWidgetMovesWithTheContent() {
    // 工具卡那种带按钮的东西画不出来，得真嵌一个部件进去。
    // 视图要负责摆位置、跟着滚、滚出去藏起来。
    MarkdownView view;
    prepare(view);
    for (int index = 0; index < 12; ++index) {
        view.addItem(QStringLiteral("m%1").arg(index), MarkdownView::Style::Document,
                     QStringLiteral("第 %1 条消息").arg(index));
    }
    auto* card = new QLabel(QStringLiteral("工具卡"));
    card->setFixedHeight(40);
    view.addWidget(QStringLiteral("card"), card);

    QCOMPARE(card->parentWidget(), view.viewport());
    view.scrollToBottom();
    QVERIFY(card->isVisible());

    // 位置必须真的按内容坐标减滚动量算出来，不能只是「碰巧可见」。
    const QRectF slot = view.itemRect(QStringLiteral("card"));
    QVERIFY(slot.height() > 0);
    const int offset = view.verticalScrollBar()->value();
    QCOMPARE(card->y(), qRound(slot.top()) - offset);
    QCOMPARE(card->height(), qRound(slot.height()));

    // 滚到顶上之后卡片在很远的下面，应该被藏起来而不是糊在别的内容上。
    view.verticalScrollBar()->setValue(0);
    QVERIFY(slot.top() > view.viewport()->height());
    QVERIFY(!card->isVisible());

    // 再滚回去还得回到原位。
    view.scrollToBottom();
    QVERIFY(card->isVisible());
    QCOMPARE(card->y(), qRound(slot.top()) - view.verticalScrollBar()->value());
}

void MarkdownViewTest::updatingOneItemMovesTheOnesAfterIt() {
    // 流式输出就是这个形状：中间那条一直在长，后面的要跟着往下挪。
    MarkdownView view;
    prepare(view);
    view.addItem(QStringLiteral("a"), MarkdownView::Style::Document, QStringLiteral("开头"));
    view.addItem(QStringLiteral("b"), MarkdownView::Style::Document, QStringLiteral("短"));
    view.addItem(QStringLiteral("c"), MarkdownView::Style::Document, QStringLiteral("结尾"));

    const QRectF beforeA = view.itemRect(QStringLiteral("a"));
    const qreal beforeC = view.itemRect(QStringLiteral("c")).top();

    view.updateItem(QStringLiteral("b"),
                    QStringLiteral("变长了很多很多的一段内容，长到一定会折成好几行，"
                                   "这样后面那条的位置必然要往下挪。再补一句让它更长一点。"));

    // 前面那条不该动。
    QCOMPARE(view.itemRect(QStringLiteral("a")), beforeA);
    // 后面那条要往下挪。
    QVERIFY(view.itemRect(QStringLiteral("c")).top() > beforeC);

    QVERIFY(view.contains(QStringLiteral("b")));
    QCOMPARE(view.itemCount(), 3);
}

void MarkdownViewTest::localFileReferenceMenuRejectsRestoredPageCommands() {
    if (QGuiApplication::platformName() != QStringLiteral("offscreen")) QSKIP("Requires the offscreen clipboard");
    const QString previous = QApplication::clipboard()->text();
    const auto restoreClipboard = qScopeGuard([&] { QApplication::clipboard()->setText(previous); });
    MarkdownView view;
    prepare(view);
    const QString path = QStringLiteral("D:/Apollo Trial/ApolloStatBase.h");
    const QString reference = path + QStringLiteral(":141:2");
    const QString source = QStringLiteral("[SDK 计时代码](<") + reference + QStringLiteral(">)");
    view.addItem(QStringLiteral("owned-file-reference"), MarkdownView::Style::Document, source);
    QSignalSpy urls(&view, &MarkdownView::linkActivated);
    const auto rect = view.itemRect(QStringLiteral("owned-file-reference"));
    const QPoint hit = rect.topLeft().toPoint() + QPoint(3, 6);
    for (int iteration = 0; iteration < 3; ++iteration) {
        QApplication::clipboard()->setText(QStringLiteral("owned-sentinel"));
        bool sawMenu = false, sawAction = false;
        QTimer::singleShot(0, &view, [&] {
            for (auto* window : QApplication::topLevelWidgets()) {
                auto* popup = dynamic_cast<ActionPopup*>(window);
                if (!popup || !popup->isVisible()) continue;
                const auto closePopup = qScopeGuard([popup] { popup->close(); });
                sawMenu = true;
                const QString actionName = iteration == 0 ? QStringLiteral("messageCopyFilePathAction")
                                                          : QStringLiteral("messageCopyFileReferenceAction");
                for (auto* button : popup->findChildren<QToolButton*>()) {
                    QVERIFY(button->text() != QStringLiteral("复制原始数据"));
                    if (!button->defaultAction() || button->defaultAction()->objectName() != actionName) continue;
                    sawAction = true;
                    if (iteration == 2) {
                        auto page = view.takePage();
                        view.addItem(QStringLiteral("other-page"), MarkdownView::Style::Document, QStringLiteral("B"));
                        view.restorePage(page);
                    }
                    button->click();
                    break;
                }
            }
        });
        QTest::mouseClick(view.viewport(), Qt::LeftButton, Qt::NoModifier, hit);
        QCoreApplication::processEvents();
        QVERIFY(sawMenu && sawAction);
        QCOMPARE(urls.count(), 0);
        QCOMPARE(QApplication::clipboard()->text(), iteration == 0 ? path
                      : iteration == 1 ? reference : QStringLiteral("owned-sentinel"));
    }
    view.selectAll();
    QVERIFY(view.selectedText().contains(QStringLiteral("[文件] ") + reference));
}

void MarkdownViewTest::emitsLinkActivatedOnClick() {
    MarkdownView view;
    prepare(view);
    // **链接放在行尾**，这一条才测得到东西：xToCursor 会把行尾右边的空白
    // 一律映射到最后一个字符上，链接如果在行尾，少了行宽判断的话
    // 整行右边一大片空白都会变成可点的。链接放行首的话这条断言是白写的。
    view.addItem(QStringLiteral("a"), MarkdownView::Style::Document,
                 QStringLiteral("前面是普通文字 [点我](https://example.com)"));

    QSignalSpy spy(&view, &MarkdownView::linkActivated);
    const QRectF rect = view.itemRect(QStringLiteral("a"));
    const int row = static_cast<int>(rect.top()) + 8;

    // 先确认这条内容确实没占满整行，右边真的有空白可点。
    QVERIFY(view.itemRect(QStringLiteral("a")).width() > 200);

    // 行尾右边的空白不是链接。
    const QPoint blank(static_cast<int>(rect.right()) - 6, row);
    QTest::mouseClick(view.viewport(), Qt::LeftButton, Qt::KeyboardModifiers(), blank);
    QCOMPARE(spy.count(), 0);

    // 链接本身要点得中。文字末尾往左找一点，落在「点我」上。
    bool activated = false;
    for (int x = static_cast<int>(rect.left()) + 40; x < static_cast<int>(rect.right()); x += 4) {
        QTest::mouseClick(view.viewport(), Qt::LeftButton, Qt::KeyboardModifiers(), QPoint(x, row));
        if (spy.count() > 0) {
            activated = true;
            break;
        }
    }
    QVERIFY(activated);
    QCOMPARE(spy.first().first().toString(), QStringLiteral("https://example.com"));
}

void MarkdownViewTest::clearDropsEverything() {
    MarkdownView view;
    prepare(view);
    view.addItem(QStringLiteral("a"), MarkdownView::Style::Document, QStringLiteral("内容"));
    view.addWidget(QStringLiteral("card"), new QLabel(QStringLiteral("卡片")));
    QCOMPARE(view.itemCount(), 2);

    view.clear();
    QVERIFY(view.isEmpty());
    QCOMPARE(view.itemCount(), 0);
    QVERIFY(view.selectedText().isEmpty());
    QVERIFY(!view.contains(QStringLiteral("a")));
}

void MarkdownViewTest::readingColumnStaysCenteredAndCapped() {
    // 窗口很宽时正文不能跟着拉宽：一行太长，眼睛回扫会丢行。
    // 超出的部分留白，内容**居中**。
    MarkdownView view;
    prepare(view);
    view.setMaxContentWidth(300);
    view.resize(900, 260);
    QVERIFY(QTest::qWaitForWindowExposed(&view));
    view.addItem(QStringLiteral("a"), MarkdownView::Style::Document,
                 QStringLiteral("一段会被限制在阅读列宽度之内的正文"));

    const QRectF rect = view.itemRect(QStringLiteral("a"));
    QCOMPARE(qRound(rect.width()), 300);
    // 两边留白要一样宽。原来是靠布局权重摆的，权重给错一次列就只剩三分之一宽。
    const qreal leftGap = rect.left();
    const qreal rightGap = view.viewport()->width() - rect.right();
    QVERIFY(qAbs(leftGap - rightGap) < 1.5);

    // 窗口比列还窄时就该占满，不能反过来溢出去。
    view.resize(220, 260);
    QVERIFY(QTest::qWaitForWindowExposed(&view));
    const QRectF narrow = view.itemRect(QStringLiteral("a"));
    QVERIFY(narrow.width() < 300);
    QVERIFY(narrow.right() <= view.viewport()->width());
}

void MarkdownViewTest::wrappedWidgetUsesAssignedWidthHeight_data() {
    QTest::addColumn<int>("wrappedHeight");
    QTest::addColumn<int>("minimum");
    QTest::addColumn<int>("maximum");
    QTest::addColumn<int>("expected");
    QTest::newRow("valid-wrapped-height") << 64 << 0 << QWIDGETSIZE_MAX << 64;
    QTest::newRow("unsupported-falls-back-to-natural-hint") << -1 << 0 << QWIDGETSIZE_MAX << 500;
    QTest::newRow("explicit-minimum-still-applies") << 64 << 100 << QWIDGETSIZE_MAX << 100;
    QTest::newRow("explicit-maximum-still-applies") << 64 << 0 << 40 << 40;
}

void MarkdownViewTest::wrappedWidgetUsesAssignedWidthHeight() {
    QFETCH(int, wrappedHeight);
    QFETCH(int, minimum);
    QFETCH(int, maximum);
    QFETCH(int, expected);
    MarkdownView view;
    prepare(view);
    auto* card = new WrappedHeightWidget;
    card->wrappedHeight = wrappedHeight;
    card->setMinimumHeight(minimum);
    card->setMaximumHeight(maximum);
    view.addWidget(QStringLiteral("wrapped"), card);
    view.addItem(QStringLiteral("after"), MarkdownView::Style::Document, QStringLiteral("After wrapped card"));
    QCoreApplication::processEvents();
    QCOMPARE(qRound(view.itemRect(QStringLiteral("wrapped")).height()), expected);
    QCOMPARE(view.itemRect(QStringLiteral("after")).top(),
             view.itemRect(QStringLiteral("wrapped")).bottom() + testTheme().itemSpacing);
}

void MarkdownViewTest::embeddedWidgetGrowingPushesTheRestDown() {
    // 工具卡展开、思考条收起之后高度变了，后面所有东西都得往下挪。
    // 不跟的话卡片会盖住下一条消息。
    MarkdownView view;
    prepare(view);
    auto* card = new QLabel(QStringLiteral("工具卡"));
    card->setFixedHeight(30);
    view.addWidget(QStringLiteral("card"), card);
    view.addItem(QStringLiteral("after"), MarkdownView::Style::Document,
                 QStringLiteral("卡片后面的一条"));

    const qreal before = view.itemRect(QStringLiteral("after")).top();
    QCOMPARE(qRound(view.itemRect(QStringLiteral("card")).height()), 30);

    card->setFixedHeight(120);
    QCOMPARE(qRound(view.itemRect(QStringLiteral("card")).height()), 120);
    QCOMPARE(view.itemRect(QStringLiteral("after")).top(), before + 90);
}

void MarkdownViewTest::batchedHistoryMatchesImmediateLayout() {
    MarkdownView immediate;
    MarkdownView batched;
    prepare(immediate);
    prepare(batched);
    batched.beginBatchUpdates();
    for (int index = 0; index < 30; ++index) {
        const QString id = QStringLiteral("message-%1").arg(index);
        const QString body = QStringLiteral("# 标题\n\n正文 %1").arg(index);
        immediate.addItem(id, MarkdownView::Style::Document, body);
        batched.addItem(id, MarkdownView::Style::Document, body);
    }
    auto* immediateCard = new QLabel(QStringLiteral("工具卡"));
    auto* batchedCard = new QLabel(QStringLiteral("工具卡"));
    immediateCard->setFixedHeight(48);
    batchedCard->setFixedHeight(48);
    immediate.addWidget(QStringLiteral("card"), immediateCard);
    batched.addWidget(QStringLiteral("card"), batchedCard);
    batched.endBatchUpdates();

    QCOMPARE(batched.itemCount(), immediate.itemCount());
    QCOMPARE(batched.contentHeight(), immediate.contentHeight());
    QCOMPARE(batched.itemRect(QStringLiteral("message-20")), immediate.itemRect(QStringLiteral("message-20")));
    QCOMPARE(batched.itemRect(QStringLiteral("card")), immediate.itemRect(QStringLiteral("card")));
    batched.scrollToBottom();
    QCOMPARE(batchedCard->y(),
             qRound(batched.itemRect(QStringLiteral("card")).top()) - batched.verticalScrollBar()->value());
}

void MarkdownViewTest::retainedCostTracksOnlyItsOwnTextAndLatePixels() {
    MarkdownView view;
    view.addItem(QStringLiteral("text"), MarkdownView::Style::Document, QStringLiteral("Static shaped text"));
    auto* cover = new QLabel;
    view.addWidget(QStringLiteral("cover"), cover);
    const auto page = view.takePage();
    const quint64 initial = MarkdownView::estimatedRetainedBytes(page);
    QVERIFY(initial >= 64 * 1024 + 16 * 1024 + 18 * 50);
    view.addItem(QStringLiteral("other"), MarkdownView::Style::Document, QString(4000, QLatin1Char('y')));
    QCOMPARE(MarkdownView::estimatedRetainedBytes(page), initial);
    QPixmap pixels(640, 480);
    pixels.setDevicePixelRatio(2);
    pixels.fill(Qt::green);
    cover->setPixmap(pixels); // Delivery while the page is dormant.
    // QLabel may retain a display-DPR optimized pixmap. Count its actual
    // physical allocation, not the supplied source's logical/physical size.
    const auto stored = cover->pixmap();
    QCOMPARE(MarkdownView::estimatedRetainedBytes(page) - initial,
             quint64(stored.width()) * stored.height() * qMax(32, stored.depth()) / 8);
    QCOMPARE(pixels.devicePixelRatioF(), 2.0);
    view.restorePage(page);
    QCOMPARE(MarkdownView::estimatedRetainedBytes(page), quint64(0));
    QVERIFY(view.contains(QStringLiteral("text")));
    const auto detached = view.takePage();
    cover->setProperty("maichatRetainedPixelBytes", std::numeric_limits<quint64>::max());
    QVERIFY(MarkdownView::estimatedRetainedBytes(detached) >= 300ULL * 1024 * 1024);
    delete cover;
    QVERIFY(MarkdownView::estimatedRetainedBytes(detached) < initial);
}

QTEST_MAIN(MarkdownViewTest)
#include "MarkdownViewTest.moc"

// 文件作用：验证桌面端文件预览的长文本滚动、表格、差异和窗口尺寸。
// 运行边界：由测试进程驱动实际组件或替身，不作为正式 App 的用户入口。
#include <QtTest/QtTest>

#include <QApplication>
#include <QFrame>
#include <QLabel>
#include <QPixmap>
#include <QPushButton>
#include <QRegularExpression>
#include <QScreen>
#include <QScrollBar>
#include <QSizeGrip>
#include <QSplitter>
#include <QTreeWidget>
#include <QTreeWidgetItemIterator>
#include <QTextBrowser>
#include <QTextDocument>
#include <QTextTable>
#include <QtMath>

#include "ui/FilePreviewDialog.h"
#include "markdown/MarkdownView.h"

class FilePreviewDialogTest : public QObject {
    Q_OBJECT

private slots:
    void dropsNativeTitleBarAndShowsNameOnce();
    void rendersHtmlContent();
    void markdownUsesSharedViewAndKeepsWideTablesInside();
    void longMarkdownScrollsWithinTheDialog();
    void rendersSideBySideDiffTable();
    void longFileNameIsElidedInsteadOfWideningWindow();
    void initialSizeTracksContentRegardlessOfName();
    void closeButtonsAccept();
    void escapeStillCloses();
    void stillResizableWithoutSystemFrame();
    void sizeGripActuallyResizesMarkdownPreview();
    void draggingAnyEdgeResizesTheWindow();
    void draggingVisiblePanelEdgeResizesTheMarkdownPreview();
    void resizeIsClampedToTheMinimumSize();
    void pressInTheMiddleDoesNotResize();
    void plainDocumentHasNoFileList();
    void panelActuallyPaintsItsBackground();
    void contentFontFollowsApplicationFont();
};

void FilePreviewDialogTest::dropsNativeTitleBarAndShowsNameOnce() {
    FilePreviewDialog dialog(QStringLiteral("report.md"), QStringLiteral("<p>hi</p>"));

    // 系统标题栏会挂「?」帮助按钮、并把文件名重复显示两遍，必须去掉。
    QVERIFY2(dialog.windowFlags().testFlag(Qt::FramelessWindowHint),
             "预览窗仍带系统标题栏，会重新出现「?」按钮和重复标题");

    // 去掉标题栏后，文件名只能由面板内的标签承担，漏了就完全看不到是哪个文件。
    auto* title = dialog.findChild<QLabel*>(QStringLiteral("filePreviewTitle"));
    QVERIFY(title != nullptr);
    QCOMPARE(title->text(), QStringLiteral("report.md"));
}

void FilePreviewDialogTest::rendersHtmlContent() {
    FilePreviewDialog dialog(QStringLiteral("report.md"),
                             QStringLiteral("<h1>标题</h1><p>正文内容</p>"));

    auto* content = dialog.findChild<QTextBrowser*>(QStringLiteral("filePreviewContent"));
    QVERIFY(content != nullptr);
    QVERIFY(content->isReadOnly());
    QVERIFY(content->toPlainText().contains(QStringLiteral("正文内容")));
}

void FilePreviewDialogTest::markdownUsesSharedViewAndKeepsWideTablesInside() {
    const QString markdown = QStringLiteral(
        "# 崩溃修复方案\n\n| 排名 | 调用栈 | 建议修复 |\n"
        "| --- | --- | --- |\n"
        "| 1 | `SurfaceImpl::present` | **先定位**，再修复 |\n");
    FilePreviewDialog dialog(QStringLiteral("report.md"), markdown, nullptr,
                             FilePreviewDialog::ContentFormat::Markdown);
    auto* view = dialog.findChild<MarkdownView*>(QStringLiteral("filePreviewMarkdownView"));
    QVERIFY(view != nullptr);
    QVERIFY(dialog.findChild<QTextBrowser*>(QStringLiteral("filePreviewContent")) == nullptr);
    dialog.resize(760, 520);
    dialog.show();
    QVERIFY(QTest::qWaitForWindowExposed(&dialog));
    view->selectAll();
    QVERIFY(view->selectedText().contains(QStringLiteral("崩溃修复方案")));
    QVERIFY(view->selectedText().contains(QStringLiteral("SurfaceImpl::present")));
    QCOMPARE(view->horizontalScrollBarPolicy(), Qt::ScrollBarAlwaysOff);
}

void FilePreviewDialogTest::longMarkdownScrollsWithinTheDialog() {
    QString markdown = QStringLiteral("# 长报告\n\n");
    for (int i = 0; i < 120; ++i)
        markdown += QStringLiteral("第 %1 段。\n\n").arg(i + 1);
    FilePreviewDialog dialog(QStringLiteral("report.md"), markdown, nullptr,
                             FilePreviewDialog::ContentFormat::Markdown);
    dialog.show();
    QVERIFY(QTest::qWaitForWindowExposed(&dialog));
    auto* view = dialog.findChild<MarkdownView*>(QStringLiteral("filePreviewMarkdownView"));
    QVERIFY(view != nullptr);
    QVERIFY(view->verticalScrollBar()->maximum() > 0);
    const int maxHeight = QApplication::primaryScreen()->availableGeometry().height() * 9 / 10;
    QVERIFY(dialog.height() <= maxHeight + 1);
}

void FilePreviewDialogTest::rendersSideBySideDiffTable() {
    const QString html = QStringLiteral(
        "<section><div>src/app.cpp</div><table><tr>"
        "<td>10</td><td><pre>before</pre></td>"
        "<td>10</td><td><pre>after</pre></td>"
        "</tr></table></section>");
    FilePreviewDialog dialog(QStringLiteral("remote-im-diff-repo.html"), html);

    auto* content = dialog.findChild<QTextBrowser*>(QStringLiteral("filePreviewContent"));
    QVERIFY(content != nullptr);
    const QTextCursor before = content->document()->find(QStringLiteral("before"));
    const QTextCursor after = content->document()->find(QStringLiteral("after"));
    QVERIFY2(!before.isNull() && !after.isNull(), "Diff 两侧代码没有进入 Qt 文档");
    QVERIFY2(before.currentTable() != nullptr, "删除侧没有落在表格中，无法左右对比");
    QCOMPARE(before.currentTable(), after.currentTable());
    QCOMPARE(before.currentTable()->columns(), 4);
}

void FilePreviewDialogTest::longFileNameIsElidedInsteadOfWideningWindow() {
    const QString longName =
        QStringLiteral("webrtc_qos_v1_delay_based_congestion_detection_and_trendline_filter_notes.md");
    FilePreviewDialog dialog(longName, QStringLiteral("<p>hi</p>"));
    dialog.resize(560, 420);
    dialog.show();
    QVERIFY(QTest::qWaitForWindowExposed(&dialog));

    auto* title = dialog.findChild<QLabel*>(QStringLiteral("filePreviewTitle"));
    QVERIFY(title != nullptr);
    // 超长文件名必须省略，而不是把窗口撑宽——否则一条长文件名就能把预览窗顶出屏幕。
    QVERIFY2(title->width() <= dialog.width(), "标题把窗口撑宽了");
    QVERIFY2(title->text() != longName, "超长文件名没有被省略");
    // 中间省略：末尾省略会把扩展名吃掉，看不出是 md 还是 html。
    QVERIFY2(title->text().endsWith(QStringLiteral(".md")), "省略方式吃掉了扩展名");
}

void FilePreviewDialogTest::initialSizeTracksContentRegardlessOfName() {
    QWidget parent;
    parent.resize(1200, 820);

    FilePreviewDialog shortDocument(
        QStringLiteral("short.md"),
        QStringLiteral("<h2>简短说明</h2><p>只有一行正文。</p>"),
        &parent);

    QString longHtml = QStringLiteral("<h2>长文档</h2>");
    for (int i = 0; i < 120; ++i) {
        longHtml += QStringLiteral("<p>第 %1 行：用于验证长内容会扩展到屏幕安全高度并滚动。</p>")
                        .arg(i + 1);
    }
    FilePreviewDialog longDocument(QStringLiteral("long.md"), longHtml, &parent);

    const QString diffHtml = QStringLiteral(
        "<table><tr><td>1</td><td>before</td><td>1</td><td>after</td></tr></table>");
    FilePreviewDialog diffDocument(
        QStringLiteral("remote-im-diff-repo.html"), diffHtml, &parent);

    QVERIFY2(shortDocument.height() < longDocument.height(),
             "短文档与长文档仍使用同一个固定初始高度");
    FilePreviewDialog ordinary(QStringLiteral("other.html"), diffHtml, &parent);
    QCOMPARE(diffDocument.size(), ordinary.size());

    longDocument.show();
    QVERIFY(QTest::qWaitForWindowExposed(&longDocument));
    auto* longContent = longDocument.findChild<QTextBrowser*>(
        QStringLiteral("filePreviewContent"));
    QVERIFY(longContent != nullptr);
    QVERIFY2(longContent->verticalScrollBar()->maximum() > 0,
             "长文档达到屏幕安全高度后没有提供垂直滚动");

    const QSize manualSize = shortDocument.size() + QSize(40, 30);
    shortDocument.resize(manualSize);
    QCoreApplication::processEvents();
    QCOMPARE(shortDocument.size(), manualSize);

    QScreen* screen = QApplication::screenAt(
        parent.mapToGlobal(parent.rect().center()));
    if (!screen) screen = QApplication::primaryScreen();
    QVERIFY(screen != nullptr);
    const QSize available = screen->availableGeometry().size();
    QVERIFY2(longDocument.width() <= qMax(1, qFloor(available.width() * 0.90)) + 1,
             "预览窗口初始宽度越过屏幕安全范围");
    QVERIFY2(longDocument.height() <= qMax(1, qFloor(available.height() * 0.90)) + 1,
             "预览窗口初始高度越过屏幕安全范围");
}

void FilePreviewDialogTest::closeButtonsAccept() {
    FilePreviewDialog dialog(QStringLiteral("report.md"), QStringLiteral("<p>hi</p>"));

    auto* close = dialog.findChild<QPushButton*>(QStringLiteral("filePreviewClose"));
    QVERIFY(close != nullptr);
    QCOMPARE(close->text(), QStringLiteral("关闭"));

    // 关闭出口只留底部这一个：标题栏再放一个 ✕ 就是并排的第二个出口，
    // 反而让人犹豫该点哪个（远程观看窗那次已经做过同样的取舍）。
    QVERIFY2(dialog.findChild<QPushButton*>(QStringLiteral("filePreviewCloseIcon")) == nullptr,
             "标题栏又出现了重复的关闭入口");

    QSignalSpy acceptedSpy(&dialog, &QDialog::accepted);
    close->click();
    QCOMPARE(acceptedSpy.count(), 1);
}

void FilePreviewDialogTest::escapeStillCloses() {
    FilePreviewDialog dialog(QStringLiteral("report.md"), QStringLiteral("<p>hi</p>"));
    dialog.show();
    QVERIFY(QTest::qWaitForWindowExposed(&dialog));

    // 去掉标题栏的 ✕ 之后，键盘上只剩 Esc 这一条退路，不能连它也失效。
    QSignalSpy finishedSpy(&dialog, &QDialog::finished);
    QTest::keyClick(&dialog, Qt::Key_Escape);
    QCOMPARE(finishedSpy.count(), 1);
}

namespace {

// 用显式的全局坐标发事件：拖上边/左边时窗口原点会跟着动，
// 若在每一步用 mapToGlobal 现算，第二次算出来的全局点就已经偏了。
void sendMouseAt(QWidget* widget, QEvent::Type type, const QPoint& global,
                 Qt::MouseButton button, Qt::MouseButtons buttons) {
    QMouseEvent event(type, widget->mapFromGlobal(global), global, button, buttons,
                      Qt::NoModifier);
    QApplication::sendEvent(widget, &event);
}

void dragEdge(QWidget* widget, const QPoint& grabLocal, const QPoint& delta) {
    const QPoint start = widget->mapToGlobal(grabLocal);
    sendMouseAt(widget, QEvent::MouseButtonPress, start, Qt::LeftButton, Qt::LeftButton);
    sendMouseAt(widget, QEvent::MouseMove, start + delta, Qt::NoButton, Qt::LeftButton);
    sendMouseAt(widget, QEvent::MouseButtonRelease, start + delta, Qt::LeftButton, Qt::NoButton);
}

}  // namespace

void FilePreviewDialogTest::plainDocumentHasNoFileList() {
    const QString html = QStringLiteral("<div class=\"file-index\"><ul><li><a href=\"#f0\">first</a></li>"
                                        "<li><a href=\"#f1\">second</a></li></ul></div><p>body</p>");
    FilePreviewDialog dialog(QStringLiteral("remote-im-diff-demo.html"), html);
    QVERIFY(!dialog.findChild<QSplitter*>());
    QVERIFY(dialog.findChild<QTextBrowser*>()->toPlainText().contains("first"));
}

void FilePreviewDialogTest::draggingAnyEdgeResizesTheWindow() {
    FilePreviewDialog dialog(QStringLiteral("report.md"), QStringLiteral("<p>hi</p>"));
    dialog.show();
    QVERIFY(QTest::qWaitForWindowExposed(&dialog));

    // 右边缘。外圈是对话框自己的透明区，子部件不该盖住它，
    // 否则真实鼠标根本点不到——这一条是「看得见的handle」测不出来的。
    const QPoint rightEdge(dialog.width() - 2, dialog.height() / 2);
    QVERIFY2(dialog.childAt(rightEdge) == nullptr, "右边缘被子部件盖住，真实鼠标点不到");

    QSize before = dialog.size();
    dragEdge(&dialog, rightEdge, QPoint(120, 0));
    QCOMPARE(dialog.width(), before.width() + 120);
    QCOMPARE(dialog.height(), before.height());

    // 下边缘。
    before = dialog.size();
    dragEdge(&dialog, QPoint(dialog.width() / 2, dialog.height() - 2), QPoint(0, 80));
    QCOMPARE(dialog.height(), before.height() + 80);
    QCOMPARE(dialog.width(), before.width());

    // 左边缘：变宽的同时窗口原点要跟着左移，否则就是「右边被拉长了」。
    before = dialog.size();
    const int leftBefore = dialog.geometry().left();
    dragEdge(&dialog, QPoint(2, dialog.height() / 2), QPoint(-100, 0));
    QCOMPARE(dialog.width(), before.width() + 100);
    QCOMPARE(dialog.geometry().left(), leftBefore - 100);
}

void FilePreviewDialogTest::draggingVisiblePanelEdgeResizesTheMarkdownPreview() {
    const QString markdown = QStringLiteral("# Report\n\n| A | B |\n|---|---|\n| 1 | 2 |");
    FilePreviewDialog dialog(QStringLiteral("report.md"), markdown, nullptr,
                             FilePreviewDialog::ContentFormat::Markdown);
    dialog.show();
    QVERIFY(QTest::qWaitForWindowExposed(&dialog));
    auto* panel = dialog.findChild<QFrame*>(QStringLiteral("filePreviewPanel"));
    QVERIFY(panel != nullptr);

    const QPoint edge = panel->mapToGlobal(QPoint(panel->width() - 12, panel->height() / 2));
    QWidget* hit = dialog.childAt(dialog.mapFromGlobal(edge));
    QCOMPARE(hit, static_cast<QWidget*>(panel));
    const int before = dialog.width();
    sendMouseAt(hit, QEvent::MouseButtonPress, edge, Qt::LeftButton, Qt::LeftButton);
    sendMouseAt(hit, QEvent::MouseMove, edge + QPoint(120, 0), Qt::NoButton,
                Qt::LeftButton);
    sendMouseAt(hit, QEvent::MouseButtonRelease, edge + QPoint(120, 0), Qt::LeftButton,
                Qt::NoButton);
    QCOMPARE(dialog.width(), before + 120);
}

void FilePreviewDialogTest::resizeIsClampedToTheMinimumSize() {
    FilePreviewDialog dialog(QStringLiteral("report.md"), QStringLiteral("<p>hi</p>"));
    dialog.show();
    QVERIFY(QTest::qWaitForWindowExposed(&dialog));

    // 拖右边／下边过头只需要尺寸不塌——这一半其实是 Qt 的 setGeometry
    // 自己按 minimumSize 夹住的，断言它并不能证明我们的夹取逻辑存在。
    dragEdge(&dialog, QPoint(dialog.width() - 2, dialog.height() / 2), QPoint(-100000, 0));
    QCOMPARE(dialog.width(), dialog.minimumWidth());
    dragEdge(&dialog, QPoint(dialog.width() / 2, dialog.height() - 2), QPoint(0, -100000));
    QCOMPARE(dialog.height(), dialog.minimumHeight());

    // 真正要自己夹的是**位置**：左／上边往里拖过头时，只夹尺寸的话 Qt 会保持
    // 最小尺寸、却让 topLeft 继续跟着鼠标滑走，窗口就一路飘出去了。
    QRect before = dialog.geometry();
    dragEdge(&dialog, QPoint(2, dialog.height() / 2), QPoint(100000, 0));
    QCOMPARE(dialog.width(), dialog.minimumWidth());
    QCOMPARE(dialog.geometry().left(), before.right() - dialog.minimumWidth() + 1);

    before = dialog.geometry();
    dragEdge(&dialog, QPoint(dialog.width() / 2, 2), QPoint(0, 100000));
    QCOMPARE(dialog.height(), dialog.minimumHeight());
    QCOMPARE(dialog.geometry().top(), before.bottom() - dialog.minimumHeight() + 1);
}

void FilePreviewDialogTest::pressInTheMiddleDoesNotResize() {
    FilePreviewDialog dialog(QStringLiteral("report.md"), QStringLiteral("<p>hi</p>"));
    dialog.show();
    QVERIFY(QTest::qWaitForWindowExposed(&dialog));

    const QSize before = dialog.size();
    // 正文中央离每条边都很远：在这里按住拖动是选中文字，不该动窗口尺寸。
    dragEdge(&dialog, dialog.rect().center(), QPoint(150, 150));
    QCOMPARE(dialog.size(), before);
}

void FilePreviewDialogTest::stillResizableWithoutSystemFrame() {
    FilePreviewDialog dialog(QStringLiteral("report.md"), QStringLiteral("<p>hi</p>"));

    // 无边框窗口没有系统缩放边框；少了 grip，长文档就只能在固定大小里滚，
    // 比原来的原生窗口更难用。
    auto* grip = dialog.findChild<QSizeGrip*>(QStringLiteral("filePreviewGrip"));
    QVERIFY2(grip != nullptr,
             "无边框预览窗没有缩放入口");
    QCOMPARE(grip->cursor().shape(), Qt::SizeFDiagCursor);
    QVERIFY2(!grip->toolTip().isEmpty(), "缩放入口没有向用户说明可以拖动调整大小");
}

void FilePreviewDialogTest::sizeGripActuallyResizesMarkdownPreview() {
    FilePreviewDialog dialog(QStringLiteral("report.md"), QStringLiteral("# Report"), nullptr,
                             FilePreviewDialog::ContentFormat::Markdown);
    dialog.show();
    QVERIFY(QTest::qWaitForWindowExposed(&dialog));
    auto* grip = dialog.findChild<QSizeGrip*>(QStringLiteral("filePreviewGrip"));
    QVERIFY(grip != nullptr);
    const QSize before = dialog.size();
    dragEdge(grip, grip->rect().center(), QPoint(120, 80));
    QVERIFY2(dialog.width() > before.width(), "The size grip did not change the dialog width");
    QVERIFY2(dialog.height() > before.height(), "The size grip did not change the dialog height");
}

void FilePreviewDialogTest::panelActuallyPaintsItsBackground() {
    FilePreviewDialog dialog(QStringLiteral("report.md"), QStringLiteral("<p>hi</p>"));
    dialog.resize(600, 460);
    dialog.show();
    QVERIFY(QTest::qWaitForWindowExposed(&dialog));

    // 只断言「控件存在」抓不到 QWidget 子类不画样式表背景这类坑（红条那次就是这么漏的）：
    // 窗口开了 WA_TranslucentBackground，圆角面板要是没画出来，整个预览就是一片透明。
    const QImage shot = dialog.grab().toImage();
    const QColor center = shot.pixelColor(shot.width() / 2, shot.height() / 2);
    QVERIFY2(center.alpha() > 0, "面板中心是全透明的，说明圆角面板根本没画出来");
}

void FilePreviewDialogTest::contentFontFollowsApplicationFont() {
    // MarkdownRenderer 的 CSS 只声明字号、不声明 font-family，正文字体族完全由
    // 文档默认字体决定。漏了这一步就会落到 Qt 在中文 Windows 上的默认宋体，
    // 衬线观感与界面其余部分（Segoe UI + 微软雅黑，见 main.cpp）脱节。
    const QFont previous = QApplication::font();
    QFont appFont;
    appFont.setFamilies({QStringLiteral("Segoe UI"), QStringLiteral("Microsoft YaHei")});
    appFont.setPixelSize(13);
    QApplication::setFont(appFont);

    FilePreviewDialog dialog(QStringLiteral("report.md"), QStringLiteral("<p>正文</p>"));
    auto* content = dialog.findChild<QTextBrowser*>(QStringLiteral("filePreviewContent"));
    QVERIFY(content != nullptr);
    QCOMPARE(content->document()->defaultFont().families(), appFont.families());

    QApplication::setFont(previous);
}

QTEST_MAIN(FilePreviewDialogTest)
#include "FilePreviewDialogTest.moc"

// 文件作用：验证桌面端Markdown 标题、代码块和列表在不同宽度下的实际排版。
// 运行边界：由测试进程驱动实际组件或替身，不作为正式 App 的用户入口。
#include <QImage>
#include <QDir>
#include <QFileInfo>
#include <QFontDatabase>
#include <QFontMetricsF>
#include <QPainter>
#include <QPaintEngine>
#include <QScopeGuard>
#include <QtMath>
#include <QtTest>

#include "markdown/MarkdownLayout.h"
#include "markdown/MarkdownCodeScrollState.h"

// 排版层的测试。
//
// 这一层不是「看起来漂不漂亮」——那个只能靠眼睛。能自动测的是**结构性**的东西：
// 窄了要变高、代码块不能被挤没、链接得点得中、选区取出来的文字要对。
// 这些正是改样式时最容易悄悄弄坏的部分。
//
// 需要 QApplication：QTextLayout 要碰字体引擎。

namespace {

MarkdownLayout laidOut(const QString& markdown, qreal width) {
    MarkdownLayout layout;
    layout.layout(MarkdownDocument::parse(markdown), MarkdownTheme::standard(1.0), width);
    return layout;
}

}  // namespace

class MarkdownLayoutTest : public QObject {
    Q_OBJECT

private slots:
    void linksPaintAsBlueTextWithoutAnUnderlineAndKeepTheirTarget();
    void localFileReferenceHitTestsKeepTheFullPathOutsideUrls();
    void typographyDoesNotInheritPlatformApplicationFonts();
    void codeCopyControlsStayInsideBlocksAndOutsideSourceViewport();
    void emptyDocumentTakesNoSpace();
    void narrowerWidthWrapsTaller();
    void chatSourceLinesStayOnDistinctVisualLines();
    void headingIsTallerThanBody();
    void codeBlockKeepsEveryLine();
    void listIndentsByDepth();
    void nestedListsUseCompactDistinctHierarchy();
    void unorderedListMarkersVaryByDepth();
    void quoteIsTallerThanItsContent();
    void linkHitTestingFindsHref();
    void selectionReadsBackTheText();
    void tableShortColumnsSurviveLongValues();
    void tableSelectionReachesEveryColumn_data();
    void tableSelectionReachesEveryColumn();
    void codeFontUsesCompatibleLatinCjkAndBoxAdvances();
    void narrowCodeKeepsSourceLinesWithoutChangingBodyWrap();
    void codeViewportScrollsLocallyAndPreservesSourceOffsets();
    void paintsWithoutTouchingOutsideTheClip();
    void clippedCodeProcessesOnlyVisibleLines_data();
    void clippedCodeProcessesOnlyVisibleLines();
    void listMarkersStayOutOfTheCopiedText();
    void decorativeMarkersIgnoreTextSelection_data();
    void decorativeMarkersIgnoreTextSelection();
    void deepIndentStopsGrowing();
};

void MarkdownLayoutTest::clippedCodeProcessesOnlyVisibleLines_data() {
    QTest::addColumn<bool>("selected");
    QTest::newRow("ordinary") << false;
    QTest::newRow("selected") << true;
}

void MarkdownLayoutTest::clippedCodeProcessesOnlyVisibleLines() {
    QFETCH(bool, selected);
    class TextCounter final : public QPaintEngine {
    public:
        int draws = 0;
        TextCounter() : QPaintEngine(AllFeatures) {}
        bool begin(QPaintDevice*) override { return true; }
        bool end() override { return true; }
        Type type() const override { return User; }
        void updateState(const QPaintEngineState&) override {}
        void drawPath(const QPainterPath&) override {}
        void drawPixmap(const QRectF&, const QPixmap&, const QRectF&) override {}
        void drawTextItem(const QPointF&, const QTextItem&) override { ++draws; }
    };
    class CountedDevice final : public QPaintDevice {
    public:
        mutable TextCounter engine;
        QPaintEngine* paintEngine() const override { return &engine; }
        int metric(PaintDeviceMetric metric) const override {
            switch (metric) {
                case PdmWidth: case PdmHeight: return 1024;
                case PdmDpiX: case PdmDpiY: case PdmPhysicalDpiX: case PdmPhysicalDpiY: return 96;
                case PdmDepth: return 32;
                case PdmDevicePixelRatio: return 1;
                case PdmDevicePixelRatioScaled: return devicePixelRatioFScale();
                default: return 0;
            }
        }
    } device;
    QString code = QStringLiteral("```text\n");
    for (int i = 0; i < 100; ++i) code += QStringLiteral("Owned line %1 with a long visible command tail\n").arg(i);
    code += QStringLiteral("```\n");
    auto layout = laidOut(code, 220);
    QCOMPARE(layout.codeBlocks().size(), 1);
    if (selected) layout.setSelection(0, layout.textLength());
    const QPointF origin(37, 53);
    const QRectF block = layout.codeBlocks().first().viewport.translated(origin);
    const QRectF clip(block.left(), block.center().y(), block.width(), 20);
    QPainter painter(&device);
    layout.paint(&painter, origin, clip, {{0, 40}});
    painter.end();
    // Record text processing before a raster engine could discard offscreen
    // pixels. Clipping pixels alone still sends all 100 source lines to draw.
    QVERIFY(device.engine.draws > 0);
    QVERIFY2(device.engine.draws <= 6, qPrintable(QStringLiteral("Processed %1 text draws for a 20px slice")
                                                     .arg(device.engine.draws)));
    QVERIFY(layout.selectableText().contains(QStringLiteral("Owned line 99")));
    if (selected) QCOMPARE(layout.selectedText(), layout.selectableText());

    // The optimization must preserve pixels as well as source/selection. Use
    // a full render as the reference, then crop it with the identical clip.
    const QSize pixels(350, qCeil(layout.height() + origin.y()) + 20);
    QImage full(pixels, QImage::Format_ARGB32_Premultiplied);
    full.fill(Qt::white);
    QPainter fullPainter(&full);
    layout.paint(&fullPainter, origin, {}, {{0, 40}});
    fullPainter.end();
    QImage expected(pixels, full.format());
    expected.fill(Qt::white);
    QPainter expectedPainter(&expected);
    expectedPainter.setClipRect(clip);
    expectedPainter.drawImage(QPoint(0, 0), full);
    expectedPainter.end();
    QImage actual(pixels, full.format());
    actual.fill(Qt::white);
    QPainter actualPainter(&actual);
    layout.paint(&actualPainter, origin, clip, {{0, 40}});
    actualPainter.end();
    QCOMPARE(actual, expected);
}

void MarkdownLayoutTest::localFileReferenceHitTestsKeepTheFullPathOutsideUrls() {
    const QString path = QStringLiteral("D:/Apollo/u3player-trial/native/engine/inc/stats/ApolloStatBase.h:141:2");
    const auto document = MarkdownDocument::parse(QStringLiteral("[SDK 计时代码](") + path + QLatin1Char(')'));
    auto theme = MarkdownTheme::standard(1.0);
    MarkdownLayout layout;
    layout.layout(document, theme, 190);
    QVERIFY(layout.selectableText().contains(QStringLiteral("[文件] ") + path));
    QVERIFY(layout.height() > theme.bodyPixelSize * 2);
    int hitRows = 0;
    for (int y = 0; y < qCeil(layout.height()); ++y) {
        bool rowHit = false;
        for (int x = 0; x < 190; ++x) {
            const QPointF point(x, y);
            QVERIFY(layout.linkAt(point).isEmpty());
            if (const auto reference = layout.fileReferenceAt(point)) {
                QCOMPARE(reference->reference, path);
                QCOMPARE(reference->line, 141);
                QCOMPARE(reference->column, 2);
                rowHit = true;
            }
        }
        if (rowHit) ++hitRows;
    }
    QVERIFY(hitRows > theme.bodyPixelSize * 2);
    QVERIFY(!layout.fileReferenceAt(QPointF(500, 5)));
    layout.setSelection(0, layout.textLength());
    QCOMPARE(layout.selectedText(), layout.selectableText());
    layout.clearSelection();
    // The file target uses the same visible link ink and actual glyph rendering.
    QImage actual(210, qCeil(layout.height()) + 20, QImage::Format_ARGB32_Premultiplied);
    QImage expected(actual.size(), actual.format());
    actual.fill(Qt::white);
    expected.fill(Qt::white);
    { QPainter painter(&actual); layout.paint(&painter, QPointF(10, 10)); }
    theme.text = theme.link;
    MarkdownLayout plain;
    plain.layout(MarkdownDocument::parse(layout.selectableText().trimmed()), theme, 190);
    { QPainter painter(&expected); plain.paint(&painter, QPointF(10, 10)); }
    QCOMPARE(actual, expected);
}

void MarkdownLayoutTest::linksPaintAsBlueTextWithoutAnUnderlineAndKeepTheirTarget() {
    auto theme = MarkdownTheme::standard(1.0);
    QCOMPARE(theme.link, QColor("#0066cc"));
    MarkdownLayout linked, plain;
    linked.layout(MarkdownDocument::parse("[Wine公开实现](https://example.com/owned-link)"), theme, 500);
    theme.text = theme.link;
    plain.layout(MarkdownDocument::parse("Wine公开实现"), theme, 500);
    QImage actual(520, 100, QImage::Format_ARGB32_Premultiplied), expected(actual.size(), actual.format());
    actual.fill(Qt::white);
    expected.fill(Qt::white);
    {
        QPainter painter(&actual);
        linked.paint(&painter, QPointF(10, 10));
    }
    {
        QPainter painter(&expected);
        plain.paint(&painter, QPointF(10, 10));
    }
    QCOMPARE(actual, expected);  // 同样的蓝色文字不能多出链接下划线像素。
    bool found = false;
    for (int y = 0; y < 80 && !found; ++y)
        for (int x = 0; x < 500 && !found; ++x)
            found = linked.linkAt(QPointF(x, y)) == QStringLiteral("https://example.com/owned-link");
    QVERIFY(found);
    linked.setSelection(0, linked.textLength());
    QCOMPARE(linked.selectedText(), QStringLiteral("Wine公开实现\n"));
}

void MarkdownLayoutTest::codeCopyControlsStayInsideBlocksAndOutsideSourceViewport() {
    const QString code = QStringLiteral("    a = 1;\n\n\treturn a;\n");
    for (qreal zoom : {0.8, 1.0, 1.5, 2.0}) {
        MarkdownLayout layout;
        layout.layout(MarkdownDocument::parse(QStringLiteral("> > ```cpp\n> > ")
                      + code.split(QLatin1Char('\n')).join(QStringLiteral("\n> > "))
                      + QStringLiteral("```")), MarkdownTheme::standard(zoom), 320 * zoom);
        QCOMPARE(layout.codeBlocks().size(), 1);
        const auto block = layout.codeBlocks().first();
        QCOMPARE(block.copyText, code);
        QVERIFY(!block.copyButton.isEmpty());
        QVERIFY(block.bounds.contains(block.copyButton));
        QVERIFY(!block.viewport.intersects(block.copyButton));
        QVERIFY(!block.scrollTrack().intersects(block.copyButton));
    }
}

void MarkdownLayoutTest::typographyDoesNotInheritPlatformApplicationFonts() {
    const QFont original = QApplication::font();
    const QString source = QStringLiteral("正文 and English **强调**\n\n`code 中文`\n\n- List");
    const auto baseline = laidOut(source, 400);
    QFont alternate(QStringLiteral("Times"));
    alternate.setWeight(QFont::Black);
    alternate.setItalic(true);
    QApplication::setFont(alternate);
    const auto changed = laidOut(source, 400);
    QApplication::setFont(original);
    QCOMPARE(changed.height(), baseline.height());
    QCOMPARE(changed.naturalWidth(), baseline.naturalWidth());
}

void MarkdownLayoutTest::emptyDocumentTakesNoSpace() {
    const MarkdownLayout layout = laidOut(QString(), 400);
    QVERIFY(layout.isEmpty());
    QCOMPARE(layout.height(), qreal(0));

    // 宽度为 0 时不能崩，也不能算出个高度来——窗口还没显示时就是这个状态。
    const MarkdownLayout zero = laidOut(QStringLiteral("有内容"), 0);
    QCOMPARE(zero.height(), qreal(0));
}

void MarkdownLayoutTest::chatSourceLinesStayOnDistinctVisualLines() {
    // HTML 换行和实际换行必须经过同一排版路径，表格内也不能被当成可见标签。
    const auto html = laidOut(QStringLiteral("A1<br>first<br/>second<br />last"), 1200);
    const auto lines = laidOut(QStringLiteral("A1\nfirst\nsecond\nlast"), 1200);
    QCOMPARE(html.height(), lines.height());
    const auto flatTable = laidOut(QStringLiteral("| A | B |\n| --- | --- |\n| first second | last |"), 1200);
    const auto multiTable = laidOut(QStringLiteral("| A | B |\n| --- | --- |\n| first<br><br>second | last |"), 1200);
    QVERIFY(multiTable.height() > flatTable.height());
    // 宽窗口没有自动折行干扰：每条真实换行都必须增加可见高度，并保留复制文本。
    const auto one = laidOut(QStringLiteral("A1 first recommendation"), 1200);
    auto report = laidOut(QStringLiteral("A1 first\nrecommendation one\nA2 second\nrecommendation two"), 1200);
    QVERIFY(report.height() >= one.height() * 3);
    const auto hard = laidOut(QStringLiteral("A1 first  \nrecommendation one  \nA2 second  \nrecommendation two"), 1200);
    QCOMPARE(report.height(), hard.height());
    report.setSelection(0, report.textLength());
    QCOMPARE(report.selectedText().trimmed(), QStringLiteral("A1 first\nrecommendation one\nA2 second\nrecommendation two"));
    QVERIFY(!report.selectedText().contains(QChar(QChar::LineSeparator)));
}

void MarkdownLayoutTest::narrowerWidthWrapsTaller() {
    // 折行是这一层最核心的行为。窄一半应该明显变高，
    // 而不是把字挤出可视区——原来用 QLabel 的 sizeHint 就栽在这儿。
    const QString text = QStringLiteral(
        "这是一段足够长的正文，长到在窄一点的容器里一定会折成好几行，"
        "用来确认排版真的按给定宽度在断行，而不是把内容溢出去。");
    const MarkdownLayout wide = laidOut(text, 600);
    const MarkdownLayout narrow = laidOut(text, 200);
    QVERIFY(wide.height() > 0);
    QVERIFY(narrow.height() > wide.height());
}

void MarkdownLayoutTest::headingIsTallerThanBody() {
    const MarkdownLayout heading = laidOut(QStringLiteral("# 标题"), 400);
    const MarkdownLayout body = laidOut(QStringLiteral("标题"), 400);
    QVERIFY(heading.height() > body.height());
}

void MarkdownLayoutTest::codeBlockKeepsEveryLine() {
    // 代码块里的空行要占位。压掉的话代码的分段就没了，读起来完全变样。
    const MarkdownLayout dense =
        laidOut(QStringLiteral("```\na\nb\n```"), 400);
    const MarkdownLayout spaced =
        laidOut(QStringLiteral("```\na\n\n\nb\n```"), 400);
    QVERIFY(spaced.height() > dense.height());

    // 复制出来的要是原文，一个字符都不改。
    QVERIFY(dense.selectableText().contains(QStringLiteral("a")));
    QVERIFY(dense.selectableText().contains(QStringLiteral("b")));
}

void MarkdownLayoutTest::narrowCodeKeepsSourceLinesWithoutChangingBodyWrap() {
    const QString first = QStringLiteral("0123456789ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz");
    const QString second = QStringLiteral("    缓冲区检查：保持代码行与原始空格，不因视口收窄拆成不同的行");
    const QString code = first + QLatin1Char('\n') + second + QLatin1Char('\n');
    const QString markdown = QStringLiteral("```text\n") + code + QStringLiteral("```");
    const auto wide = laidOut(markdown, 1200);
    const auto narrow = laidOut(markdown, 200);
    QCOMPARE(wide.selectableText(), code);
    QCOMPARE(narrow.selectableText(), code);
    // Horizontal overflow belongs to the code viewport. Narrowing the body
    // column must not add visual code rows or rewrite the copied source.
    QCOMPARE(narrow.height(), wide.height());

    const QString body = QStringLiteral("普通正文仍然需要按可用宽度折行，").repeated(12);
    QVERIFY(laidOut(body, 200).height() > laidOut(body, 1200).height());
}

void MarkdownLayoutTest::codeViewportScrollsLocallyAndPreservesSourceOffsets() {
    const QString code = QStringLiteral("HEAD_") + QStringLiteral("0123456789").repeated(12)
        + QStringLiteral("_TAIL_MARKER\n    preserved spaces\n");
    auto layout = laidOut(QStringLiteral("Body before\n\n```text\n") + code
        + QStringLiteral("```\n\nBody after"), 240);
    QCOMPARE(layout.codeBlocks().size(), 1);
    const auto block = layout.codeBlocks().first();
    QVERIFY(block.maximumOffset() > 0);
    QVERIFY(block.viewport.width() < block.contentWidth);
    MarkdownCodeScrollState state, independent;
    const QPointF inside = block.viewport.center();
    QVERIFY(!state.wheel(layout, inside, {}, QPoint(0, -120), Qt::NoModifier));
    QVERIFY(!state.wheel(layout, QPointF(0, 0), {}, QPoint(-120, 0), Qt::NoModifier));
    QVERIFY(state.offsets.isEmpty());
    QVERIFY(state.wheel(layout, inside, {}, QPoint(0, -120), Qt::ShiftModifier));
    QVERIFY(state.offsets.value(0) > 0);
    QVERIFY(independent.offsets.isEmpty());
    // Drag beyond either edge clamps to the source bounds and never modifies
    // the shared layout or another host's offset.
    const QRectF thumb = block.scrollThumb(state.offsets.value(0));
    QVERIFY(state.press(layout, thumb.center()));
    QVERIFY(state.move(layout, thumb.center() + QPointF(10000, 0)));
    QVERIFY(state.release());
    QCOMPARE(state.offsets.value(0), block.maximumOffset());
    const int tail = layout.selectableText().indexOf(QStringLiteral("TAIL_MARKER"));
    int reachableStart = -1, reachableEnd = -1;
    for (int x = qCeil(block.viewport.left()); x <= qFloor(block.viewport.right()); ++x) {
        const int position = layout.positionAt(QPointF(x, block.viewport.top() + 5), state.offsets);
        if (position == tail) reachableStart = x;
        if (position == tail + 11) reachableEnd = x;
    }
    QVERIFY(reachableStart >= 0 && reachableEnd >= 0);
    layout.setSelection(tail, tail + 11);
    QCOMPARE(layout.selectedText(), QStringLiteral("TAIL_MARKER"));

    const auto render = [&](const QHash<int, qreal>& offsets) {
        QImage image(280, qCeil(layout.height()) + 20, QImage::Format_ARGB32_Premultiplied);
        image.fill(Qt::white);
        QPainter painter(&image);
        layout.paint(&painter, QPointF(12, 10), image.rect(), offsets);
        return image;
    };
    const QImage initial = render({});
    const QImage shifted = render(state.offsets);
    QVERIFY(initial != shifted);
    const QRect changed = block.bounds.translated(12, 10).toAlignedRect().adjusted(-1, -1, 1, 1);
    for (int y = 0; y < initial.height(); ++y)
        for (int x = 0; x < initial.width(); ++x)
            if (!changed.contains(x, y)) QCOMPARE(initial.pixel(x, y), shifted.pixel(x, y));
    layout.setSelection(0, layout.textLength());
    QVERIFY(layout.selectedText().contains(code));
    QVERIFY(state.press(layout, block.scrollThumb(state.offsets.value(0)).center()));
    QVERIFY(state.move(layout, QPointF(-10000, thumb.center().y())));
    QVERIFY(state.release());
    QCOMPARE(state.offsets.value(0), qreal(0));
}

void MarkdownLayoutTest::listIndentsByDepth() {
    // 嵌套列表靠 depth 缩进。同样的字数，嵌套那份可用宽度更窄，所以更高。
    const QString flat = QStringLiteral("- 一段不算短的列表项文字，会折行的那种长度");
    const QString nested =
        QStringLiteral("- 外层\n  - 一段不算短的列表项文字，会折行的那种长度");
    const MarkdownLayout flatLayout = laidOut(flat, 220);
    const MarkdownLayout nestedLayout = laidOut(nested, 220);
    QVERIFY(nestedLayout.height() > flatLayout.height());
}

void MarkdownLayoutTest::nestedListsUseCompactDistinctHierarchy() {
    const QString leaf = QStringLiteral("同一段列表明细文字");
    const MarkdownLayout flat = laidOut(QStringLiteral("- ") + leaf, 600);
    const MarkdownLayout nested = laidOut(QStringLiteral("- x\n  - ") + leaf, 600);
    QVERIFY(nested.naturalWidth() - flat.naturalWidth() >= 16);

    const MarkdownLayout compact =
        laidOut(QStringLiteral("- 第一项\n- 第二项\n- 第三项\n- 第四项"), 600);
    const MarkdownTheme theme = MarkdownTheme::standard(1.0);
    const qreal fourLines = theme.bodyPixelSize * theme.lineHeightRatio * 4;
    // 四项只有三个列表间距；不能额外混入正文段间距。
    QVERIFY(compact.height() <= fourLines + theme.listItemSpacing * 3 + 1);
}

void MarkdownLayoutTest::unorderedListMarkersVaryByDepth() {
    const MarkdownTheme theme = MarkdownTheme::standard(1.0);
    QCOMPARE(theme.listBulletForDepth(0), QStringLiteral("•"));
    QCOMPARE(theme.listBulletForDepth(1), QStringLiteral("◦"));
    QCOMPARE(theme.listBulletForDepth(2), QStringLiteral("▪"));
    QCOMPARE(theme.listBulletForDepth(3), QStringLiteral("•"));
}

void MarkdownLayoutTest::quoteIsTallerThanItsContent() {
    // 引用要给内容留出内边距，不能贴着边。
    const MarkdownLayout quoted = laidOut(QStringLiteral("> 引用的一句话"), 400);
    const MarkdownLayout plain = laidOut(QStringLiteral("引用的一句话"), 400);
    QVERIFY(quoted.height() > plain.height());

    // 提示框还多一行标题。
    const MarkdownLayout callout =
        laidOut(QStringLiteral("> [!TIP]\n> 引用的一句话"), 400);
    QVERIFY(callout.height() > quoted.height());
}

void MarkdownLayoutTest::linkHitTestingFindsHref() {
    const MarkdownLayout layout =
        laidOut(QStringLiteral("[点我](https://example.com) 后面是普通文字"), 400);

    // 链接在第一行的最左边，取靠左的一小块一定落在链接里。
    QCOMPARE(layout.linkAt(QPointF(6, 8)), QStringLiteral("https://example.com"));
    // 行尾之外的空白不该算链接——那会让整行右边都变成可点的。
    QVERIFY(layout.linkAt(QPointF(395, 8)).isEmpty());
    // 内容下方的空白也不是链接。
    QVERIFY(layout.linkAt(QPointF(6, layout.height() + 40)).isEmpty());

    // 链接在**行尾**时最容易出事：xToCursor 会把行尾右边的空白一律映射到
    // 最后一个位置上，没有行宽判断的话整行右边都会变成可点的。
    const MarkdownLayout trailing =
        laidOut(QStringLiteral("前面是普通文字 [点我](https://example.com)"), 400);
    bool hitSomewhere = false;
    for (int x = 4; x < 400; x += 4) {
        if (!trailing.linkAt(QPointF(x, 8)).isEmpty()) hitSomewhere = true;
    }
    QVERIFY(hitSomewhere);
    QVERIFY(trailing.linkAt(QPointF(396, 8)).isEmpty());

    // 真正会出事的是**链接自己折行**：第一行是在链接中间断开的，
    // 行尾还剩一截空白，而 xToCursor 会把那截空白映射到断点上——
    // 断点在链接范围里，于是空白处也成了可点的链接。
    const MarkdownLayout wrapped = laidOut(
        QStringLiteral("[a very long link label that certainly wraps onto another line]"
                       "(https://example.com)"),
        200);
    QVERIFY(wrapped.height() > 24);  // 确实折了行
    QCOMPARE(wrapped.linkAt(QPointF(8, 8)), QStringLiteral("https://example.com"));
    QVERIFY(wrapped.linkAt(QPointF(198, 8)).isEmpty());
}

void MarkdownLayoutTest::selectionReadsBackTheText() {
    MarkdownLayout layout = laidOut(QStringLiteral("# 标题\n\n正文一段"), 400);
    const QString all = layout.selectableText();
    QVERIFY(all.contains(QStringLiteral("标题")));
    QVERIFY(all.contains(QStringLiteral("正文一段")));
    // 块之间要有换行，复制出来才是分段的。
    QVERIFY(all.contains(QStringLiteral("标题\n")));

    layout.setSelection(0, 2);
    QCOMPARE(layout.selectedText(), QStringLiteral("标题"));
    // 反着选也要能取出来——鼠标往回拖就是这种。
    layout.setSelection(2, 0);
    QCOMPARE(layout.selectedText(), QStringLiteral("标题"));
    layout.clearSelection();
    QVERIFY(layout.selectedText().isEmpty());

    // 越界的位置要被夹住，不能崩。
    layout.setSelection(-100, 100000);
    QCOMPARE(layout.selectedText(), all);
}

void MarkdownLayoutTest::tableShortColumnsSurviveLongValues() {
    const auto table = QStringLiteral("| 序号 | 平台 | 版本 | 函数 | 分类 | 风险 |\n"
                                      "|---|---|---|---|---|---|\n"
                                      "| 245 | Mac | 7.1.0 | %1 | 历史版本待确认 | 低 |").arg(QString(440, 'X'));
    auto layout = laidOut(table, 820);
    const auto text = layout.selectableText();
    const int first = text.indexOf("245");
    QVERIFY(first >= 0);
    bool sameLine = false;
    for (int y = 0; !sameLine && y < layout.height(); ++y) {
        bool left = false;
        for (int x = 0; x < 120; ++x) {
            const auto pos = layout.positionAt({qreal(x), qreal(y)});
            if (pos == first) left = true;
            if (left && pos == first + 3) { sameLine = true; break; }
        }
    }
    QVERIFY(sameLine);
}

void MarkdownLayoutTest::tableSelectionReachesEveryColumn_data() {
    QTest::addColumn<QString>("markdown");
    QTest::newRow("plain-cells")
        << QStringLiteral("| 尝试 | 结果 |\n| --- | --- |\n"
                          "| PowerShell + System.Drawing | 失败：PowerShell处于受限语言模式，Add-Type被拒绝 |\n");
    QTest::newRow("mixed-inline-code")
        << QStringLiteral("| 尝试 | 结果 |\n| --- | --- |\n"
                          "| PowerShell + `System.Drawing` | 失败：PowerShell处于受限语言模式，`Add-Type`被拒绝 |\n");
}

void MarkdownLayoutTest::tableSelectionReachesEveryColumn() {
    QFETCH(QString, markdown);
    // A wide table keeps both body cells on the same visual line. Picking the
    // first run with a matching y makes the entire second column unreachable.
    auto layout = laidOut(markdown, 1200);
    const QString first = QStringLiteral("PowerShell + System.Drawing");
    const QString second = QStringLiteral("失败：PowerShell处于受限语言模式，Add-Type被拒绝");
    const QString text = layout.selectableText();
    for (const QString& cell : {first, second}) {
        const int start = text.indexOf(cell);
        QVERIFY(start >= 0);
        bool firstEdgeReached = false;
        bool lastEdgeReached = false;
        for (int y = 0; y <= qCeil(layout.height()); ++y) {
            for (int x = 0; x <= 1200; ++x) {
                const int position = layout.positionAt(QPointF(x, y));
                firstEdgeReached |= position == start;
                lastEdgeReached |= position == start + cell.size();
            }
        }
        QVERIFY2(firstEdgeReached && lastEdgeReached,
                 qPrintable(QStringLiteral("Table cell cannot be selected by pointer: %1").arg(cell)));
        layout.setSelection(start, start + cell.size());
        QCOMPARE(layout.selectedText(), cell);
        layout.setSelection(start + cell.size(), start);
        QCOMPARE(layout.selectedText(), cell);
    }
}

void MarkdownLayoutTest::codeFontUsesCompatibleLatinCjkAndBoxAdvances() {
    const QString latinFont = QFINDTESTDATA("../resources/fonts/JetBrainsMono-latin-400.ttf");
    QVERIFY(!latinFont.isEmpty());
    const QDir fonts = QFileInfo(latinFont).dir();
    QList<int> registrations;
    const auto restoreFonts = qScopeGuard([&] {
        for (int id : registrations) QFontDatabase::removeApplicationFont(id);
    });
    for (const QString& path : {latinFont, fonts.filePath(QStringLiteral("NotoSansSC-Regular.otf")),
                               fonts.filePath(QStringLiteral("../../../Resources/fonts/SarasaFixedSC-Regular.ttf"))}) {
        if (!QFileInfo::exists(path)) continue;
        const int id = QFontDatabase::addApplicationFont(path);
        QVERIFY2(id >= 0, qPrintable(path));
        registrations.append(id);
    }
    const MarkdownTheme theme = MarkdownTheme::standard(1.0);
    QFont code;
    code.setFamilies({theme.codeFamily, QStringLiteral("Noto Sans SC")});
    code.setFamily(theme.codeFamily);
    code.setPixelSize(20);
    code.setHintingPreference(QFont::PreferNoHinting);
    const QFontMetricsF metrics(code);
    const qreal cell = metrics.horizontalAdvance(QStringLiteral("M"));
    QVERIFY(cell > 0);
    for (const QString& glyph : {QStringLiteral(" "), QStringLiteral("-"), QStringLiteral("|"),
                                 QStringLiteral("┌"), QStringLiteral("─"), QStringLiteral("│"),
                                 QStringLiteral("┐"), QStringLiteral("┴"), QStringLiteral("┘"),
                                 QStringLiteral("▼"), QStringLiteral("►"), QStringLiteral("◄")}) {
        QVERIFY2(qAbs(metrics.horizontalAdvance(glyph) - cell) < 0.25,
                 qPrintable(QStringLiteral("Code glyph %1 advance=%2, cell=%3, family=%4")
                                .arg(glyph).arg(metrics.horizontalAdvance(glyph)).arg(cell).arg(theme.codeFamily)));
    }
    QVERIFY(qAbs(metrics.horizontalAdvance(QStringLiteral("中")) - 2 * cell) < 0.25);
    QVERIFY(qAbs(metrics.horizontalAdvance(QStringLiteral("路径")) - 4 * cell) < 0.25);
}

void MarkdownLayoutTest::paintsWithoutTouchingOutsideTheClip() {
    // 长内容滚动时靠 clip 跳过屏幕外的东西，这是不用一条消息一个部件之后
    // 性能能撑住的关键。这里验证它真的没画到可见区之外。
    const MarkdownLayout layout = laidOut(
        QStringLiteral("第一段\n\n第二段\n\n第三段\n\n第四段\n\n第五段\n\n第六段"), 400);
    QVERIFY(layout.height() > 80);

    QImage image(400, static_cast<int>(layout.height()) + 8, QImage::Format_ARGB32);
    image.fill(Qt::white);
    {
        QPainter painter(&image);
        layout.paint(&painter, QPointF(0, 0), QRectF(0, 0, 400, 40));
    }

    bool paintedInsideClip = false;
    bool paintedOutsideClip = false;
    for (int y = 0; y < image.height(); ++y) {
        for (int x = 0; x < image.width(); ++x) {
            if (image.pixel(x, y) == qRgb(255, 255, 255)) continue;
            if (y < 40) {
                paintedInsideClip = true;
            } else {
                paintedOutsideClip = true;
            }
        }
    }
    QVERIFY(paintedInsideClip);
    QVERIFY(!paintedOutsideClip);

    // 可见区整个在内容外面时，一笔都不该画。
    // （跳过屏幕外内容省下的时间这里量不了，但至少能确认跳过的判断没跳错。）
    QImage below(400, 40, QImage::Format_ARGB32);
    below.fill(Qt::white);
    {
        QPainter painter(&below);
        layout.paint(&painter, QPointF(0, 0), QRectF(0, layout.height() + 100, 400, 40));
    }
    for (int y = 0; y < below.height(); ++y) {
        for (int x = 0; x < below.width(); ++x) {
            QCOMPARE(below.pixel(x, y), qRgb(255, 255, 255));
        }
    }
}

void MarkdownLayoutTest::decorativeMarkersIgnoreTextSelection_data() {
    QTest::addColumn<QString>("markdown");
    QTest::newRow("bullet") << QStringLiteral("- Prefix\n- `active_token`");
    QTest::newRow("number") << QStringLiteral("10. Prefix\n11. `active_token`");
}

void MarkdownLayoutTest::decorativeMarkersIgnoreTextSelection() {
    QFETCH(QString, markdown);
    auto theme = MarkdownTheme::standard(1.0);
    theme.listMarkerWidth = 48;
    theme.selection = QColor(QStringLiteral("#55ccff"));
    MarkdownLayout layout;
    layout.layout(MarkdownDocument::parse(markdown), theme, 500);
    const auto render = [&] {
        QImage image(500, qCeil(layout.height()), QImage::Format_ARGB32);
        image.fill(Qt::white);
        QPainter painter(&image);
        layout.paint(&painter, QPointF(0, 0));
        return image;
    };
    const QImage before = render();
    const int start = layout.selectableText().indexOf(QStringLiteral("active_token"));
    QVERIFY(start > 0);
    layout.setSelection(start, start + 12);
    QCOMPARE(layout.selectedText(), QStringLiteral("active_token"));
    const QImage selected = render();
    // Selecting the next item's body must not recolor the preceding marker.
    const QRect gutter(0, 0, theme.listMarkerWidth, before.height());
    QCOMPARE(selected.copy(gutter), before.copy(gutter));
    QVERIFY(selected != before); // The body really is highlighted.
    layout.clearSelection();
    QCOMPARE(layout.positionAt(QPointF(theme.listMarkerWidth - 1, theme.bodyPixelSize / 2.0)), 0);
}

void MarkdownLayoutTest::listMarkersStayOutOfTheCopiedText() {
    // 项目符号和序号是**装饰**，不是内容。收进可选文字的话，
    // 复制一段列表会变成每个符号单占一行——有序列表原来就是这样的。
    const MarkdownLayout layout =
        laidOut(QStringLiteral("- 第一项\n- 第二项\n\n1. 甲\n2. 乙"), 400);
    const QString text = layout.selectableText();

    QVERIFY(text.contains(QStringLiteral("第一项")));
    QVERIFY(text.contains(QStringLiteral("乙")));
    QVERIFY(!text.contains(QStringLiteral("•")));
    QVERIFY(!text.contains(QStringLiteral("1.")));
    QVERIFY(!text.contains(QStringLiteral("2.")));

    // 标记列要按整张列表里最宽的那个标记撑开：16px 放不下「10.」，
    // 定宽的话它会被折成两行，而且同一张列表各项的正文左边对不齐。
    //
    // 量的是**正文那一列往右挪了多少**（naturalWidth 里含每段的起点 x）。
    // 不用高度：高度得靠折行数变化才看得出来，而那取决于字号和宽度凑得准不准，
    // 字号一调断言就恒真了——正文从 15 改到 14 的时候就是这么失效的。
    // 也不能直接比「10.」有没有折行：标记的高度根本不参与行高计算。
    const MarkdownLayout narrowMarker = laidOut(QStringLiteral("1. 甲"), 400);
    const MarkdownLayout wideMarker = laidOut(QStringLiteral("10. 甲"), 400);
    QVERIFY(wideMarker.naturalWidth() > narrowMarker.naturalWidth());

    // 提示框的中文标题是生成出来的，同样不该混进复制的内容里。
    const MarkdownLayout callout =
        laidOut(QStringLiteral("> [!TIP]\n> 记得备份"), 400);
    QVERIFY(callout.selectableText().contains(QStringLiteral("记得备份")));
}

void MarkdownLayoutTest::deepIndentStopsGrowing() {
    // 缩进要封顶。不封的话十层嵌套会把正文推到列外面，每行只剩两三个字。
    //
    // 只断言「封顶以上高度相同」是不够的——叶子要是在两种宽度下都折成一样多行，
    // 那条断言恒真。所以**成对**断言：封顶以下要变，封顶以上不变。

    // 量某个深度下叶子那一项占了多高：整篇减去同样结构但叶子只有一个字的那篇。
    const auto leafHeight = [](int depth, const QString& leaf) {
        QString source;
        for (int level = 0; level < depth; ++level) {
            source += QString(level * 2, QLatin1Char(' ')) + QStringLiteral("- a%1").arg(level) +
                      QLatin1Char('\n');
        }
        source += QString(depth * 2, QLatin1Char(' ')) + QStringLiteral("- ") + leaf;
        // 宽度取窄：列越窄，每层缩进少掉的那 12px 占比越大，
        // 行数差得出来。用 400 宽的话多缩进三层也还是折一样多行，断言就恒真了。
        return laidOut(source, 180).height();
    };

    const QString leaf = QStringLiteral("一段够长的叶子节点文字用来看还剩多少宽度可用啊");
    const QString tiny = QStringLiteral("x");

    const qreal shallow = leafHeight(1, leaf) - leafHeight(1, tiny);
    const qreal atCap = leafHeight(4, leaf) - leafHeight(4, tiny);
    const qreal beyondCap = leafHeight(8, leaf) - leafHeight(8, tiny);

    QVERIFY(shallow > 0);
    // 封顶以下：越深越窄，叶子越高。这条保证上面那条不是恒真的。
    QVERIFY(atCap > shallow);
    // 封顶以上：不再变窄。
    QCOMPARE(beyondCap, atCap);
}

QTEST_MAIN(MarkdownLayoutTest)
#include "MarkdownLayoutTest.moc"

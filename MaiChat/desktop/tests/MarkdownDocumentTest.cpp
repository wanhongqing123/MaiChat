// 文件作用：验证桌面端Markdown 文档块、列表、代码和不安全链接的解析。
// 运行边界：由测试进程驱动实际组件或替身，不作为正式 App 的用户入口。
#include <QtTest>

#include "markdown/MarkdownDocument.h"

// 块树的测试。**这一层是纯函数**：一段文本进去、一棵树出来，不碰 QWidget、
// 不需要跑起界面，所以 Markdown 的结构性坑全放在这里测——嵌套列表、
// 代码块里的反引号、软换行、样式叠加。
//
// 绘制那一层（MarkdownView）的 bug 是"看起来不对"，只能靠眼睛；
// 两种混在一起会互相掩盖，所以分开。

namespace {

QString textOf(const QVector<MarkdownSpan>& spans) {
    QString text;
    for (const MarkdownSpan& span : spans) text += span.text;
    return text;
}

}  // namespace

class MarkdownDocumentTest : public QObject {
    Q_OBJECT

private slots:
    void cjkStrongLabelsKeepPunctuationAndSource();
    void parsesParagraphsAndHeadings();
    void stacksInlineStyles();
    void keepsCodeBlockVerbatim();
    void keepsCodeCopyIndentation_data();
    void keepsCodeCopyIndentation();
    void replacesNullCodeForCopy();
    void limitsCodeCopyInPreview();
    void keepsFencedCodeInsideListItem();
    void flattensNestedLists();
    void readsTaskListsAndOrderedNumbers();
    void dropsUnsafeLinkTargets();
    void localFileReferencesKeepTheReadablePath();
    void localFileReferenceTargets_data();
    void localFileReferenceTargets();
    void localReferenceSyntaxStaysInsideTheExistingParser();
    void preservesChatSoftBreaks();
    void rendersInlineHtmlBreaksWithoutChangingLiterals();
    void keepsSourceForCopying();
    void plainTextIsOneLine();
    void parsesTables();
    void tablesAfterCaptionsAndNumberedReports();
    void nestsQuotesByDepth();
    void recognizesCallouts();
    void previewPrefixPreservesParsedStylesAndReferences();
    void previewPrefixBoundsTreesWithoutMutatingSource();
};

void MarkdownDocumentTest::cjkStrongLabelsKeepPunctuationAndSource() {
    const QString source = QStringLiteral(
        "- **软解：**强制关闭 NV12 上传优化。\n"
        "- **硬解 NT：**保留补 `RENDER_TARGET` 标志的候选改动。\n");
    const auto document = MarkdownDocument::parse(source);
    QCOMPARE(document.source(), source);
    QCOMPARE(document.blocks().size(), 1);
    const auto& items = document.blocks()[0].items;
    QCOMPARE(items.size(), 2);
    QCOMPARE(textOf(items[0].spans), QStringLiteral("软解：强制关闭 NV12 上传优化。"));
    QCOMPARE(items[0].spans[0].text, QStringLiteral("软解："));
    QVERIFY(items[0].spans[0].styles.testFlag(MarkdownStyle::Bold));
    QCOMPARE(items[1].spans[0].text, QStringLiteral("硬解 NT："));
    QVERIFY(items[1].spans[0].styles.testFlag(MarkdownStyle::Bold));
    bool hasCode = false;
    for (const auto& span : items[1].spans)
        if (span.text == QStringLiteral("RENDER_TARGET")) hasCode = span.styles.testFlag(MarkdownStyle::Code);
    QVERIFY(hasCode);
    const QString literal =
        QStringLiteral("`**软解：**强制`\n\n```text\n**软解：**强制\n```\n\n\\*\\*软解：\\*\\*强制");
    const auto unchanged = MarkdownDocument::parse(literal);
    QCOMPARE(unchanged.blocks()[0].spans[0].text, QStringLiteral("**软解：**强制"));
    QVERIFY(!unchanged.blocks()[0].spans[0].styles.testFlag(MarkdownStyle::Bold));
    const auto& codeBlock = unchanged.blocks()[1];
    QCOMPARE(codeBlock.code, QStringLiteral("**软解：**强制\n"));
    QCOMPARE(codeBlock.copyCode.isNull() ? codeBlock.code : codeBlock.copyCode, QStringLiteral("**软解：**强制\n"));
    QCOMPARE(textOf(unchanged.blocks()[2].spans), QStringLiteral("**软解：**强制"));
    // 该扩展只允许紧接中日韩文字的双星结束符，不改变英文或单星的边界。
    for (const auto& tail :
         {QStringLiteral("正文"), QStringLiteral("続き"), QStringLiteral("한글"), QString::fromUtf8("𠀀")}) {
        const auto adjacent = MarkdownDocument::parse(QStringLiteral("**标签：**") + tail);
        QCOMPARE(adjacent.blocks()[0].spans[0].text, QStringLiteral("标签："));
        QVERIFY(adjacent.blocks()[0].spans[0].styles.testFlag(MarkdownStyle::Bold));
        QCOMPARE(textOf(adjacent.blocks()[0].spans), QStringLiteral("标签：") + tail);
    }
    for (const auto& text : {QStringLiteral("**label:**tail"), QStringLiteral("*软解：*强制"),
                             QStringLiteral("__软解：__强制"), QStringLiteral("**标签：正文")}) {
        const auto literalDocument = MarkdownDocument::parse(text);
        QCOMPARE(textOf(literalDocument.blocks()[0].spans), text);
    }
}

void MarkdownDocumentTest::previewPrefixPreservesParsedStylesAndReferences() {
    const QString source = QStringLiteral("> [!NOTE]\n> [**owned**][later]\n\nsecond\n\n[later]: https://example.com\n");
    const auto full = MarkdownDocument::parse(source);
    const auto prefix = full.prefixForPreview(1, 64);
    QCOMPARE(prefix.blocks().size(), 1);
    QCOMPARE(prefix.blocks()[0].callout, MarkdownCallout::Note);
    QCOMPARE(prefix.blocks()[0].quoteIds, full.blocks()[0].quoteIds);
    QCOMPARE(prefix.blocks()[0].spans[0].href, QStringLiteral("https://example.com"));
    QVERIFY(prefix.blocks()[0].spans[0].styles.testFlag(MarkdownStyle::Bold));
    QCOMPARE(prefix.source(), source);
    QCOMPARE(full.blocks().size(), 2);
}

void MarkdownDocumentTest::previewPrefixBoundsTreesWithoutMutatingSource() {
    const auto paragraph = MarkdownDocument::parse(QStringLiteral("**abcdef** tail\n\nnext"));
    QCOMPARE(paragraph.prefixForPreview(1, 3).blocks()[0].spans[0].text, QStringLiteral("abc"));
    QCOMPARE(textOf(paragraph.blocks()[0].spans), QStringLiteral("abcdef tail"));
    QVERIFY(paragraph.prefixForPreview(0, 30).isEmpty());
    QVERIFY(paragraph.prefixForPreview(30, 0).isEmpty());
    const auto code = MarkdownDocument::parse(QStringLiteral("```cpp\nabcdefgh\n```"));
    QCOMPARE(code.prefixForPreview(2, 3).blocks()[0].code, QStringLiteral("abc"));
    QCOMPARE(code.prefixForPreview(2, 3).blocks()[0].language, QStringLiteral("cpp"));
    const auto list = MarkdownDocument::parse(QStringLiteral("- [x] first\n- second\n- third"));
    const auto listPrefix = list.prefixForPreview(1, 8);
    QCOMPARE(listPrefix.blocks().size(), 1);
    QVERIFY(listPrefix.blocks()[0].items.size() < list.blocks()[0].items.size());
    QVERIFY(listPrefix.blocks()[0].items[0].checked);
    const auto table = MarkdownDocument::parse(QStringLiteral("| a | b |\n|---|---|\n| c | d |\n| e | f |"));
    QVERIFY(table.prefixForPreview(2, 6).blocks()[0].rows.size() < table.blocks()[0].rows.size());
    const auto unicode = MarkdownDocument::parse(QString::fromUtf8("A😀B"));
    QCOMPARE(unicode.prefixForPreview(1, 2).plainText(), QStringLiteral("A"));
    const auto shortItems = MarkdownDocument::parse(QStringLiteral("- x\n").repeated(2000));
    QVERIFY(!shortItems.isEmpty());
    QVERIFY(shortItems.prefixForPreview(64, 8192).blocks()[0].items.size() <= 512);
}

void MarkdownDocumentTest::rendersInlineHtmlBreaksWithoutChangingLiterals() {
    const QString source = QStringLiteral(
        "| Case | Result |\n| --- | --- |\n"
        "| **Expected**:<br>320x180<br><br>details | Actual:<br/>320x240<br />next<BR>last |\n\n"
        "a<br>b\n\n`<br>` \\<br> &lt;br&gt; <!-- <br> --> <span title=\"<br>\">x</span>\n\n"
        "```html\n<br>\n```\n");
    const auto document = MarkdownDocument::parse(source);
    QCOMPARE(document.source(), source);
    const auto& blocks = document.blocks();
    QCOMPARE(blocks[0].kind, MarkdownBlockKind::Table);
    QCOMPARE(textOf(blocks[0].rows[1][0]), QStringLiteral("Expected:\n320x180\n\ndetails"));
    QVERIFY(blocks[0].rows[1][0][0].styles.testFlag(MarkdownStyle::Bold));
    QCOMPARE(textOf(blocks[0].rows[1][1]), QStringLiteral("Actual:\n320x240\nnext\nlast"));
    QCOMPARE(textOf(blocks[1].spans), QStringLiteral("a\nb"));
    QCOMPARE(textOf(blocks[2].spans),
             QStringLiteral("<br> <br> &lt;br&gt; <!-- <br> --> <span title=\"<br>\">x</span>"));
    QCOMPARE(blocks[3].code, QStringLiteral("<br>\n"));
}

void MarkdownDocumentTest::parsesParagraphsAndHeadings() {
    const MarkdownDocument document =
        MarkdownDocument::parse(QStringLiteral("# 标题\n\n第一段\n\n## 小标题\n\n第二段"));
    const QVector<MarkdownBlock>& blocks = document.blocks();
    QCOMPARE(blocks.size(), 4);

    QCOMPARE(blocks[0].kind, MarkdownBlockKind::Heading);
    QCOMPARE(blocks[0].headingLevel, 1);
    QCOMPARE(textOf(blocks[0].spans), QStringLiteral("标题"));

    QCOMPARE(blocks[1].kind, MarkdownBlockKind::Paragraph);
    QCOMPARE(textOf(blocks[1].spans), QStringLiteral("第一段"));

    QCOMPARE(blocks[2].kind, MarkdownBlockKind::Heading);
    QCOMPARE(blocks[2].headingLevel, 2);
}

void MarkdownDocumentTest::stacksInlineStyles() {
    // 样式会叠加，所以内部用的是位标志而不是枚举。
    // 「加粗的链接」「链接里的行内代码」都是真实会出现的组合。
    const MarkdownDocument document = MarkdownDocument::parse(
        QStringLiteral("普通 **粗体** `代码` ~~删除~~ [**粗链接**](https://example.com)"));
    QCOMPARE(document.blocks().size(), 1);
    const QVector<MarkdownSpan>& spans = document.blocks()[0].spans;

    const auto findStyled = [&spans](MarkdownStyle style) -> MarkdownSpan {
        for (const MarkdownSpan& span : spans) {
            if (span.styles.testFlag(style)) return span;
        }
        return {};
    };

    QCOMPARE(findStyled(MarkdownStyle::Bold).text, QStringLiteral("粗体"));
    QCOMPARE(findStyled(MarkdownStyle::Code).text, QStringLiteral("代码"));
    QCOMPARE(findStyled(MarkdownStyle::Strike).text, QStringLiteral("删除"));

    // 这一条是这个用例存在的理由：粗体**和**链接必须同时成立。
    const MarkdownSpan link = findStyled(MarkdownStyle::Link);
    QCOMPARE(link.text, QStringLiteral("粗链接"));
    QVERIFY(link.styles.testFlag(MarkdownStyle::Bold));
    QCOMPARE(link.href, QStringLiteral("https://example.com"));
}

void MarkdownDocumentTest::keepsCodeBlockVerbatim() {
    // 代码内容不解析行内语法，渲染及复制各自保留相应的缩进表示。
    const MarkdownDocument document =
        MarkdownDocument::parse(QStringLiteral("```cpp\nint main() {\n    return **0**;\n}\n```"));
    QCOMPARE(document.blocks().size(), 1);
    const MarkdownBlock& block = document.blocks()[0];
    QCOMPARE(block.kind, MarkdownBlockKind::Code);
    QCOMPARE(block.language, QStringLiteral("cpp"));
    // 里面的 ** 不是粗体，是代码。缩进也要原样保留。
    QCOMPARE(block.code, QStringLiteral("int main() {\n    return **0**;\n}\n"));
    QVERIFY(block.copyCode.isNull());
}

void MarkdownDocumentTest::keepsCodeCopyIndentation_data() {
    QTest::addColumn<QString>("markdown");
    QTest::addColumn<QString>("rendered");
    QTest::addColumn<QString>("copied");
    QTest::newRow("fenced-tabs") << QStringLiteral("```text\n\talpha\n\t\tbeta\n \tspace\n```")
                                 << QStringLiteral("    alpha\n        beta\n    space\n")
                                 << QStringLiteral("\talpha\n\t\tbeta\n \tspace\n");
    QTest::newRow("quoted-tabs") << QStringLiteral("> ```\n> \talpha\n> \t\tbeta\n> ```")
                                 << QStringLiteral("  alpha\n      beta\n") << QStringLiteral("\talpha\n\t\tbeta\n");
    QTest::newRow("nested-quoted-tab") << QStringLiteral("> > ```\n> > \talpha\n> > ```")
                                       << QStringLiteral("    alpha\n") << QStringLiteral("\talpha\n");
    QTest::newRow("quote-consumes-part-of-tab")
        << QStringLiteral("> ```\n>\talpha\n> ```") << QStringLiteral("  alpha\n") << QStringLiteral("  alpha\n");
    QTest::newRow("fence-indent-and-partial-tab")
        << QStringLiteral("  ```\n  \talpha\n\tbeta\n  ```") << QStringLiteral("  alpha\n  beta\n")
        << QStringLiteral("\talpha\n  beta\n");
    QTest::newRow("indented-code-tabs") << QStringLiteral("\t\talpha\n\t    beta\n")
                                        << QStringLiteral("    alpha\n    beta\n")
                                        << QStringLiteral("\talpha\n    beta\n");
    QTest::newRow("blank-lines-around-and-between-source-lines")
        << QStringLiteral("```\n\t\n\talpha\n \t\n\tbeta\n\t\n```")
        << QStringLiteral("    \n    alpha\n    \n    beta\n    \n")
        << QStringLiteral("\t\n\talpha\n \t\n\tbeta\n\t\n");
    QTest::newRow("quoted-blank-lines") << QStringLiteral("> ```\n> \t\n> \talpha\n> \t\n> ```")
                                        << QStringLiteral("  \n  alpha\n  \n") << QStringLiteral("\t\n\talpha\n\t\n");
    // 全为空白的代码块没有源正文回调，保留规范化空白及行数，不猜测围栏位置。
    QTest::newRow("only-blank-lines-without-source-anchor")
        << QStringLiteral("```\n\t\n \t\n```") << QStringLiteral("    \n    \n") << QStringLiteral("    \n    \n");
    QTest::newRow("crlf-source-lines") << QStringLiteral("```\r\n\t\r\n\talpha\r\n\t\r\n```\r\n")
                                       << QStringLiteral("    \n    alpha\n    \n")
                                       << QStringLiteral("\t\n\talpha\n\t\n");
    QTest::newRow("unfinished-fence-at-eof")
        << QStringLiteral("```\n\talpha") << QStringLiteral("    alpha\n") << QStringLiteral("\talpha\n");
}

void MarkdownDocumentTest::keepsCodeCopyIndentation() {
    QFETCH(QString, markdown);
    QFETCH(QString, rendered);
    QFETCH(QString, copied);
    const auto document = MarkdownDocument::parse(markdown);
    QCOMPARE(document.blocks().size(), 1);
    const auto& block = document.blocks().first();
    QCOMPARE(block.kind, MarkdownBlockKind::Code);
    QCOMPARE(block.code, rendered);
    QCOMPARE(block.copyCode.isNull() ? block.code : block.copyCode, copied);
    if (copied != rendered) QVERIFY(!block.copyCode.isNull());
    QCOMPARE(document.source(), markdown);
}

void MarkdownDocumentTest::replacesNullCodeForCopy() {
    const QString markdown =
        QStringLiteral("```\n\t") + QChar(0) + QStringLiteral("x\n\t") + QChar(0) + QStringLiteral("\n\talpha\n```");
    const auto document = MarkdownDocument::parse(markdown);
    QCOMPARE(document.blocks().size(), 1);
    const auto& block = document.blocks().first();
    QCOMPARE(block.code, QStringLiteral("    \ufffdx\n    \ufffd\n    alpha\n"));
    QCOMPARE(block.copyCode, QStringLiteral("\t\ufffdx\n\t\ufffd\n\talpha\n"));
    QVERIFY(!block.copyCode.contains(QChar(0)));
    QVERIFY(block.spans.isEmpty());
}

void MarkdownDocumentTest::limitsCodeCopyInPreview() {
    const auto document = MarkdownDocument::parse(QStringLiteral("```\n\talpha\n\tbeta\n```"));
    const auto complete = document.prefixForPreview(1, 100);
    QCOMPARE(complete.blocks().first().copyCode, document.blocks().first().copyCode);
    const auto clipped = document.prefixForPreview(1, 5);
    QCOMPARE(clipped.blocks().first().code, QStringLiteral("    a"));
    QVERIFY(clipped.blocks().first().copyCode.isNull());
    QCOMPARE(document.blocks().first().copyCode, QStringLiteral("\talpha\n\tbeta\n"));
}

void MarkdownDocumentTest::keepsFencedCodeInsideListItem() {
    const MarkdownDocument document =
        MarkdownDocument::parse(QStringLiteral("1. 调用驱动接口：\n\n"
                                               "   ```cpp\n"
                                               "   do {\n"
                                               "       submit();\n"
                                               "   } while (busy());\n"
                                               "   ```\n\n"
                                               "   代码块之后的说明仍属于这个列表项。\n\n"
                                               "2. 第二项"));

    QCOMPARE(document.blocks().size(), 1);
    const MarkdownBlock& list = document.blocks().first();
    QCOMPARE(list.kind, MarkdownBlockKind::List);
    QCOMPARE(list.items.size(), 2);
    const QString first = textOf(list.items[0].spans);
    QVERIFY(first.contains(QStringLiteral("submit();")));
    QVERIFY(first.contains(QStringLiteral("代码块之后的说明")));
    QVERIFY(list.items[0].spans.constFirst().styles.testFlag(MarkdownStyle::Normal));
    bool hasCode = false;
    for (const MarkdownSpan& span : list.items[0].spans) {
        if (span.styles.testFlag(MarkdownStyle::Code)) hasCode = true;
    }
    QVERIFY(hasCode);
    QCOMPARE(textOf(list.items[1].spans), QStringLiteral("第二项"));
}

void MarkdownDocumentTest::flattensNestedLists() {
    // 嵌套列表**摊平存**，靠 depth 区分。绘制时只需要知道缩进多少，
    // 递归结构反而要在画的时候再展平一次。
    const MarkdownDocument document = MarkdownDocument::parse(
        QStringLiteral("- 一级 A\n  - 二级 A1\n  - 二级 A2\n- 一级 B"));
    QCOMPARE(document.blocks().size(), 1);
    const MarkdownBlock& block = document.blocks()[0];
    QCOMPARE(block.kind, MarkdownBlockKind::List);
    QCOMPARE(block.items.size(), 4);

    QCOMPARE(block.items[0].depth, 0);
    QCOMPARE(textOf(block.items[0].spans), QStringLiteral("一级 A"));
    QCOMPARE(block.items[1].depth, 1);
    QCOMPARE(textOf(block.items[1].spans), QStringLiteral("二级 A1"));
    QCOMPARE(block.items[2].depth, 1);
    QCOMPARE(block.items[3].depth, 0);
}

void MarkdownDocumentTest::readsTaskListsAndOrderedNumbers() {
    const MarkdownDocument tasks =
        MarkdownDocument::parse(QStringLiteral("- [x] 做完了\n- [ ] 还没做"));
    QCOMPARE(tasks.blocks().size(), 1);
    QCOMPARE(tasks.blocks()[0].items.size(), 2);
    QVERIFY(tasks.blocks()[0].items[0].hasCheckbox);
    QVERIFY(tasks.blocks()[0].items[0].checked);
    QVERIFY(tasks.blocks()[0].items[1].hasCheckbox);
    QVERIFY(!tasks.blocks()[0].items[1].checked);

    // 有序列表要把序号算出来——绘制层不该再去数一遍，
    // 而且起始序号可以不是 1（"3. " 开头是合法的）。
    const MarkdownDocument ordered =
        MarkdownDocument::parse(QStringLiteral("3. 第三\n4. 第四\n5. 第五"));
    QCOMPARE(ordered.blocks().size(), 1);
    const QVector<MarkdownListItem>& items = ordered.blocks()[0].items;
    QCOMPARE(items.size(), 3);
    QCOMPARE(items[0].number, 3);
    QCOMPARE(items[1].number, 4);
    QCOMPARE(items[2].number, 5);
    QVERIFY(!items[0].hasCheckbox);
}

void MarkdownDocumentTest::localFileReferencesKeepTheReadablePath() {
    const QString path = QStringLiteral("D:/Apollo/u3player-trial/native/engine/inc/stats/ApolloStatBase.h:141");
    const QString source = QStringLiteral("[SDK 计时代码](") + path + QLatin1Char(')');
    const auto document = MarkdownDocument::parse(source);
    QCOMPARE(document.source(), source);
    const auto visible = textOf(document.blocks()[0].spans);
    QVERIFY2(visible.contains(path), qPrintable(visible));
    QVERIFY(visible.contains(QStringLiteral("[文件]")));
    QVERIFY(visible.contains(QStringLiteral("SDK 计时代码")));
    for (const auto& span : document.blocks()[0].spans) QVERIFY(span.href.isEmpty());
}

void MarkdownDocumentTest::localFileReferenceTargets_data() {
    QTest::addColumn<QString>("target");
    QTest::addColumn<QString>("path");
    QTest::addColumn<int>("line");
    QTest::addColumn<int>("column");
    QTest::newRow("drive-line") << QStringLiteral("D:/Apollo/ApolloStatBase.h:141")
                                << QStringLiteral("D:/Apollo/ApolloStatBase.h") << 141 << 0;
    QTest::newRow("native-drive-column") << QStringLiteral("D:\\Apollo\\ApolloStatBase.h:141:2")
                                         << QStringLiteral("D:\\Apollo\\ApolloStatBase.h") << 141 << 2;
    QTest::newRow("spaced-angle") << QStringLiteral("D:/Apollo Trial/计时 header.h:141")
                                  << QStringLiteral("D:/Apollo Trial/计时 header.h") << 141 << 0;
    QTest::newRow("posix") << QStringLiteral("/workspace/stats/header.h:9:3")
                           << QStringLiteral("/workspace/stats/header.h") << 9 << 3;
    QTest::newRow("no-location") << QStringLiteral("D:/Apollo/header.h") << QStringLiteral("D:/Apollo/header.h") << 0 << 0;
}

void MarkdownDocumentTest::localFileReferenceTargets() {
    QFETCH(QString, target);
    QFETCH(QString, path);
    QFETCH(int, line);
    QFETCH(int, column);
    const QString source = QStringLiteral("[**代码**](<") + target + QStringLiteral(">)");
    const auto document = MarkdownDocument::parse(source);
    QCOMPARE(document.source(), source);
    const auto& spans = document.blocks()[0].spans;
    QVERIFY(spans[0].styles.testFlag(MarkdownStyle::Bold));
    QVERIFY(spans[0].fileReference.has_value());
    const auto reference = *spans[0].fileReference;
    QCOMPARE(reference.reference, target);
    QCOMPARE(reference.path, path);
    QCOMPARE(reference.line, line);
    QCOMPARE(reference.column, column);
    QVERIFY(spans[0].href.isEmpty());
    QVERIFY(textOf(spans).contains(QStringLiteral("[文件] ") + target));
    const auto preview = document.prefixForPreview(1, 5);
    QVERIFY(preview.blocks()[0].spans[0].fileReference == spans[0].fileReference);
}

void MarkdownDocumentTest::localReferenceSyntaxStaysInsideTheExistingParser() {
    for (const QString& source : {
             QStringLiteral("`[代码](D:/Apollo/header.h:141)`"),
             QStringLiteral("\\[转义](D:/Apollo/header.h:141)"),
             QStringLiteral("[空格](D:/Apollo Trial/header.h:141)"),
             QStringLiteral("[相对](D:header.h:141)"),
             QStringLiteral("[UNC](//server/share/header.h:141)"),
             QStringLiteral("[无效行号](D:/Apollo/header.h:0)"),
             QStringLiteral("[溢出](D:/Apollo/header.h:999999999999999999999)"),
             QStringLiteral("[ADS](D:/Apollo/header.h:stream)"),
             QStringLiteral("[危险](javascript:alert(1))")}) {
        const auto document = MarkdownDocument::parse(source);
        QCOMPARE(document.source(), source);
        for (const auto& block : document.blocks())
            for (const auto& span : block.spans) {
                QVERIFY2(!span.fileReference, qPrintable(source));
                QVERIFY(span.href.isEmpty());
            }
        QVERIFY(!document.plainText().contains(QStringLiteral("[文件]")));
    }
    // Attribute escapes/entities are decoded by md4c's attribute contract, not a second source parser.
    const auto escaped = MarkdownDocument::parse(QStringLiteral("[代码](D:/Apollo/Trial\\(old\\)/header.h:141)"));
    QVERIFY(escaped.blocks()[0].spans[0].fileReference.has_value());
    QCOMPARE(escaped.blocks()[0].spans[0].fileReference->path, QStringLiteral("D:/Apollo/Trial(old)/header.h"));
    const auto entity = MarkdownDocument::parse(QStringLiteral("[代码](D:/Apollo/a&amp;b.h:141)"));
    QVERIFY(entity.blocks()[0].spans[0].fileReference.has_value());
    QCOMPARE(entity.blocks()[0].spans[0].fileReference->path, QStringLiteral("D:/Apollo/a&b.h"));
    const auto fenced = MarkdownDocument::parse(QStringLiteral("```\n[代码](D:/Apollo/header.h:141)\n```"));
    QCOMPARE(fenced.blocks()[0].code, QStringLiteral("[代码](D:/Apollo/header.h:141)\n"));
}

void MarkdownDocumentTest::dropsUnsafeLinkTargets() {
    // 协议过滤在**解析阶段**做，不留给绘制层：将来多一个绘制端，那边一忘就漏了。
    // 文字要保留——把整段内容吞掉比留个不能点的链接糟糕得多。
    const MarkdownDocument document = MarkdownDocument::parse(
        QStringLiteral("[好](https://ok.com) [坏](javascript:alert(1)) [锚](#here)"));
    const QVector<MarkdownSpan>& spans = document.blocks()[0].spans;

    QString badText;
    QString badHref;
    for (const MarkdownSpan& span : spans) {
        if (span.text != QStringLiteral("坏")) continue;
        badText = span.text;
        badHref = span.href;
    }
    QCOMPARE(badText, QStringLiteral("坏"));  // 文字还在
    QVERIFY(badHref.isEmpty());               // 目标没了

    bool sawSafe = false;
    bool sawAnchor = false;
    for (const MarkdownSpan& span : spans) {
        if (span.href == QStringLiteral("https://ok.com")) sawSafe = true;
        if (span.href == QStringLiteral("#here")) sawAnchor = true;
    }
    QVERIFY(sawSafe);
    QVERIFY(sawAnchor);
}

void MarkdownDocumentTest::preservesChatSoftBreaks() {
    // 实际聊天分行必须保留，块结构/原文仍由解析器决定，不把全文预先替换成 HTML。
    const MarkdownDocument document =
        MarkdownDocument::parse(QStringLiteral("第一行\n第二行\n\n另一段"));
    QCOMPARE(document.blocks().size(), 2);
    QCOMPARE(textOf(document.blocks()[0].spans), QStringLiteral("第一行\n第二行"));
    const QString source = QStringLiteral("A1 **first**\nrecommendation one\nA2 `second`\nrecommendation two");
    const auto report = MarkdownDocument::parse(source);
    QCOMPARE(report.blocks().size(), 1);
    QCOMPARE(textOf(report.blocks().first().spans), QStringLiteral("A1 first\nrecommendation one\nA2 second\nrecommendation two"));
    QCOMPARE(report.source(), source);
    for (const auto& newline : {QStringLiteral("\n"), QStringLiteral("\r\n"), QStringLiteral("\r")}) {
        const auto mixed = MarkdownDocument::parse(QStringLiteral("first") + newline + QStringLiteral("second"));
        QCOMPARE(textOf(mixed.blocks().first().spans), QStringLiteral("first\nsecond"));
    }
}

void MarkdownDocumentTest::keepsSourceForCopying() {
    // IM 的右键菜单有「复制原始数据」，复制的是 Markdown 原文——
    // 渲染是有损的，标题、代码围栏、链接目标都还原不回来。
    const QString source = QStringLiteral("# 标题\n\n**粗**");
    const MarkdownDocument document = MarkdownDocument::parse(source);
    QCOMPARE(document.source(), source);
}

void MarkdownDocumentTest::plainTextIsOneLine() {
    // 会话列表的预览只有一行：不能带样式标记，也不能带换行——
    // 留着换行的话后面的内容会被截掉，看起来像消息只有半句。
    const MarkdownDocument document = MarkdownDocument::parse(
        QStringLiteral("# 标题\n\n正文 **粗体**\n\n- 一\n- 二\n\n```\n代码\n```"));
    const QString preview = document.plainText();
    QVERIFY(!preview.contains(QChar('\n')));
    QVERIFY(!preview.contains(QStringLiteral("**")));
    QVERIFY(!preview.contains(QChar('#')));
    QVERIFY(preview.contains(QStringLiteral("标题")));
    QVERIFY(preview.contains(QStringLiteral("粗体")));
}

void MarkdownDocumentTest::parsesTables() {
    const MarkdownDocument document = MarkdownDocument::parse(
        QStringLiteral("| 名字 | 值 |\n| --- | --- |\n| a | **1** |\n| b | 2 |"));
    QCOMPARE(document.blocks().size(), 1);
    const MarkdownBlock& block = document.blocks()[0];
    QCOMPARE(block.kind, MarkdownBlockKind::Table);
    QCOMPARE(block.rows.size(), 3);  // 表头 + 两行
    QCOMPARE(block.rows[0].size(), 2);
    QCOMPARE(textOf(block.rows[0][0]), QStringLiteral("名字"));
    QCOMPARE(textOf(block.rows[2][1]), QStringLiteral("2"));
    // 单元格里的行内样式要保住。
    QVERIFY(block.rows[1][1][0].styles.testFlag(MarkdownStyle::Bold));
}

void MarkdownDocumentTest::tablesAfterCaptionsAndNumberedReports() {
    const QString caption = QStringLiteral("统计如下：\r\n| 场景 | 值 |\r\n| :--- | ---: |\r\n| A | **1** |\r\n\r\n下文");
    auto doc = MarkdownDocument::parse(caption);
    QCOMPARE(doc.source(), caption);
    QCOMPARE(doc.blocks().size(), 3);
    QCOMPARE(doc.blocks()[1].kind, MarkdownBlockKind::Table);
    QCOMPARE(doc.blocks()[1].rows.size(), 2);
    QVERIFY(doc.blocks()[1].rows[1][1].first().styles.testFlag(MarkdownStyle::Bold));

    const QString report = QStringLiteral("格式：平台 | 版本 | 分类\n1. Mac | 7 | **低**\n2. Win | 8 | 中\n\n结束");
    doc = MarkdownDocument::parse(report);
    QCOMPARE(doc.source(), report);
    QCOMPARE(doc.blocks().size(), 2);
    const auto& table = doc.blocks().front();
    QCOMPARE(table.kind, MarkdownBlockKind::Table);
    QCOMPARE(table.rows.size(), 3);
    QCOMPARE(table.rows[0].size(), 4);
    QCOMPARE(textOf(table.rows[1][0]), QString("1"));
    QCOMPARE(textOf(table.rows[2][1]), QString("Win"));
    QVERIFY(table.rows[1][3].first().styles.testFlag(MarkdownStyle::Bold));
    QString longReport = QStringLiteral("格式：平台 | 标识 | 函数\n");
    for (int i = 1; i <= 245; ++i)
        longReport += QStringLiteral("%1. Win | %2 | %3\n").arg(i).arg(i).arg(QString(320, 'x'));
    const auto large = MarkdownDocument::parse(longReport);
    QCOMPARE(large.blocks().size(), 1);
    QCOMPARE(large.blocks().first().rows.size(), 246);
    QCOMPARE(textOf(large.blocks().first().rows.last().first()), QString("245"));
    for (const auto& source : {QStringLiteral("~~~\n") + caption + "\n" + report + "\n~~~",
                               QStringLiteral("普通列表\n1. a | b | c\n2. d | e | f"),
                               QStringLiteral("格式：a | b | c\n1. d | e | f\n2. 不完整"),
                               QStringLiteral("说明\n| a | b |\n|---|文字|\n| c | d |")}) {
        const auto literal = MarkdownDocument::parse(source);
        for (const auto& block : literal.blocks()) QVERIFY(block.kind != MarkdownBlockKind::Table);
    }
}

void MarkdownDocumentTest::nestsQuotesByDepth() {
    // 引用是**容器**：里面能装段落、列表、代码。所以它不是「一段带竖条的文字」，
    // 而是给里面的块打一个深度标记——和嵌套列表一样扁平存。
    const MarkdownDocument document = MarkdownDocument::parse(QStringLiteral(
        "正文\n\n> 引用第一段\n>\n> 引用第二段\n>\n> - 引用里的列表\n\n结尾"));
    const QVector<MarkdownBlock>& blocks = document.blocks();

    QCOMPARE(blocks.size(), 5);
    QCOMPARE(blocks[0].quoteDepth(), 0);
    QCOMPARE(textOf(blocks[0].spans), QStringLiteral("正文"));

    QCOMPARE(blocks[1].kind, MarkdownBlockKind::Paragraph);
    QCOMPARE(blocks[1].quoteDepth(), 1);
    QCOMPARE(textOf(blocks[1].spans), QStringLiteral("引用第一段"));
    QCOMPARE(blocks[2].quoteDepth(), 1);
    QCOMPARE(textOf(blocks[2].spans), QStringLiteral("引用第二段"));

    // 引用里的列表还是列表，不能被压成一段文字。
    QCOMPARE(blocks[3].kind, MarkdownBlockKind::List);
    QCOMPARE(blocks[3].quoteDepth(), 1);
    QCOMPARE(blocks[3].items.size(), 1);

    QCOMPARE(blocks[4].quoteDepth(), 0);
    QCOMPARE(textOf(blocks[4].spans), QStringLiteral("结尾"));
}

// 提示块和引用块相邻时保留各自语义，列表仍可嵌套，后续普通段落不得被吞并。
void MarkdownDocumentTest::recognizesCallouts() {
    // GFM 提示框。老的 HTML 渲染器认这个，换成自绘后不认就是退化。
    const MarkdownDocument tip =
        MarkdownDocument::parse(QStringLiteral("> [!TIP]\n> 记得先备份"));
    QCOMPARE(tip.blocks().size(), 1);
    QCOMPARE(tip.blocks()[0].callout, MarkdownCallout::Tip);
    // 标记本身不能显示出来。
    QCOMPARE(textOf(tip.blocks()[0].spans), QStringLiteral("记得先备份"));

    // 标记和正文写在**同一行**也算。GFM 要求标记独占一行，但老的 HTML 渲染器
    // 一直认这种写法（见 MainWindowLayoutTest 的 same-line-preview-callout），
    // 自绘这边不认就是退化。
    //
    // 这条我一开始写反了：照着 GFM 的严格规则断言「同一行不算」，没去看 IM
    // 那边已经有的用例。以线上行为为准。
    const MarkdownDocument sameLine =
        MarkdownDocument::parse(QStringLiteral("> [!TIP] 记得先备份"));
    QCOMPARE(sameLine.blocks().size(), 1);
    QCOMPARE(sameLine.blocks()[0].callout, MarkdownCallout::Tip);
    QCOMPARE(textOf(sameLine.blocks()[0].spans), QStringLiteral("记得先备份"));

    // 但标记后面必须**隔着空白**。`[!TIP]紧跟正文` 更像有人在写一段以方括号
    // 开头的普通话，照原样留着。
    const MarkdownDocument glued =
        MarkdownDocument::parse(QStringLiteral("> [!TIP]这句话里提到了它"));
    QCOMPARE(glued.blocks()[0].callout, MarkdownCallout::None);
    QVERIFY(textOf(glued.blocks()[0].spans).startsWith(QStringLiteral("[!TIP]")));

    // 不在段首的不算：一句话中间提到 [!TIP] 不该把整段变成提示框。
    const MarkdownDocument midSentence =
        MarkdownDocument::parse(QStringLiteral("> 文档里写的是 [!TIP] 这个写法"));
    QCOMPARE(midSentence.blocks()[0].callout, MarkdownCallout::None);
    QVERIFY(textOf(midSentence.blocks()[0].spans).contains(QStringLiteral("[!TIP]")));

    // 链接和行内代码里的是**字面量**，不是标记。
    const MarkdownDocument linked =
        MarkdownDocument::parse(QStringLiteral("> [[!TIP]](https://example.com) 正文"));
    QCOMPARE(linked.blocks()[0].callout, MarkdownCallout::None);
    QVERIFY(textOf(linked.blocks()[0].spans).startsWith(QStringLiteral("[!TIP]")));
    const MarkdownDocument coded = MarkdownDocument::parse(QStringLiteral("> `[!TIP]` 正文"));
    QCOMPARE(coded.blocks()[0].callout, MarkdownCallout::None);
    QVERIFY(textOf(coded.blocks()[0].spans).startsWith(QStringLiteral("[!TIP]")));

    // 不认识的标记不是提示框。
    const MarkdownDocument unknown =
        MarkdownDocument::parse(QStringLiteral("> [!NOPE]\n> 正文"));
    QCOMPARE(unknown.blocks()[0].callout, MarkdownCallout::None);

    // **相邻的两个引用是两个框。** 深度一样，但不是同一个引用——
    // 只按深度分组的话它们会被合成一个，后面那个的提示框类型直接丢掉。
    const MarkdownDocument twoBoxes = MarkdownDocument::parse(
        QStringLiteral("> [!TIP]\n> 第一个框\n\n> [!WARNING]\n> 第二个框"));
    QCOMPARE(twoBoxes.blocks().size(), 2);
    QCOMPARE(twoBoxes.blocks()[0].callout, MarkdownCallout::Tip);
    QCOMPARE(twoBoxes.blocks()[1].callout, MarkdownCallout::Warning);
    QCOMPARE(twoBoxes.blocks()[0].quoteDepth(), 1);
    QCOMPARE(twoBoxes.blocks()[1].quoteDepth(), 1);
    // 编号必须不同，绘制层就是靠它分框的。
    QVERIFY(twoBoxes.blocks()[0].quoteIds[0] != twoBoxes.blocks()[1].quoteIds[0]);

    // 普通引用没有提示框。
    const MarkdownDocument plain = MarkdownDocument::parse(QStringLiteral("> 就是个引用"));
    QCOMPARE(plain.blocks()[0].callout, MarkdownCallout::None);
    QCOMPARE(plain.blocks()[0].quoteDepth(), 1);
}

QTEST_MAIN(MarkdownDocumentTest)
#include "MarkdownDocumentTest.moc"

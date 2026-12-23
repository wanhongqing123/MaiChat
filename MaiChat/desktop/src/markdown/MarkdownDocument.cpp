// 文件作用：桌面端Markdown 内容解析与呈现；MarkdownDocument 负责Markdown 文档结构与块级内容组织，本文件给出其实现。
// 主要入口：parse、prefixForPreview、plainText。
// 直接依赖：md4c.h；实现与这些接口协作。
#include "markdown/MarkdownDocument.h"

#include <QByteArray>
#include <QRegularExpression>

#include "md4c.h"
#include "md4c-html.h"

// 用 md4c 的**回调 API**（md_parse），不是 md_html。
//
// md_html 直接吐 HTML，那是给 QTextDocument 用的老路线。这里要的是一棵能自己排版的树，
// 所以接 enter_block / leave_block / enter_span / leave_span / text 这五个回调，
// 自己攒结构。
//
// 方言和 HTML 路线保持一致；聊天中的实际换行在解析器层保留，否则同一段逐行建议
// 会在桌面挤成一段。代码块、列表、表格仍按 md4c 的结构解析，不修改原文。

namespace {

// md4c 的回调是 C 函数指针，状态只能靠 userdata 传。所有活都在这个结构里做。
struct Builder {
    QVector<MarkdownBlock> blocks;

    // md4c 将代码行缩进单独回调为空格，正文片段仍指向本次解析的 UTF-8 输入。
    // 只借用这些位置恢复复制用的 tab，不重新识别围栏、引用或缩进代码语法。
    const char* source = nullptr;
    qsizetype sourceSize = 0;
    QVector<qsizetype> tableCandidates;
    struct CodeCopyLine {
        QString text;
        int indent = 0;
        qsizetype bodyOffset = -1;
        qsizetype contentBytes = 0;
        bool contentStarted = false;
    };
    QVector<CodeCopyLine> codeCopyLines;
    CodeCopyLine codeCopyLine;

    void recordCodeText(const MD_CHAR* text, MD_SIZE size);
    void recordCodeNull();
    void finishCodeCopy();

    // 正在攒的块。leave_block 时才 push 进 blocks——
    // 因为要等它的所有 span 和 text 都到齐。
    MarkdownBlock current;
    bool inBlock = false;

    // 行内样式是**栈**：md4c 按 enter_span / leave_span 成对给，中间可以嵌套。
    // 用计数而不是布尔：`**粗体里的**粗体**` 这种会嵌两层，用布尔的话内层一退就全没了。
    int bold = 0;
    int italic = 0;
    int code = 0;
    int strike = 0;
    int listCodeBlockDepth = 0;
    struct LinkTarget {
        QString href;
        std::optional<MarkdownFileReference> fileReference;
    };
    QVector<LinkTarget> linkStack;

    // 列表状态。md4c 的列表是嵌套块，深度靠 enter/leave 配对数出来。
    int listDepth = -1;
    QVector<int> orderedCounters;  // 每层的下一个序号；0 表示这层是无序列表
    // **正在填的列表项要用栈，不能用单个槽。**
    //
    // 嵌套列表里子列表是长在父 LI **内部**的，md4c 的回调顺序是
    // enter LI(父) → 父的文字 → enter UL → enter LI(子) → … → leave LI(父)。
    // 用一个槽的话，内层 LI 一开始就把父项的文字盖掉了，
    // 最后 leave LI(父) 收的是最后一个子项——父项彻底丢失，深度也全错。
    //
    // 存的是 current.items 里的下标而不是对象：**进入时就先占位**，
    // 这样父项天然排在子项前面，不用事后再排序。
    QVector<int> itemStack;

    // 引用。**只记深度，不建块**：引用里能装段落、列表、代码，
    // 做成「一种块」就得递归，扁平打标记更好画。
    int quoteDepth = 0;
    // 每层引用的编号。给块打标记用，同一个引用里的块拿到同一个编号。
    QVector<int> quoteIdStack;
    int nextQuoteId = 0;
    // 每层引用是从 blocks 的哪一条开始的——退出这层时要回头给这些块盖上提示框类型。
    QVector<int> quoteStart;
    QVector<MarkdownCallout> quoteCallout;
    // 提示框标记先扣着不发：`[!TIP]` 必须**独占一行**才算标记，
    // 而 md4c 把它当普通文字给出来，得等下一个事件才知道后面是不是换行。
    MarkdownCallout pendingCallout = MarkdownCallout::None;
    QString pendingCalloutText;

    // 表格。
    bool inTable = false;
    bool inTableHeadRow = false;
    QVector<QVector<MarkdownSpan>> currentRow;
    QVector<MarkdownSpan> currentCell;
    bool inTableCell = false;

    MarkdownStyles currentStyles() const {
        MarkdownStyles styles = MarkdownStyle::Normal;
        if (bold > 0) styles |= MarkdownStyle::Bold;
        if (italic > 0) styles |= MarkdownStyle::Italic;
        if (code > 0) styles |= MarkdownStyle::Code;
        if (strike > 0) styles |= MarkdownStyle::Strike;
        if (!linkStack.isEmpty()) styles |= MarkdownStyle::Link;
        return styles;
    }

    // 文字往哪儿落，取决于当前在什么结构里。
    QVector<MarkdownSpan>* sink() {
        if (inTableCell) return &currentCell;
        if (!itemStack.isEmpty()) {
            const int index = itemStack.last();
            if (index < 0 || index >= current.items.size()) return nullptr;
            return &current.items[index].spans;
        }
        if (inBlock) return &current.spans;
        return nullptr;
    }

    bool inListItem() const {
        return !itemStack.isEmpty();
    }

    // 所有块都从这儿进 blocks，这样引用深度只需要盖一个地方。
    void emitBlock(MarkdownBlock block) {
        block.quoteIds = quoteIdStack;
        blocks.push_back(block);
    }

    // 标记后面又来了别的东西 —— 那它就不是标记，把原文补回去。
    void flushPendingCallout() {
        if (pendingCallout == MarkdownCallout::None) return;
        pendingCallout = MarkdownCallout::None;
        const QString literal = pendingCalloutText;
        pendingCalloutText.clear();
        addText(literal);
    }

    // 标记后面是换行 —— 成立，记在当前这层引用上。
    void commitPendingCallout() {
        if (pendingCallout == MarkdownCallout::None) return;
        if (!quoteCallout.isEmpty()) quoteCallout.last() = pendingCallout;
        pendingCallout = MarkdownCallout::None;
        pendingCalloutText.clear();
    }

    // 只在引用里、段落刚开头的位置认标记。别处出现的 `[!TIP]` 是普通文字。
    bool tryHoldCallout(const QString& piece);

    // 标记和正文在**同一段文字**里 —— `> [!TIP] 正文`。md4c 不会为了我们把它
    // 拆成两段，整行就是一个 MD_TEXT_NORMAL，所以得自己在开头找标记。
    bool tryStartCalloutInline(QString* piece);

    // 认不认「标记后面紧跟正文」这件事，两条路共用一个判据。
    bool calloutPositionAllowed() const;

    // 标记后面在**同一行**上还有字 —— `> [!TIP] 正文`。GFM 要求标记独占一行，
    // 但人就是会这么写，老的 HTML 渲染器也一直认这种形式，换成自绘不能退化。
    //
    // 判据是「后面那段字以空白开头」：`[!TIP] 正文` 认，`[!TIP]正文` 不认——
    // 后者更像是有人在写一段以方括号开头的普通话。
    bool tryFinishCalloutInline(QString* piece) {
        if (pendingCallout == MarkdownCallout::None) return false;
        if (piece->isEmpty() || !piece->at(0).isSpace()) return false;
        commitPendingCallout();
        int start = 0;
        while (start < piece->size() && piece->at(start).isSpace()) ++start;
        *piece = piece->mid(start);
        return true;
    }

    void addText(const QString& text) {
        QVector<MarkdownSpan>* target = sink();
        if (target == nullptr || text.isEmpty()) return;

        const MarkdownStyles styles = currentStyles();
        const QString href = linkStack.isEmpty() ? QString() : linkStack.last().href;
        const auto reference = linkStack.isEmpty() ? std::optional<MarkdownFileReference>()
                                                  : linkStack.last().fileReference;
        // 和前一个片段样式相同就直接接上去，不要每个字符一个片段——
        // 绘制层按片段建 QTextLayout 的格式区间，片段越碎排版越慢。
        if (!target->isEmpty() && target->last().styles == styles && target->last().href == href &&
            target->last().fileReference == reference) {
            target->last().text += text;
            return;
        }
        target->push_back(MarkdownSpan{text, styles, href, reference});
    }
};

// `[!NOTE]` 这些。名字和 GFM 一致，大小写不敏感。
MarkdownCallout calloutFor(const QString& marker) {
    static const struct {
        const char* name;
        MarkdownCallout kind;
    } table[] = {
        {"NOTE", MarkdownCallout::Note},
        {"TIP", MarkdownCallout::Tip},
        {"IMPORTANT", MarkdownCallout::Important},
        {"WARNING", MarkdownCallout::Warning},
        {"CAUTION", MarkdownCallout::Caution},
    };
    for (const auto& entry : table) {
        if (marker.compare(QLatin1String(entry.name), Qt::CaseInsensitive) == 0) return entry.kind;
    }
    return MarkdownCallout::None;
}

// 只在引用里、当前段落还一个字都没有的时候认。别处的 `[!TIP]` 是普通文字。
bool Builder::calloutPositionAllowed() const {
    if (pendingCallout != MarkdownCallout::None) return false;
    if (quoteDepth == 0 || quoteCallout.isEmpty()) return false;
    if (quoteCallout.last() != MarkdownCallout::None) return false;
    if (!inBlock || current.kind != MarkdownBlockKind::Paragraph) return false;
    if (!current.spans.isEmpty()) return false;
    // 链接里的、行内代码里的 `[!TIP]` 是**写给人看的字面量**，不是标记。
    // 没有这两条，`> [[!TIP]](url)` 和 `` > `[!TIP]` `` 会被当成提示框。
    if (!linkStack.isEmpty()) return false;
    if (currentStyles().testFlag(MarkdownStyle::Code)) return false;
    return true;
}

bool Builder::tryHoldCallout(const QString& piece) {
    if (!calloutPositionAllowed()) return false;
    if (!piece.startsWith(QLatin1String("[!")) || !piece.endsWith(QLatin1Char(']'))) return false;

    const MarkdownCallout kind = calloutFor(piece.mid(2, piece.size() - 3));
    if (kind == MarkdownCallout::None) return false;
    pendingCallout = kind;
    pendingCalloutText = piece;
    return true;
}

bool Builder::tryStartCalloutInline(QString* piece) {
    if (!calloutPositionAllowed()) return false;
    if (!piece->startsWith(QLatin1String("[!"))) return false;
    const int close = piece->indexOf(QLatin1Char(']'));
    if (close < 0) return false;
    // 标记后面必须**隔着空白**才算 —— `[!TIP] 正文` 认，`[!TIP]正文` 不认，
    // 后者更像有人在写一段以方括号开头的普通话。
    if (close + 1 >= piece->size() || !piece->at(close + 1).isSpace()) return false;

    const MarkdownCallout kind = calloutFor(piece->mid(2, close - 2));
    if (kind == MarkdownCallout::None) return false;
    quoteCallout.last() = kind;
    int start = close + 1;
    while (start < piece->size() && piece->at(start).isSpace()) ++start;
    *piece = piece->mid(start);
    return true;
}

QString fromMd(const MD_CHAR* text, MD_SIZE size) {
    return QString::fromUtf8(text, static_cast<int>(size));
}

namespace CodeCopy {

bool isLineBreak(char character) {
    return character == '\r' || character == '\n';
}

qsizetype lineStart(const char* source, qsizetype offset) {
    while (offset > 0 && !isLineBreak(source[offset - 1])) --offset;
    return offset;
}

qsizetype lineEnd(const char* source, qsizetype size, qsizetype offset) {
    while (offset < size && !isLineBreak(source[offset])) ++offset;
    return offset;
}

QString indentation(const char* source, qsizetype start, qsizetype body, int indent) {
    qsizetype whitespace = body;
    while (whitespace > start && (source[whitespace - 1] == ' ' || source[whitespace - 1] == '\t')) --whitespace;

    // tab stop 按原始行的列号计算，引用标记前的列也会影响 tab 的宽度。
    qsizetype column = 0;
    for (qsizetype index = start; index < whitespace; ++index)
        column = source[index] == '\t' ? (column + 4) & ~qsizetype(3) : column + 1;
    const qsizetype firstColumn = column;
    for (qsizetype index = whitespace; index < body; ++index)
        column = source[index] == '\t' ? (column + 4) & ~qsizetype(3) : column + 1;
    const qsizetype cut = column - indent;
    if (cut < firstColumn) return QString(indent, QLatin1Char(' '));

    QString result;
    column = firstColumn;
    for (qsizetype index = whitespace; index < body; ++index) {
        const qsizetype next = source[index] == '\t' ? (column + 4) & ~qsizetype(3) : column + 1;
        if (column >= cut)
            result += QLatin1Char(source[index]);
        else if (next > cut)
            result += QString(next - cut, QLatin1Char(' '));
        column = next;
    }
    return result;
}

}  // namespace CodeCopy

void Builder::recordCodeText(const MD_CHAR* text, MD_SIZE size) {
    const quintptr address = reinterpret_cast<quintptr>(text);
    const quintptr begin = reinterpret_cast<quintptr>(source);
    const bool fromSource =
        address >= begin && address - begin <= quintptr(sourceSize) && size <= quintptr(sourceSize) - (address - begin);
    if (fromSource) {
        // NUL 替代回调没有源指针；后续正文的位置仍能锚定该行的最初正文位置。
        if (codeCopyLine.bodyOffset < 0)
            codeCopyLine.bodyOffset = qsizetype(address - begin) - codeCopyLine.contentBytes;
        codeCopyLine.contentBytes += size;
        codeCopyLine.contentStarted = true;
        codeCopyLine.text += fromMd(text, size);
    } else if (size == 1 && text[0] == '\n') {
        codeCopyLines.push_back(std::move(codeCopyLine));
        codeCopyLine = CodeCopyLine{};
    } else if (!codeCopyLine.contentStarted) {
        codeCopyLine.indent += size;
    }
}

void Builder::recordCodeNull() {
    codeCopyLine.text += QChar(0xfffd);
    ++codeCopyLine.contentBytes;
    codeCopyLine.contentStarted = true;
}

void Builder::finishCodeCopy() {
    current.copyCode = QStringLiteral("");
    QVector<qsizetype> starts(codeCopyLines.size(), -1);
    for (qsizetype index = 0; index < codeCopyLines.size(); ++index) {
        if (codeCopyLines[index].bodyOffset < 0) continue;
        starts[index] = CodeCopy::lineStart(source, codeCopyLines[index].bodyOffset);
        // md4c 的代码行按源顺序连续发出；由正文锚点定位空白行，无需解析容器标记。
        for (qsizetype previous = index; previous > 0 && starts[previous] > 0; --previous) {
            qsizetype end = starts[previous];
            if (source[end - 1] == '\n') --end;
            if (end > 0 && source[end - 1] == '\r') --end;
            starts[previous - 1] = CodeCopy::lineStart(source, end);
        }
        for (qsizetype next = index + 1; next < starts.size(); ++next) {
            qsizetype end = CodeCopy::lineEnd(source, sourceSize, starts[next - 1]);
            if (end >= sourceSize) break;
            if (source[end++] == '\r' && end < sourceSize && source[end] == '\n') ++end;
            starts[next] = end;
        }
        break;
    }
    for (qsizetype index = 0; index < codeCopyLines.size(); ++index) {
        const auto& line = codeCopyLines[index];
        QString indent(line.indent, QLatin1Char(' '));
        if (starts[index] >= 0) {
            const qsizetype body = line.bodyOffset >= 0
                                       ? line.bodyOffset
                                       : CodeCopy::lineEnd(source, sourceSize, starts[index]) - line.contentBytes;
            if (body >= starts[index]) indent = CodeCopy::indentation(source, starts[index], body, line.indent);
        }
        current.copyCode += indent + line.text + QLatin1Char('\n');
    }
    if (current.copyCode == current.code) current.copyCode = QString();
    codeCopyLines.clear();
}

QString attributeText(const MD_ATTRIBUTE& attribute) {
    return attribute.text == nullptr ? QString() : fromMd(attribute.text, attribute.size);
}

// md4c 不管链接协议。除 http/https/mailto/锚点外一律丢掉目标（文字保留），
// 和老渲染器的策略一致。
//
// **在解析阶段做**，不是在绘制阶段：绘制层只该管怎么画，不该承担安全判断——
// 将来多一个绘制端（比如导出 HTML），那边一忘就漏了。
QString sanitizeHref(const QString& href) {
    static const QRegularExpression safe(QStringLiteral("^(https?:|mailto:|#)"),
                                         QRegularExpression::CaseInsensitiveOption);
    return safe.match(href).hasMatch() ? href : QString();
}

// 只分类 md4c 已确认的链接目标，不重新解释 Markdown，也不访问文件系统。
// 驱动器绝对路径和本地 POSIX 绝对路径与网络协议分开；UNC/设备路径不在此入口内。
std::optional<MarkdownFileReference> localFileReference(const MD_ATTRIBUTE& attribute) {
    QByteArray bytes;
    for (int index = 0; attribute.size && attribute.substr_offsets[index] < attribute.size; ++index) {
        const auto offset = attribute.substr_offsets[index];
        const auto size = attribute.substr_offsets[index + 1] - offset;
        if (attribute.substr_types[index] == MD_TEXT_ENTITY) {
            md_entity_utf8(attribute.text + offset, size,
                           [](const MD_CHAR* text, MD_SIZE count, void* output) {
                               static_cast<QByteArray*>(output)->append(text, count);
                           }, &bytes);
        } else if (attribute.substr_types[index] == MD_TEXT_NULLCHAR) {
            return std::nullopt;
        } else {
            bytes.append(attribute.text + offset, size);
        }
    }
    const QString target = QString::fromUtf8(bytes);
    for (const QChar character : target)
        if (character.isNull() || character.category() == QChar::Other_Control) return std::nullopt;
    const bool drive = target.size() > 3 && target[0].isLetter() && target[0].unicode() < 128 &&
                       target[1] == QLatin1Char(':') &&
                       (target[2] == QLatin1Char('/') || target[2] == QLatin1Char('\\'));
    const bool posix = target.startsWith(QLatin1Char('/')) && !target.startsWith(QLatin1String("//"));
    if (!drive && !posix) return std::nullopt;
    MarkdownFileReference result{target, target, 0, 0};
    static const QRegularExpression location(QStringLiteral(":([0-9]+)(?::([0-9]+))?$"));
    const auto suffix = location.match(target);
    if (suffix.hasMatch()) {
        bool lineValid = false, columnValid = true;
        result.line = suffix.captured(1).toInt(&lineValid);
        if (!suffix.captured(2).isEmpty()) result.column = suffix.captured(2).toInt(&columnValid);
        if (!lineValid || !columnValid || result.line <= 0 ||
            (!suffix.captured(2).isEmpty() && result.column <= 0)) return std::nullopt;
        result.path = target.left(suffix.capturedStart());
    }
    // Windows only permits its drive colon here: reject ADS and ambiguous location suffixes.
    if (drive && (result.path.size() <= 3 || result.path.mid(2).contains(QLatin1Char(':')))) return std::nullopt;
    return result;
}

// 作用：在 Markdown 解析器进入块节点时创建对应文档结构。
// 先校验外部输入，再更新本地状态；失败路径不能覆盖已有有效结果。
int enterBlock(MD_BLOCKTYPE type, void* detail, void* userdata) {
    auto* builder = static_cast<Builder*>(userdata);
    switch (type) {
        case MD_BLOCK_DOC:
            break;

        case MD_BLOCK_P:
            // 列表项和表格单元格里也会有 P。那种情况不另起块，文字直接落进外层。
            if (builder->inListItem() || builder->inTableCell) break;
            builder->current = MarkdownBlock{};
            builder->current.kind = MarkdownBlockKind::Paragraph;
            builder->inBlock = true;
            break;

        case MD_BLOCK_H: {
            if (builder->inListItem()) break;
            builder->current = MarkdownBlock{};
            builder->current.kind = MarkdownBlockKind::Heading;
            builder->current.headingLevel = static_cast<MD_BLOCK_H_DETAIL*>(detail)->level;
            builder->inBlock = true;
            break;
        }

        case MD_BLOCK_CODE: {
            if (builder->inListItem()) {
                ++builder->listCodeBlockDepth;
                ++builder->code;
                break;
            }
            builder->current = MarkdownBlock{};
            builder->current.kind = MarkdownBlockKind::Code;
            builder->codeCopyLines.clear();
            builder->codeCopyLine = Builder::CodeCopyLine{};
            auto* codeDetail = static_cast<MD_BLOCK_CODE_DETAIL*>(detail);
            builder->current.language = attributeText(codeDetail->lang);
            builder->inBlock = true;
            break;
        }

        case MD_BLOCK_QUOTE:
            ++builder->quoteDepth;
            builder->quoteIdStack.push_back(builder->nextQuoteId++);
            builder->quoteStart.push_back(builder->blocks.size());
            builder->quoteCallout.push_back(MarkdownCallout::None);
            break;

        case MD_BLOCK_HR: {
            MarkdownBlock divider;
            divider.kind = MarkdownBlockKind::Divider;
            builder->emitBlock(divider);
            break;
        }

        case MD_BLOCK_UL:
        case MD_BLOCK_OL: {
            // 最外层的列表才新建块；嵌套的并进同一个块，靠 depth 区分。
            if (builder->listDepth < 0) {
                builder->current = MarkdownBlock{};
                builder->current.kind = MarkdownBlockKind::List;
                builder->inBlock = true;
            }
            ++builder->listDepth;
            const int start =
                type == MD_BLOCK_OL ? static_cast<int>(static_cast<MD_BLOCK_OL_DETAIL*>(detail)->start)
                                    : 0;
            builder->orderedCounters.push_back(start);
            break;
        }

        case MD_BLOCK_LI: {
            auto* itemDetail = static_cast<MD_BLOCK_LI_DETAIL*>(detail);
            MarkdownListItem item;
            item.depth = builder->listDepth;
            item.hasCheckbox = itemDetail->is_task != 0;
            item.checked = itemDetail->is_task != 0 &&
                           (itemDetail->task_mark == 'x' || itemDetail->task_mark == 'X');
            if (!builder->orderedCounters.isEmpty() && builder->orderedCounters.last() > 0) {
                item.number = builder->orderedCounters.last();
                ++builder->orderedCounters.last();
            }
            builder->current.items.push_back(item);
            builder->itemStack.push_back(builder->current.items.size() - 1);
            break;
        }

        case MD_BLOCK_TABLE:
            builder->current = MarkdownBlock{};
            builder->current.kind = MarkdownBlockKind::Table;
            builder->inBlock = true;
            builder->inTable = true;
            break;

        case MD_BLOCK_THEAD:
            builder->inTableHeadRow = true;
            break;

        case MD_BLOCK_TR:
            builder->currentRow.clear();
            break;

        case MD_BLOCK_TH:
        case MD_BLOCK_TD:
            builder->currentCell.clear();
            builder->inTableCell = true;
            break;

        default:
            break;
    }
    return 0;
}

// 作用：在 Markdown 解析器结束块节点时封闭对应文档结构。
int leaveBlock(MD_BLOCKTYPE type, void* /*detail*/, void* userdata) {
    auto* builder = static_cast<Builder*>(userdata);
    switch (type) {
        case MD_BLOCK_P:
            if (builder->inListItem() || builder->inTableCell) break;
            // 空段落不进树。md4c 在松散列表和某些嵌套结构里会给出空的 P，
            // 留着会在界面上变成一段莫名其妙的空行。
            builder->flushPendingCallout();
            if (!builder->current.spans.isEmpty()) builder->emitBlock(builder->current);
            builder->inBlock = false;
            break;

        case MD_BLOCK_H:
            if (builder->inListItem()) break;
            builder->emitBlock(builder->current);
            builder->inBlock = false;
            break;

        case MD_BLOCK_CODE:
            if (builder->listCodeBlockDepth > 0) {
                --builder->listCodeBlockDepth;
                if (builder->code > 0) --builder->code;
                break;
            }
            builder->finishCodeCopy();
            builder->emitBlock(builder->current);
            builder->inBlock = false;
            break;

        case MD_BLOCK_QUOTE: {
            // 走到这儿标记还扣着，说明这段引用只有 `> [!TIP]` 一行、后面什么都没有。
            // 老渲染器也认这种写法。
            builder->commitPendingCallout();
            const int start = builder->quoteStart.isEmpty() ? 0 : builder->quoteStart.takeLast();
            const MarkdownCallout callout = builder->quoteCallout.isEmpty()
                                                ? MarkdownCallout::None
                                                : builder->quoteCallout.takeLast();
            // 内层引用的类型优先：已经盖过的不再覆盖。
            if (callout != MarkdownCallout::None) {
                for (int index = start; index < builder->blocks.size(); ++index) {
                    if (builder->blocks[index].callout == MarkdownCallout::None) {
                        builder->blocks[index].callout = callout;
                    }
                }
            }
            --builder->quoteDepth;
            if (!builder->quoteIdStack.isEmpty()) builder->quoteIdStack.pop_back();
            break;
        }

        case MD_BLOCK_UL:
        case MD_BLOCK_OL:
            --builder->listDepth;
            if (!builder->orderedCounters.isEmpty()) builder->orderedCounters.pop_back();
            // 退到最外层才收口。
            if (builder->listDepth < 0) {
                // 只有嵌套列表、自己一个字都没有的占位项要去掉——
                // 那种项在界面上是一个孤零零的空项目符号。
                QVector<MarkdownListItem> kept;
                for (const MarkdownListItem& item : builder->current.items) {
                    if (!item.spans.isEmpty()) kept.push_back(item);
                }
                builder->current.items = kept;
                if (!builder->current.items.isEmpty()) builder->emitBlock(builder->current);
                builder->inBlock = false;
            }
            break;

        case MD_BLOCK_LI:
            if (!builder->itemStack.isEmpty()) builder->itemStack.pop_back();
            break;

        case MD_BLOCK_TABLE:
            builder->inTable = false;
            builder->emitBlock(builder->current);
            builder->inBlock = false;
            break;

        case MD_BLOCK_THEAD:
            builder->inTableHeadRow = false;
            break;

        case MD_BLOCK_TR:
            builder->current.rows.push_back(builder->currentRow);
            break;

        case MD_BLOCK_TH:
        case MD_BLOCK_TD:
            builder->currentRow.push_back(builder->currentCell);
            builder->inTableCell = false;
            break;

        default:
            break;
    }
    return 0;
}

int enterSpan(MD_SPANTYPE type, void* detail, void* userdata) {
    auto* builder = static_cast<Builder*>(userdata);
    switch (type) {
        case MD_SPAN_STRONG: ++builder->bold; break;
        case MD_SPAN_EM: ++builder->italic; break;
        case MD_SPAN_CODE: ++builder->code; break;
        case MD_SPAN_DEL: ++builder->strike; break;
        case MD_SPAN_A: {
            const auto& attribute = static_cast<MD_SPAN_A_DETAIL*>(detail)->href;
            builder->linkStack.push_back({sanitizeHref(attributeText(attribute)), localFileReference(attribute)});
            break;
        }
        default:
            // 图片、LaTeX、wikilink 现在不支持：**不静默吞掉**，
            // 里面的文字照常落下去，用户至少能看见内容。
            break;
    }
    return 0;
}

int leaveSpan(MD_SPANTYPE type, void* /*detail*/, void* userdata) {
    auto* builder = static_cast<Builder*>(userdata);
    switch (type) {
        case MD_SPAN_STRONG: --builder->bold; break;
        case MD_SPAN_EM: --builder->italic; break;
        case MD_SPAN_CODE: --builder->code; break;
        case MD_SPAN_DEL: --builder->strike; break;
        case MD_SPAN_A:
            if (!builder->linkStack.isEmpty()) {
                if (builder->linkStack.last().fileReference)
                    builder->addText(QStringLiteral(" [文件] ") + builder->linkStack.last().fileReference->reference);
                builder->linkStack.pop_back();
            }
            break;
        default:
            break;
    }
    return 0;
}

// 只修复 md4c 已判为普通段落的行。保留原始消息，代码块、行内代码和
// 已识别的表格均不参加转换。补齐结构后仍由同一 md4c 解析单元格和样式。
QByteArray tablePresentation(const QByteArray& input, const QVector<qsizetype>& starts) {
    QByteArray result;
    qsizetype copied = 0;
    auto line = [&](qsizetype& pos) {
        const auto end = input.indexOf('\n', pos);
        const auto start = pos;
        pos = end < 0 ? input.size() : end + 1;
        return QByteArrayView(input).sliced(start, pos - start).trimmed();
    };
    for (auto start : starts) {
        if (start < copied) continue;
        auto pos = start;
        const auto header = line(pos);
        if (header.startsWith('|')) {
            // 紧接说明文字的管道表头会被视为多行段落，缺少独立的表格块。
            if (!start || !header.endsWith('|') || header.count('|') < 3) continue;
            auto divider = line(pos);
            if (!divider.startsWith('|') || !divider.endsWith('|') || divider.count('|') != header.count('|'))
                continue;
            static const QRegularExpression rule(QStringLiteral(R"(^\|(?:[ \t]*:?-+:?[ \t]*\|)+$)"));
            if (!rule.match(QString::fromLatin1(divider)).hasMatch()) continue;
            result.append(input.constData() + copied, start - copied).append('\n');
            copied = start;
            continue;
        }

        // 仅接受显式的“格式”表头和至少两行连续编号、列数一致的清单。
        // 普通枚举、列数不一致或分隔符有歧义时保持原来的列表。
        const auto prefix = header.startsWith("格式：") ? QByteArrayView("格式：") : QByteArrayView("格式:");
        if (!header.startsWith(prefix)) continue;
        const auto fields = header.sliced(prefix.size()).trimmed();
        const auto columns = fields.count('|') + 1;
        if (columns < 3 || columns > 32 || fields.count(" | ") != columns - 1) continue;
        QByteArray table = "\n| 序号 | ";
        table.append(fields).append(" |\n|").append(QByteArray(" --- |").repeated(columns + 1)).append('\n');
        int count = 0;
        while (pos < input.size()) {
            const auto row = line(pos);
            if (row.isEmpty()) break;
            const auto number = QByteArray::number(++count);
            if (!row.startsWith(number + ". ") || row.count('|') != columns - 1 ||
                row.count(" | ") != columns - 1) {
                count = 0;
                break;
            }
            table.append("| ").append(number).append(" | ").append(row.sliced(number.size() + 2)).append(" |\n");
        }
        if (count < 2) continue;
        result.append(input.constData() + copied, start - copied).append(table).append('\n');
        copied = pos;
    }
    if (copied) result.append(input.constData() + copied, input.size() - copied);
    return result;
}

// 作用：把 Markdown 文本节点和样式写入当前块。
int onText(MD_TEXTTYPE type, const MD_CHAR* text, MD_SIZE size, void* userdata) {
    auto* builder = static_cast<Builder*>(userdata);
    if (type == MD_TEXT_NORMAL && size && builder->inBlock &&
        builder->current.kind == MarkdownBlockKind::Paragraph && !builder->inListItem() &&
        !builder->inTableCell && (*text == '|' || QByteArrayView(text, size).startsWith("格式"))) {
        const auto offset = quintptr(text) - quintptr(builder->source);
        if (offset < quintptr(builder->sourceSize) && (!offset || builder->source[offset - 1] == '\n'))
            builder->tableCandidates.append(qsizetype(offset));
    }
    switch (type) {
        case MD_TEXT_CODE:
            // 渲染保留 md4c 的规范化缩进；复制另外恢复源行中未被语法消费的 tab。
            if (builder->inBlock && builder->current.kind == MarkdownBlockKind::Code) {
                // 当前内置 md4c 在 NULLCHAR 回调后还会把已替换的 NUL 放在
                // 后续 CODE 片段开头；跳过该重复字节，保留前面唯一的替代字符。
                while (size > 0 && text[0] == '\0') {
                    ++text;
                    --size;
                }
                builder->current.code += fromMd(text, size);
                builder->recordCodeText(text, size);
                break;
            }
            if (builder->listCodeBlockDepth > 0) {
                builder->addText(fromMd(text, size));
                break;
            }
            {
                QString piece = fromMd(text, size);
                if (!builder->tryFinishCalloutInline(&piece)) {
                    builder->flushPendingCallout();
                    builder->tryStartCalloutInline(&piece);
                }
                builder->addText(piece);
            }
            break;

        case MD_TEXT_BR:
            if (builder->pendingCallout != MarkdownCallout::None) {
                builder->commitPendingCallout();
                break;
            }
            builder->addText(QStringLiteral("\n"));
            break;

        case MD_TEXT_SOFTBR:
            // 标记独占一行时，这个换行连同标记一起吞掉，不然正文会以一个空格开头。
            if (builder->pendingCallout != MarkdownCallout::None) {
                builder->commitPendingCallout();
                break;
            }
            // 与硬换行保持同一聊天显示语义；正常配置会由 md4c 直接发 MD_TEXT_BR。
            builder->addText(QStringLiteral("\n"));
            break;

        case MD_TEXT_NULLCHAR:
            if (builder->inBlock && builder->current.kind == MarkdownBlockKind::Code) {
                builder->current.code += QChar(0xfffd);
                builder->recordCodeNull();
                break;
            }
            builder->flushPendingCallout();
            builder->addText(QStringLiteral("�"));
            break;

        case MD_TEXT_HTML:
            // 只消费解析器确认的 HTML 换行节点；代码、实体和转义尖括号不会进入此分支。
            // 其余标签继续按文字显示，不能为了表格换行启用任意 HTML 渲染。
            builder->flushPendingCallout();
            {
                static const QRegularExpression lineBreak(QStringLiteral("\\A<br[ \\t]*/?>\\z"),
                                                          QRegularExpression::CaseInsensitiveOption);
                const QString html = fromMd(text, size);
                builder->addText(lineBreak.match(html).hasMatch() ? QStringLiteral("\n") : html);
            }
            break;

        default: {
            QString piece = fromMd(text, size);
            if (builder->tryHoldCallout(piece)) break;
            if (!builder->tryFinishCalloutInline(&piece)) {
                builder->flushPendingCallout();
                builder->tryStartCalloutInline(&piece);
            }
            builder->addText(piece);
            break;
        }
    }
    return 0;
}

}  // namespace

MarkdownDocument MarkdownDocument::parse(const QString& markdown) {
    MarkdownDocument document;
    document.mSource = markdown;
    if (markdown.isEmpty()) return document;

    Builder builder;
    MD_PARSER parser{};
    parser.abi_version = 0;
    // 中文标签的标点后可直接跟正文；原文、转义和代码仍由同一解析器保留。
    parser.flags = MD_DIALECT_GITHUB | MD_FLAG_NOHTMLBLOCKS | MD_FLAG_HARD_SOFT_BREAKS | MD_FLAG_CJK_STRONG_CLOSERS;
    parser.enter_block = enterBlock;
    parser.leave_block = leaveBlock;
    parser.enter_span = enterSpan;
    parser.leave_span = leaveSpan;
    parser.text = onText;

    const QByteArray utf8 = markdown.toUtf8();
    builder.source = utf8.constData();
    builder.sourceSize = utf8.size();
    md_parse(utf8.constData(), static_cast<MD_SIZE>(utf8.size()), &parser, &builder);

    if (!builder.tableCandidates.isEmpty()) {
        const auto presentation = tablePresentation(utf8, builder.tableCandidates);
        if (!presentation.isEmpty()) {
            builder = Builder{};
            builder.source = presentation.constData();
            builder.sourceSize = presentation.size();
            md_parse(presentation.constData(), static_cast<MD_SIZE>(presentation.size()), &parser, &builder);
        }
    }
    document.mBlocks = builder.blocks;
    return document;
}

MarkdownDocument MarkdownDocument::prefixForPreview(int maxBlocks, int maxCharacters) const {
    MarkdownDocument prefix;
    prefix.mSource = mSource;
    if (maxBlocks <= 0 || maxCharacters <= 0) return prefix;

    int remaining = maxCharacters;
    int nodes = 512;
    const auto takeText = [&remaining](const QString& text) {
        const int count = qMin(remaining, static_cast<int>(text.size()));
        QString clipped = text.left(count);
        // 不把 UTF-16 代理对截成半个字形；用完预算后停止，而不是跳过剩余文本。
        if (!clipped.isEmpty() && clipped.back().isHighSurrogate()) clipped.chop(1);
        remaining -= qMax(1, static_cast<int>(clipped.size()));
        if (clipped.size() < text.size()) remaining = 0;
        return clipped;
    };
    const auto takeSpans = [&remaining, &nodes, &takeText](const QVector<MarkdownSpan>& spans) {
        QVector<MarkdownSpan> clipped;
        for (const auto& span : spans) {
            if (remaining <= 0 || nodes <= 0) break;
            --nodes;
            MarkdownSpan copy = span;
            copy.text = takeText(span.text);
            clipped.push_back(std::move(copy));
        }
        return clipped;
    };
    for (const auto& original : mBlocks) {
        if (remaining <= 0 || nodes <= 0 || prefix.mBlocks.size() >= maxBlocks) break;
        --nodes;
        MarkdownBlock block = original;
        switch (original.kind) {
            case MarkdownBlockKind::Code:
                block.code = takeText(original.code);
                // 截短预览不能携带原块完整的复制文本，未截短的块继续共用原文替代。
                if (block.code.size() < original.code.size()) block.copyCode = QString();
                break;
            case MarkdownBlockKind::List:
                block.items.clear();
                for (const auto& item : original.items) {
                    if (remaining <= 0 || nodes <= 0) break;
                    --nodes;
                    --remaining;
                    MarkdownListItem copy = item;
                    copy.spans = takeSpans(item.spans);
                    block.items.push_back(std::move(copy));
                }
                break;
            case MarkdownBlockKind::Table:
                block.rows.clear();
                for (const auto& row : original.rows) {
                    if (remaining <= 0 || nodes <= 0) break;
                    --nodes;
                    --remaining;
                    QVector<QVector<MarkdownSpan>> clipped;
                    for (const auto& cell : row) {
                        if (remaining <= 0 || nodes <= 0) break;
                        --nodes;
                        --remaining;
                        clipped.push_back(takeSpans(cell));
                    }
                    if (!clipped.isEmpty()) block.rows.push_back(std::move(clipped));
                }
                break;
            case MarkdownBlockKind::Divider:
                --remaining;
                break;
            default:
                block.spans = takeSpans(original.spans);
                break;
        }
        prefix.mBlocks.push_back(std::move(block));
    }
    return prefix;
}

QString markdownCalloutTitle(MarkdownCallout callout) {
    switch (callout) {
        case MarkdownCallout::Note:
            return QStringLiteral("提示");
        case MarkdownCallout::Tip:
            return QStringLiteral("建议");
        case MarkdownCallout::Important:
            return QStringLiteral("重要");
        case MarkdownCallout::Warning:
            return QStringLiteral("注意");
        case MarkdownCallout::Caution:
            return QStringLiteral("警告");
        case MarkdownCallout::None:
            break;
    }
    return QString();
}

// 作用：按文档顺序提取可复制的纯文本内容。
QString MarkdownDocument::plainText() const {
    QStringList pieces;
    // 提示框的标题只在一组的**头一个块**前面加一次。同一个提示框里有三段的话，
    // 「建议：」出现三遍会把这一行本来就不多的位置占满。
    //
    // 标题不单独成段，而是粘在后面第一段的前头：段与段之间是拿空格拼的，
    // 单独成段会出来「建议： 正文」，冒号后面多一个空格。
    MarkdownCallout openCallout = MarkdownCallout::None;
    QVector<int> openQuote;
    QString pendingTitle;
    const auto push = [&pieces, &pendingTitle](const QString& piece) {
        pieces.push_back(pendingTitle + piece);
        pendingTitle.clear();
    };
    for (const MarkdownBlock& block : mBlocks) {
        if (block.callout != openCallout || block.quoteIds != openQuote) {
            openCallout = block.callout;
            openQuote = block.quoteIds;
            const QString title = markdownCalloutTitle(block.callout);
            pendingTitle = title.isEmpty() ? QString() : title + QStringLiteral("：");
        }
        switch (block.kind) {
            case MarkdownBlockKind::Code:
                push(block.code.trimmed());
                break;
            case MarkdownBlockKind::Divider:
                break;
            case MarkdownBlockKind::List:
                for (const MarkdownListItem& item : block.items) {
                    QString line;
                    // 任务列表在预览行里也要能看出勾没勾上——只剩文字的话，
                    // 「完成 待办」读起来像两件都没做。
                    if (item.hasCheckbox) {
                        line += item.checked ? QStringLiteral("☑ ") : QStringLiteral("☐ ");
                    }
                    for (const MarkdownSpan& span : item.spans) line += span.text;
                    if (!line.trimmed().isEmpty()) push(line);
                }
                break;
            case MarkdownBlockKind::Table:
                for (const QVector<QVector<MarkdownSpan>>& row : block.rows) {
                    QStringList cells;
                    for (const QVector<MarkdownSpan>& cell : row) {
                        QString text;
                        for (const MarkdownSpan& span : cell) text += span.text;
                        cells.push_back(text);
                    }
                    push(cells.join(QStringLiteral(" ")));
                }
                break;
            default: {
                QString line;
                for (const MarkdownSpan& span : block.spans) line += span.text;
                if (!line.isEmpty()) push(line);
                break;
            }
        }
    }
    // 预览只有一行，换行一律折成空格——留着换行的话 QLabel 会把后面的内容截掉，
    // 看起来像消息只有半句。
    return pieces.join(QStringLiteral(" ")).simplified();
}

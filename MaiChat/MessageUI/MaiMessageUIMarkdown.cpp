// 文件作用：按 MaiMarkdown 的 md4c 事件把消息原文排成 SkParagraph 段落。
// 不重写 Markdown 语法，只把块和行内语义映射到 SkParagraph 样式。
#include "MaiMessageUIText.h"

#include "MaiMarkdown.h"
#include "include/core/SkColor.h"
#include "include/core/SkPaint.h"
#include "modules/skparagraph/include/ParagraphBuilder.h"
#include "modules/skparagraph/include/ParagraphStyle.h"
#include "modules/skparagraph/include/TextStyle.h"

#include <algorithm>
#include <cstdio>
#include <string>
#include <vector>

namespace maichat::messageui {
namespace {

using skia::textlayout::FontCollection;
using skia::textlayout::Paragraph;
using skia::textlayout::ParagraphBuilder;
using skia::textlayout::ParagraphStyle;
using skia::textlayout::TextDecoration;
using skia::textlayout::TextStyle;

SkColor ToSkColor(uint32_t argb) {
    return SkColorSetARGB((argb >> 24) & 0xFF, (argb >> 16) & 0xFF, (argb >> 8) & 0xFF, argb & 0xFF);
}

float HeadingSize(int level) {
    switch (level) {
        case 1: return 22;
        case 2: return 20;
        default: return 18;
    }
}

struct MarkdownLayout {
    const ListStyle& style;
    sk_sp<FontCollection> fonts;
    sk_sp<SkUnicode> unicode;
    std::unique_ptr<ParagraphBuilder> builder;

    struct Frame {
        int block = MaiMarkdownOther;
        int headingLevel = 0;
        bool ordered = false;
        int orderedIndex = 0;
        bool quote = false;
        bool codeBlock = false;
        bool tableHeader = false;
        bool cell = false;
        bool tableRowFirstCell = false;
    };
    std::vector<Frame> frames;
    bool hasContent = false;
    bool pendingNewline = false;
    bool pendingPrefix = false;
    bool pendingCellSeparator = false;

    explicit MarkdownLayout(const ListStyle& s, sk_sp<FontCollection> f, sk_sp<SkUnicode> u)
        : style(s), fonts(std::move(f)), unicode(std::move(u)) {}

    Frame* current() { return frames.empty() ? nullptr : &frames.back(); }
    bool InCodeBlock() const {
        for (auto it = frames.rbegin(); it != frames.rend(); ++it) {
            if (it->codeBlock) return true;
        }
        return false;
    }
    bool InQuote() const {
        for (auto it = frames.rbegin(); it != frames.rend(); ++it) {
            if (it->quote) return true;
        }
        return false;
    }
    bool InTableHeader() const {
        for (auto it = frames.rbegin(); it != frames.rend(); ++it) {
            if (it->tableHeader) return true;
        }
        return false;
    }
    int HeadingLevel() const {
        for (auto it = frames.rbegin(); it != frames.rend(); ++it) {
            if (it->headingLevel > 0) return it->headingLevel;
        }
        return 0;
    }

    void Append(const std::string& text, const TextStyle& textStyle) {
        if (text.empty()) return;
        builder->pushStyle(textStyle);
        builder->addText(text.data(), text.size());
        builder->pop();
        hasContent = true;
    }

    TextStyle BaseTextStyle(bool code) {
        TextStyle ts;
        ts.setFontSize(style.bodyFontSize);
        ts.setColor(ToSkColor(style.textColor));
        if (InQuote() && !code) ts.setColor(ToSkColor(style.secondaryColor));
        if (code && style.codeFontFamily != nullptr) {
            ts.setFontFamilies({SkString(style.codeFontFamily)});
        }
        return ts;
    }

    void FlushPending(const TextStyle& base) {
        if (pendingNewline && hasContent) {
            Append("\n", base);
        }
        pendingNewline = false;
        if (pendingPrefix) {
            pendingPrefix = false;
            if (!frames.empty()) {
                for (auto it = frames.rbegin(); it != frames.rend(); ++it) {
                    if (it->block == MaiMarkdownListItem) {
                        if (it->ordered) {
                            Append(std::to_string(it->orderedIndex++) + ". ", base);
                        } else {
                            Append("\u2022 ", base);
                        }
                        break;
                    }
                }
            }
        }
        if (pendingCellSeparator) {
            pendingCellSeparator = false;
            Append("  ", base);
        }
    }

    void OnEnter(const MaiMarkdownEvent* event) {
        Frame frame;
        frame.block = event->block;
        switch (event->block) {
            case MaiMarkdownHeading:
                frame.headingLevel = event->headingLevel;
                pendingNewline = pendingNewline || hasContent;
                break;
            case MaiMarkdownParagraph:
                pendingNewline = pendingNewline || hasContent;
                break;
            case MaiMarkdownListItem:
                pendingNewline = pendingNewline || hasContent;
                pendingPrefix = true;
                for (auto it = frames.rbegin(); it != frames.rend(); ++it) {
                    if (it->block == MaiMarkdownListItem) break;
                    if (it->block == MaiMarkdownOrderedList || it->block == MaiMarkdownUnorderedList) {
                        frame.ordered = it->block == MaiMarkdownOrderedList;
                        frame.orderedIndex = it->orderedIndex > 0 ? it->orderedIndex : std::max(1, event->listStart);
                        break;
                    }
                }
                break;
            case MaiMarkdownOrderedList:
                frame.ordered = true;
                frame.orderedIndex = std::max(1, event->listStart);
                break;
            case MaiMarkdownUnorderedList:
                break;
            case MaiMarkdownQuote:
                frame.quote = true;
                pendingNewline = pendingNewline || hasContent;
                break;
            case MaiMarkdownCodeBlock:
                frame.codeBlock = true;
                pendingNewline = pendingNewline || hasContent;
                break;
            case MaiMarkdownTableRow:
                frame.tableRowFirstCell = true;
                pendingNewline = pendingNewline || hasContent;
                break;
            case MaiMarkdownTableCell:
            case MaiMarkdownTableHeaderCell:
                frame.cell = true;
                frame.tableHeader = event->block == MaiMarkdownTableHeaderCell;
                if (!frames.empty() && frames.back().block == MaiMarkdownTableRow) {
                    if (!frames.back().tableRowFirstCell) pendingCellSeparator = true;
                    frames.back().tableRowFirstCell = false;
                }
                break;
            case MaiMarkdownDivider: {
                TextStyle base = BaseTextStyle(false);
                FlushPending(base);
                Append("\u2500\u2500\u2500\u2500\u2500\u2500\u2500\u2500", base);
                pendingNewline = true;
                break;
            }
            default:
                break;
        }
        frames.push_back(frame);
    }

    void OnLeave(const MaiMarkdownEvent* event) {
        if (event->block == MaiMarkdownListItem && !frames.empty()) {
            // 列表项退出后，下一个兄弟项由新的 ListItem enter 处理换行。
        }
        if (!frames.empty()) {
            Frame leaving = frames.back();
            frames.pop_back();
            if (leaving.block == MaiMarkdownOrderedList || leaving.block == MaiMarkdownUnorderedList) {
                // 保持上层的序号状态即可。
            }
        }
        (void)event;
    }

    void OnText(const MaiMarkdownEvent* event) {
        const bool code = InCodeBlock() || (event->styles & MaiMarkdownCode) != 0;
        TextStyle base = BaseTextStyle(code);
        FlushPending(base);
        TextStyle ts = base;
        if (InTableHeader() || HeadingLevel() > 0) {
            ts.setFontStyle(SkFontStyle::Bold());
        }
        if (HeadingLevel() > 0) ts.setFontSize(HeadingSize(HeadingLevel()));
        if (event->styles & MaiMarkdownStrong) ts.setFontStyle(SkFontStyle::Bold());
        if (event->styles & MaiMarkdownEmphasis) {
            ts.setFontStyle((event->styles & MaiMarkdownStrong) ? SkFontStyle::BoldItalic() : SkFontStyle::Italic());
        }
        if (event->styles & MaiMarkdownCode) {
            if (style.codeFontFamily != nullptr) ts.setFontFamilies({SkString(style.codeFontFamily)});
            SkPaint background;
            background.setColor(ToSkColor(style.codeBackgroundColor));
            ts.setBackgroundPaint(background);
        }
        if (InCodeBlock()) {
            SkPaint background;
            background.setColor(ToSkColor(style.codeBackgroundColor));
            ts.setBackgroundPaint(background);
        }
        if (event->styles & MaiMarkdownStrike) ts.setDecoration(TextDecoration::kLineThrough);
        if (event->href != nullptr && event->hrefLength > 0) {
            ts.setColor(ToSkColor(style.linkColor));
            ts.setDecoration(TextDecoration::kUnderline);
        }
        Append(std::string(event->text, event->textLength), ts);
    }

    static int Callback(const MaiMarkdownEvent* event, void* context) {
        auto* self = static_cast<MarkdownLayout*>(context);
        switch (event->kind) {
            case MaiMarkdownEnterBlock: self->OnEnter(event); break;
            case MaiMarkdownLeaveBlock: self->OnLeave(event); break;
            case MaiMarkdownText: self->OnText(event); break;
            default: break;
        }
        return 0;
    }
};

}  // namespace

std::unique_ptr<Paragraph> BuildPlainParagraph(const std::string& text,
                                               float width,
                                               float fontSize,
                                               uint32_t color,
                                               sk_sp<FontCollection> fonts,
                                               sk_sp<SkUnicode> unicode) {
    TextStyle body;
    body.setColor(ToSkColor(color));
    body.setFontSize(fontSize);
    ParagraphStyle paragraphStyle;
    paragraphStyle.setTextStyle(body);
    auto builder = ParagraphBuilder::make(paragraphStyle, std::move(fonts), std::move(unicode));
    builder->pushStyle(body);
    builder->addText(text.data(), text.size());
    builder->pop();
    auto paragraph = builder->Build();
    paragraph->layout(width);
    return paragraph;
}

std::unique_ptr<Paragraph> BuildMessageParagraph(const std::string& markdown,
                                                 const std::string& trailingTimestamp,
                                                 float width,
                                                 const ListStyle& style,
                                                 sk_sp<FontCollection> fonts,
                                                 sk_sp<SkUnicode> unicode) {
    TextStyle body;
    body.setColor(ToSkColor(style.textColor));
    body.setFontSize(style.bodyFontSize);
    ParagraphStyle paragraphStyle;
    paragraphStyle.setTextStyle(body);

    MarkdownLayout layout(style, fonts, unicode);
    layout.builder = ParagraphBuilder::make(paragraphStyle, std::move(fonts), std::move(unicode));
    if (!markdown.empty()) {
        maiMarkdownParse(markdown.data(), markdown.size(), 0, &MarkdownLayout::Callback, &layout);
    }
    if (!layout.hasContent) {
        layout.builder->pushStyle(body);
        layout.builder->addText(markdown.data(), markdown.size());
        layout.builder->pop();
    }
    if (!trailingTimestamp.empty()) {
        TextStyle note;
        note.setColor(ToSkColor(style.secondaryColor));
        note.setFontSize(style.metadataFontSize);
        const std::string suffix = "  \u00B7 " + trailingTimestamp;
        layout.builder->pushStyle(note);
        layout.builder->addText(suffix.data(), suffix.size());
        layout.builder->pop();
    }
    auto paragraph = layout.builder->Build();
    paragraph->layout(width);
    return paragraph;
}

}  // namespace maichat::messageui

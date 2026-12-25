// 文件作用：Skia/SkParagraph 消息列表排版与绘制。IM、创作中心本地和远端行
// 共用同一套间距、气泡、时间、工具组与分隔线规则；协议差异留在 Row 数据里。
#include "MaiMessageUISkia.h"

#include "include/core/SkColor.h"
#include "include/core/SkPaint.h"
#include "include/core/SkRect.h"
#include "modules/skparagraph/include/FontCollection.h"
#include "modules/skparagraph/include/Paragraph.h"
#include "modules/skparagraph/include/ParagraphBuilder.h"
#include "modules/skparagraph/include/ParagraphStyle.h"
#include "modules/skparagraph/include/TextStyle.h"

#include <algorithm>
#include <cmath>
#include <string>
#include <utility>

namespace maichat::messageui {
namespace {

using skia::textlayout::FontCollection;
using skia::textlayout::Paragraph;
using skia::textlayout::ParagraphBuilder;
using skia::textlayout::ParagraphStyle;
using skia::textlayout::TextStyle;

SkColor ToSkColor(uint32_t argb) {
    return SkColorSetARGB((argb >> 24) & 0xFF, (argb >> 16) & 0xFF, (argb >> 8) & 0xFF, argb & 0xFF);
}

std::unique_ptr<Paragraph> BuildParagraph(const std::string& text,
                                          const std::string& trailing,
                                          float width,
                                          float fontSize,
                                          uint32_t color,
                                          float trailingSize,
                                          uint32_t trailingColor,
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
    if (!trailing.empty()) {
        TextStyle note;
        note.setColor(ToSkColor(trailingColor));
        note.setFontSize(trailingSize);
        builder->pushStyle(note);
        const std::string suffix = "  \u00B7 " + trailing;
        builder->addText(suffix.data(), suffix.size());
        builder->pop();
    }
    auto paragraph = builder->Build();
    paragraph->layout(width);
    return paragraph;
}

}  // namespace

struct SkiaMessageRenderer::Impl {
    struct LaidRow {
        Row row;
        std::unique_ptr<Paragraph> paragraph;
        std::unique_ptr<Paragraph> detail;
        std::string status;
        float dividerY = -1;
        float contentX = 0;
        float contentY = 0;
        float contentWidth = 0;
        float rowHeight = 0;
        bool hasBubble = false;
        SkRect bubble = SkRect::MakeEmpty();
    };

    ListStyle style;
    sk_sp<SkFontMgr> fontManager;
    sk_sp<SkUnicode> unicode;
    sk_sp<FontCollection> fonts;
    std::vector<LaidRow> rows;
    float totalHeight = 0;

    Impl(ListStyle s, sk_sp<SkFontMgr> fm, sk_sp<SkUnicode> u)
        : style(s), fontManager(std::move(fm)), unicode(std::move(u)) {
        fonts = sk_make_sp<FontCollection>();
        fonts->setDefaultFontManager(fontManager);
    }

    float textWidth() const {
        return std::max(0.0f, style.width - 2 * style.horizontalInset - 2 * style.textHorizontalInset);
    }

    float cursor = 0;
    bool first = true;

    void beginRow(LaidRow& laid) {
        cursor += first ? 0 : style.messageSpacing;
        first = false;
        if (laid.row.showDivider) {
            laid.dividerY = cursor;
            cursor += style.messageSpacing;
        }
    }

    void layoutText(LaidRow& laid) {
        const float available = textWidth();
        laid.paragraph = BuildParagraph(laid.row.text, laid.row.timestamp, available,
                                        style.bodyFontSize, style.textColor,
                                        style.metadataFontSize, style.secondaryColor,
                                        fonts, unicode);
        const float intrinsic = std::min(available, laid.paragraph->getMaxIntrinsicWidth());
        const float height = laid.paragraph->getHeight() + 2 * style.bubblePaddingVertical;
        laid.contentY = cursor + style.bubblePaddingVertical;
        if (laid.row.side == Side::outgoing) {
            laid.contentX = style.width - style.horizontalInset - style.textHorizontalInset - intrinsic;
            if (laid.row.outgoingBubble) {
                laid.hasBubble = true;
                laid.bubble = SkRect::MakeXYWH(style.width - style.horizontalInset - intrinsic - 2 * style.textHorizontalInset,
                                               cursor, intrinsic + 2 * style.textHorizontalInset, height);
            }
        } else {
            laid.contentX = style.horizontalInset + style.textHorizontalInset;
        }
        laid.contentWidth = available;
        laid.rowHeight = height;
    }

    void layoutTool(LaidRow& laid) {
        const float x = style.horizontalInset + style.textHorizontalInset;
        const float width = textWidth();
        std::string heading = laid.row.tool.title;
        laid.status = laid.row.tool.status;
        laid.paragraph = BuildParagraph(heading, laid.row.timestamp, width,
                                        style.bodyFontSize, style.textColor,
                                        style.metadataFontSize, style.secondaryColor,
                                        fonts, unicode);
        laid.contentX = x;
        laid.contentY = cursor + 10;
        float height = std::max(style.toolRowHeight, laid.paragraph->getHeight() + 20);
        if (laid.row.tool.expanded) {
            std::string detail;
            auto append = [&detail](const char* title, const std::string& value) {
                if (value.empty()) return;
                if (!detail.empty()) detail += "\n";
                detail += title;
                detail += "\n";
                detail += value;
            };
            append("参数", laid.row.tool.input);
            append("工作目录", laid.row.tool.workingDirectory);
            append("输出", laid.row.tool.output);
            append("错误", laid.row.tool.error);
            if (!detail.empty()) {
                laid.detail = BuildParagraph(detail, "", width, style.detailFontSize,
                                             style.textColor, style.metadataFontSize,
                                             style.secondaryColor, fonts, unicode);
                height += laid.detail->getHeight() + 12;
            }
        }
        laid.rowHeight = height;
    }

    void layoutGroup(LaidRow& laid) {
        laid.paragraph = BuildParagraph(laid.row.text, "", textWidth(), style.metadataFontSize + 2,
                                        style.secondaryColor, style.metadataFontSize,
                                        style.secondaryColor, fonts, unicode);
        laid.contentX = style.horizontalInset + style.textHorizontalInset;
        laid.contentY = cursor + 4;
        laid.rowHeight = laid.paragraph->getHeight() + 8;
    }

    void layoutActivity(LaidRow& laid) {
        laid.paragraph = BuildParagraph(laid.row.activityText, laid.row.timestamp, textWidth(),
                                        style.detailFontSize,
                                        laid.row.activityFailed ? style.dangerColor : style.secondaryColor,
                                        style.metadataFontSize, style.secondaryColor, fonts, unicode);
        laid.contentX = style.horizontalInset + style.textHorizontalInset;
        laid.contentY = cursor + 6;
        laid.rowHeight = laid.paragraph->getHeight() + 12;
    }

    float layout(std::vector<Row> input) {
        rows.clear();
        cursor = style.topPadding;
        first = true;
        rows.reserve(input.size());
        for (auto& row : input) {
            LaidRow laid;
            laid.row = std::move(row);
            beginRow(laid);
            laid.contentY = cursor;
            switch (laid.row.kind) {
                case RowKind::text: layoutText(laid); break;
                case RowKind::tool: layoutTool(laid); break;
                case RowKind::toolGroup: layoutGroup(laid); break;
                case RowKind::activity: layoutActivity(laid); break;
                default: layoutText(laid); break;
            }
            cursor += laid.rowHeight;
            rows.push_back(std::move(laid));
        }
        totalHeight = cursor + style.bottomPadding;
        return totalHeight;
    }

    void draw(SkCanvas* canvas) const {
        SkPaint line;
        line.setColor(ToSkColor(style.dividerColor));
        line.setStrokeWidth(style.dividerWidth);
        line.setStyle(SkPaint::kFill_Style);
        SkPaint bubblePaint;
        bubblePaint.setColor(ToSkColor(style.outgoingBubbleColor));
        bubblePaint.setAntiAlias(true);
        for (const auto& laid : rows) {
            if (laid.dividerY >= 0) {
                const float top = std::max(0.0f, laid.dividerY - style.dividerWidth / 2.0f);
                canvas->drawRect(SkRect::MakeXYWH(style.horizontalInset, top,
                                                  style.width - 2 * style.horizontalInset,
                                                  style.dividerWidth), line);
            }
            if (laid.hasBubble) {
                canvas->drawRoundRect(laid.bubble, style.bubbleRadius, style.bubbleRadius, bubblePaint);
            }
            if (laid.paragraph) {
                laid.paragraph->paint(canvas, laid.contentX, laid.contentY);
            }
            if (laid.detail) {
                laid.detail->paint(canvas, laid.contentX, laid.contentY + (laid.paragraph ? laid.paragraph->getHeight() : 0) + 6);
            }
            if (laid.row.kind == RowKind::tool && !laid.status.empty() && laid.paragraph) {
                // 状态靠右：单独排一段并右对齐到行尾。
                auto statusParagraph = BuildParagraph(laid.status, "", textWidth(), style.metadataFontSize,
                                                      laid.row.tool.failed || laid.row.tool.pending
                                                          ? style.dangerColor
                                                          : laid.row.tool.running ? style.linkColor
                                                          : laid.row.tool.completed ? style.successColor
                                                          : style.secondaryColor,
                                                      style.metadataFontSize, style.secondaryColor,
                                                      fonts, unicode);
                const float w = std::min(textWidth(), statusParagraph->getMaxIntrinsicWidth());
                statusParagraph->paint(canvas, style.width - style.horizontalInset - style.textHorizontalInset - w,
                                       laid.contentY + std::max(0.0f, (laid.paragraph->getHeight() - statusParagraph->getHeight()) / 2));
            }
        }
    }
};

SkiaMessageRenderer::SkiaMessageRenderer(ListStyle style, sk_sp<SkFontMgr> fontManager, sk_sp<SkUnicode> unicode)
    : impl_(std::make_unique<Impl>(style, std::move(fontManager), std::move(unicode))) {}

SkiaMessageRenderer::~SkiaMessageRenderer() = default;

float SkiaMessageRenderer::layout(std::vector<Row> rows) {
    return impl_->layout(std::move(rows));
}

void SkiaMessageRenderer::draw(SkCanvas* canvas) const {
    impl_->draw(canvas);
}

const ListStyle& SkiaMessageRenderer::style() const { return impl_->style; }

std::size_t SkiaMessageRenderer::rowCount() const { return impl_->rows.size(); }

}  // namespace maichat::messageui

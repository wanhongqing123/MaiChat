// 文件作用：Skia/SkParagraph 消息列表排版与绘制。IM、创作中心本地和远端行
// 共用同一套间距、气泡、时间、工具组与分隔线规则；协议差异留在 Row 数据里。
#include "MaiMessageUISkia.h"

#include "MaiMessageUIText.h"
#include "include/core/SkColor.h"
#include "include/core/SkPaint.h"
#include "include/core/SkRect.h"
#include "modules/skparagraph/include/FontCollection.h"
#include "modules/skparagraph/include/Paragraph.h"

#include <algorithm>
#include <cmath>
#include <string>
#include <utility>

namespace maichat::messageui {
namespace {

using skia::textlayout::FontCollection;
using skia::textlayout::Paragraph;

SkColor ToSkColor(uint32_t argb) {
    return SkColorSetARGB((argb >> 24) & 0xFF, (argb >> 16) & 0xFF, (argb >> 8) & 0xFF, argb & 0xFF);
}

}  // namespace

struct SkiaMessageRenderer::Impl {
    struct LaidRow {
        Row row;
        std::unique_ptr<Paragraph> paragraph;
        std::unique_ptr<Paragraph> detail;
        std::unique_ptr<Paragraph> status;
        float dividerY = -1;
        float contentX = 0;
        float contentY = 0;
        float detailY = 0;
        float statusX = 0;
        float statusY = 0;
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
    float cursor = 0;
    bool first = true;

    Impl(ListStyle s, sk_sp<SkFontMgr> fm, sk_sp<SkUnicode> u)
        : style(s), fontManager(std::move(fm)), unicode(std::move(u)) {
        fonts = sk_make_sp<FontCollection>();
        // 默认按 iOS 系统中文与英文的正文字体族排版；避免 Skia 默认回退成非系统字体导致字形失真。
        fonts->setDefaultFontManager(fontManager, "PingFang SC");
    }

    float textWidth() const {
        return std::max(0.0f, style.width - 2 * style.horizontalInset - 2 * style.textHorizontalInset);
    }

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
        laid.paragraph = BuildMessageParagraph(laid.row.text, laid.row.timestamp, available,
                                               style, fonts, unicode);
        const float intrinsic = std::min(available, laid.paragraph->getMaxIntrinsicWidth());
        const float height = laid.paragraph->getHeight() + 2 * style.bubblePaddingVertical;
        laid.contentY = cursor + style.bubblePaddingVertical;
        if (laid.row.side == Side::outgoing) {
            laid.contentX = style.width - style.horizontalInset - style.textHorizontalInset - intrinsic;
            if (laid.row.outgoingBubble) {
                laid.hasBubble = true;
                laid.bubble = SkRect::MakeXYWH(
                    style.width - style.horizontalInset - intrinsic - 2 * style.textHorizontalInset,
                    cursor, intrinsic + 2 * style.textHorizontalInset, height);
            }
        } else {
            laid.contentX = style.horizontalInset + style.textHorizontalInset;
        }
        laid.rowHeight = height;
    }

    void layoutTool(LaidRow& laid) {
        const float x = style.horizontalInset + style.textHorizontalInset;
        const float width = textWidth();
        laid.paragraph = BuildPlainParagraph(laid.row.tool.title, width, style.bodyFontSize * style.textScale,
                                             style.textColor, fonts, unicode);
        laid.contentX = x;
        laid.contentY = cursor + 10;
        float height = std::max(style.toolRowHeight, laid.paragraph->getHeight() + 20);
        if (!laid.row.tool.status.empty()) {
            const uint32_t color = laid.row.tool.failed || laid.row.tool.pending
                                       ? style.dangerColor
                                       : laid.row.tool.running ? style.linkColor
                                       : laid.row.tool.completed ? style.successColor
                                       : style.secondaryColor;
            laid.status = BuildPlainParagraph(laid.row.tool.status, width, style.metadataFontSize * style.textScale,
                                              color, fonts, unicode);
            const float statusWidth = std::min(width, laid.status->getMaxIntrinsicWidth());
            laid.statusX = style.width - style.horizontalInset - style.textHorizontalInset - statusWidth;
            laid.statusY = laid.contentY +
                std::max(0.0f, (laid.paragraph->getHeight() - laid.status->getHeight()) / 2);
        }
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
                laid.detail = BuildPlainParagraph(detail, width, style.detailFontSize * style.textScale,
                                                  style.textColor, fonts, unicode);
                laid.detailY = laid.contentY + laid.paragraph->getHeight() + 12;
                height += laid.detail->getHeight() + 12;
            }
        }
        laid.rowHeight = height;
    }

    void layoutGroup(LaidRow& laid) {
        laid.paragraph = BuildPlainParagraph(laid.row.text, textWidth(), style.metadataFontSize * style.textScale + 2,
                                             style.secondaryColor, fonts, unicode);
        laid.contentX = style.horizontalInset + style.textHorizontalInset;
        laid.contentY = cursor + 4;
        laid.rowHeight = laid.paragraph->getHeight() + 8;
    }

    void layoutActivity(LaidRow& laid) {
        laid.paragraph = BuildPlainParagraph(laid.row.activityText, textWidth(), style.detailFontSize * style.textScale,
                                             laid.row.activityFailed ? style.dangerColor : style.secondaryColor,
                                             fonts, unicode);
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
        SkPaint bubblePaint;
        bubblePaint.setColor(ToSkColor(style.outgoingBubbleColor));
        bubblePaint.setAntiAlias(true);
        SkPaint failurePaint;
        failurePaint.setColor(ToSkColor(style.dangerColor));
        failurePaint.setAntiAlias(true);
        for (const auto& laid : rows) {
            if (laid.dividerY >= 0) {
                canvas->drawRect(SkRect::MakeXYWH(style.horizontalInset,
                                                  laid.dividerY - style.dividerWidth / 2,
                                                  style.width - 2 * style.horizontalInset,
                                                  style.dividerWidth), line);
            }
            if (laid.hasBubble) {
                canvas->drawRoundRect(laid.bubble, style.bubbleRadius, style.bubbleRadius, bubblePaint);
            }
            if (laid.row.deliveryFailed) {
                canvas->drawCircle(style.horizontalInset + 4, laid.contentY + 10, 5, failurePaint);
            }
            if (laid.paragraph) laid.paragraph->paint(canvas, laid.contentX, laid.contentY);
            if (laid.status) laid.status->paint(canvas, laid.statusX, laid.statusY);
            if (laid.detail) laid.detail->paint(canvas, laid.contentX, laid.detailY);
        }
    }
};

SkiaMessageRenderer::SkiaMessageRenderer(ListStyle style, sk_sp<SkFontMgr> fontManager,
                                         sk_sp<SkUnicode> unicode)
    : impl_(std::make_unique<Impl>(style, std::move(fontManager), std::move(unicode))) {}

SkiaMessageRenderer::~SkiaMessageRenderer() = default;

float SkiaMessageRenderer::layout(std::vector<Row> rows) {
    return impl_->layout(std::move(rows));
}

void SkiaMessageRenderer::draw(SkCanvas* canvas) const {
    impl_->draw(canvas);
}

const ListStyle& SkiaMessageRenderer::style() const { return impl_->style; }

void SkiaMessageRenderer::setWidth(float width) { impl_->style.width = width; }

void SkiaMessageRenderer::setTextScale(float scale) { impl_->style.textScale = scale > 0 ? scale : 1; }

std::size_t SkiaMessageRenderer::rowCount() const { return impl_->rows.size(); }

}  // namespace maichat::messageui

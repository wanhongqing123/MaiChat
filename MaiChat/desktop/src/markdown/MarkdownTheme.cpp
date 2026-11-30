// 文件作用：桌面端Markdown 内容解析与呈现；MarkdownTheme 负责界面颜色和视觉令牌，本文件给出其实现。
// 主要入口：standard、listBulletForDepth、calloutStyle。
// 实现边界：与 MarkdownTheme 的公开声明配套，调用方通过相应接口进入。
#include "markdown/MarkdownTheme.h"
#include <QGuiApplication>
#include <QFont>

namespace {

// 和 UiZoom::s 一样的取整规则：0 还是 0，非零最小 1px，不被缩没。
int scale(int px, qreal zoom) {
    if (px == 0) return 0;
    return qMax(1, qRound(px * zoom));
}

QColor hex(const char* value) {
    return QColor(QString::fromLatin1(value));
}

// 代码使用三端共用的完整 Sarasa Fixed SC（main.cpp 从资源注册）：
// ASCII、线框与箭头一格，中文两格，且 Fixed 不含编程连字。
// 不再用 Latin 子集与 CJK 回退字面混排，否则名义 advance 无法组成统一网格。
// 写成浏览器式的回退列表没用——QFont 不解析那种写法，Qt 只认单个族名。
QString monospaceFamily() {
    return QStringLiteral("Sarasa Fixed SC");
}

}  // namespace

MarkdownTheme MarkdownTheme::standard(qreal zoom, const QString& bodyFamily) {
    MarkdownTheme theme;
    // 记下倍率：它同时是这份皮肤的指纹，排版缓存靠它分辨两份皮肤。
    theme.zoom = zoom;
    theme.bodyFamily = bodyFamily;
    theme.codeFamily = monospaceFamily();
    theme.text = hex(TypographyTokens::kTextColor);
    // **粗体、斜体、删除线都不改颜色。**
    //
    // iOS 那边只给行内代码换色，其余全靠字形本身的差别（粗、斜、删除线）。
    // 颜色和字形双重编码没必要，而且一段话里深深浅浅好几种灰反而更花。
    theme.strong = hex(TypographyTokens::kTextColor);
    theme.emphasis = hex(TypographyTokens::kTextColor);
    theme.strike = hex(TypographyTokens::kTextColor);
    theme.link = hex(TypographyTokens::kLinkColor);
    // Heading hierarchy comes from size/weight, using the shared neutral ink.
    theme.headingColor[0] = hex(TypographyTokens::kHeadingColor);
    theme.headingColor[1] = hex(TypographyTokens::kHeadingColor);
    theme.headingColor[2] = hex(TypographyTokens::kTextColor);
    theme.headingColor[3] = hex(TypographyTokens::kTextColor);
    theme.headingColor[4] = hex(TypographyTokens::kTextColor);
    theme.headingColor[5] = hex(TypographyTokens::kTextColor);
    // Inline code is distinguished by its monospace face and neutral surface.
    theme.inlineCodeText = hex(TypographyTokens::kCodeColor);
    theme.codeText = hex(TypographyTokens::kTextColor);
    theme.codeBackground = hex(TypographyTokens::kCodeBackgroundColor);
    theme.codeBorder = hex(TypographyTokens::kBorderColor);
    theme.quoteAccent = hex(TypographyTokens::kQuoteAccentColor);
    theme.quoteBackground = hex(TypographyTokens::kQuoteBackgroundColor);
    theme.quoteText = hex(TypographyTokens::kQuoteTextColor);
    // Neutral table bands preserve structure without introducing accent hues.
    theme.tableHeaderBackground = hex(TypographyTokens::kTableHeaderColor);
    theme.tableHeaderText = hex(TypographyTokens::kTextColor);
    theme.tableRow = hex(TypographyTokens::kPanelColor);
    theme.tableRowAlternate = hex(TypographyTokens::kTableAlternateColor);
    theme.tableLine = hex(TypographyTokens::kBorderColor);
    // 行间那条线比外框还淡（iOS 是 border 的 60% 透明度压在白底上）。
    theme.tableSeparator = hex("#ededed");
    theme.divider = hex(TypographyTokens::kBorderColor);
    theme.listMarker = hex(TypographyTokens::kTextColor);
    theme.checkboxOn = hex(TypographyTokens::kAccentColor);
    theme.checkboxOff = hex(TypographyTokens::kSecondaryColor);
    theme.selection = hex(TypographyTokens::kSelectionColor);
    theme.selectionText = hex(TypographyTokens::kSelectionTextColor);
    theme.bubbleBackground = hex(TypographyTokens::kOutgoingBubbleColor);
    theme.bubbleText = hex(TypographyTokens::kTextColor);
    theme.noticeText = hex(TypographyTokens::kSecondaryColor);
    theme.errorText = hex(TypographyTokens::kDangerColor);
    theme.viewBackground = hex(TypographyTokens::kPanelColor);
    // 和 MaiChat 会话列表那两条细滚动条同色，不另起一套。
    theme.scrollBarHandle = hex("#d4d4d4");
    theme.scrollBarHandleHover = hex("#b3b3b3");

    // 缩放放在最后统一做，上面那些值就能和 CSS 逐条对着看。
    theme.bodyPixelSize = scale(theme.bodyPixelSize, zoom);
    theme.codePixelSize = scale(theme.codePixelSize, zoom);
    theme.codeBlockPixelSize = scale(theme.codeBlockPixelSize, zoom);
    theme.tablePixelSize = scale(theme.tablePixelSize, zoom);
    theme.listMarkerPixelSize = scale(theme.listMarkerPixelSize, zoom);
    theme.listBulletPixelSize = scale(theme.listBulletPixelSize, zoom);
    theme.calloutTitlePixelSize = scale(theme.calloutTitlePixelSize, zoom);
    for (int level = 0; level < 6; ++level) {
        theme.headingPixelSize[level] = scale(theme.headingPixelSize[level], zoom);
        theme.headingSpacingAbove[level] = scale(theme.headingSpacingAbove[level], zoom);
        theme.headingSpacingBelow[level] = scale(theme.headingSpacingBelow[level], zoom);
    }
    theme.blockSpacing = scale(theme.blockSpacing, zoom);
    theme.listIndent = scale(theme.listIndent, zoom);
    theme.listMarkerWidth = scale(theme.listMarkerWidth, zoom);
    theme.listMarkerGap = scale(theme.listMarkerGap, zoom);
    theme.listItemSpacing = scale(theme.listItemSpacing, zoom);
    theme.codePadding = scale(theme.codePadding, zoom);
    theme.codeRadius = scale(theme.codeRadius, zoom);
    theme.quoteBarWidth = scale(theme.quoteBarWidth, zoom);
    theme.quotePadding = scale(theme.quotePadding, zoom);
    theme.quoteRadius = scale(theme.quoteRadius, zoom);
    theme.dividerSpacing = scale(theme.dividerSpacing, zoom);
    theme.tableCellPaddingH = scale(theme.tableCellPaddingH, zoom);
    theme.tableCellPaddingV = scale(theme.tableCellPaddingV, zoom);
    theme.tableRadius = scale(theme.tableRadius, zoom);
    theme.checkboxSize = scale(theme.checkboxSize, zoom);
    theme.viewMargin = scale(theme.viewMargin, zoom);
    theme.scrollBarWidth = scale(theme.scrollBarWidth, zoom);
    theme.itemSpacing = scale(theme.itemSpacing, zoom);
    theme.bubblePadding = scale(theme.bubblePadding, zoom);
    theme.bubbleRadius = scale(theme.bubbleRadius, zoom);
    return theme;
}

QString MarkdownTheme::listBulletForDepth(int depth) const {
    switch (qMax(0, depth) % 3) {
        case 1:
            return QStringLiteral("◦");
        case 2:
            return QStringLiteral("▪");
        default:
            return QStringLiteral("•");
    }
}

MarkdownCalloutStyle MarkdownTheme::calloutStyle(MarkdownCallout callout) const {
    switch (callout) {
        // 标题不在这儿写死：会话列表的预览行也要同一串字，
        // 两处各写一份迟早会对不上。
        case MarkdownCallout::Note:
            return {hex(TypographyTokens::kNoteColor), hex("#f5f5f5"), markdownCalloutTitle(callout)};
        case MarkdownCallout::Tip:
            return {hex(TypographyTokens::kTipColor), hex("#f5f5f5"), markdownCalloutTitle(callout)};
        case MarkdownCallout::Important:
            return {hex(TypographyTokens::kImportantColor), hex("#ededed"), markdownCalloutTitle(callout)};
        case MarkdownCallout::Warning:
            return {hex(TypographyTokens::kWarningColor), hex(TypographyTokens::kDangerSoftColor), markdownCalloutTitle(callout)};
        case MarkdownCallout::Caution:
            return {hex(TypographyTokens::kCautionColor), hex(TypographyTokens::kDangerSoftColor), markdownCalloutTitle(callout)};
        case MarkdownCallout::None:
            break;
    }
    return {quoteAccent, quoteBackground, QString()};
}

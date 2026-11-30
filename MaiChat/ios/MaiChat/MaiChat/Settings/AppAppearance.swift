// 文件作用：把共享浅色/深色令牌适配为动态系统颜色，原生导航和正文共用同一主题。
// 颜色保留动态特性，不在静态初始化时按当前 trait 固定，切换主题无需重建页面。
import MaiChatCore
import SwiftUI
import UIKit

enum AppAppearance {
    static func color(_ light: UInt32, _ dark: UInt32) -> Color {
        Color(uiColor: UIColor { traits in
            let rgb = traits.userInterfaceStyle == .dark ? dark : light
            return UIColor(red: CGFloat((rgb >> 16) & 255) / 255,
                           green: CGFloat((rgb >> 8) & 255) / 255,
                           blue: CGFloat(rgb & 255) / 255, alpha: 1)
        })
    }

    // The shared metrics use desktop/Android units. Keep the existing classic
    // iOS 1.5 pt contour and each surface's original corner radius unchanged.
    // One restrained shadow for app-owned popovers; media pixels are unaffected.
    static let popupShadow = Color.black.opacity(0.08)
    static let popupBorderWidth = CGFloat(AppTypographyTokens.popupBorderWidth) * 0.75
    static func popupCornerRadius(_ classic: CGFloat) -> CGFloat {
        classic * CGFloat(AppTypographyTokens.popupRadius) / 16
    }

    static let page = color(AppTypographyTokens.pageColor, AppTypographyTokens.pageDarkColor)
    static let panel = color(AppTypographyTokens.panelColor, AppTypographyTokens.panelDarkColor)
    static let text = color(AppTypographyTokens.textColor, AppTypographyTokens.textDarkColor)
    static let secondary = color(AppTypographyTokens.secondaryColor, AppTypographyTokens.secondaryDarkColor)
    static let border = color(AppTypographyTokens.borderColor, AppTypographyTokens.borderDarkColor)
    static let link = color(AppTypographyTokens.linkColor, AppTypographyTokens.linkDarkColor)
    static let heading = color(AppTypographyTokens.headingColor, AppTypographyTokens.headingDarkColor)
    static let code = color(AppTypographyTokens.codeColor, AppTypographyTokens.codeDarkColor)
    static let codeBackground = color(AppTypographyTokens.codeBackgroundColor, AppTypographyTokens.codeBackgroundDarkColor)
    static let inlineCodeBackground = color(AppTypographyTokens.inlineCodeBackgroundColor, AppTypographyTokens.inlineCodeBackgroundDarkColor)
    static let tableHeader = color(AppTypographyTokens.tableHeaderColor, AppTypographyTokens.tableHeaderDarkColor)
    static let tableAlternate = color(AppTypographyTokens.tableAlternateColor, AppTypographyTokens.tableAlternateDarkColor)
    static let quoteText = color(AppTypographyTokens.quoteTextColor, AppTypographyTokens.quoteTextDarkColor)
    static let quoteAccent = color(AppTypographyTokens.quoteAccentColor, AppTypographyTokens.quoteAccentDarkColor)
    static let quoteBackground = color(AppTypographyTokens.quoteBackgroundColor, AppTypographyTokens.quoteBackgroundDarkColor)
    static let groupedPage = color(AppTypographyTokens.groupedPageColor, AppTypographyTokens.groupedPageDarkColor)
    static let accent = color(AppTypographyTokens.accentColor, AppTypographyTokens.accentDarkColor)
    static let accentSoft = color(AppTypographyTokens.accentSoftColor, AppTypographyTokens.accentSoftDarkColor)
    static let danger = color(AppTypographyTokens.dangerColor, AppTypographyTokens.dangerDarkColor)
    static let dangerSoft = color(AppTypographyTokens.dangerSoftColor, AppTypographyTokens.dangerSoftDarkColor)
    static let focus = color(AppTypographyTokens.focusColor, AppTypographyTokens.focusDarkColor)
    static let selection = color(AppTypographyTokens.selectionColor, AppTypographyTokens.selectionDarkColor)
    static let selectionText = color(AppTypographyTokens.selectionTextColor, AppTypographyTokens.selectionTextDarkColor)
    static let success = color(AppTypographyTokens.successColor, AppTypographyTokens.successDarkColor)
    // Scoped roles keep message receipts and cloud actions independent of global accent/success.
    static let messageSent = color(AppTypographyTokens.messageSentColor, AppTypographyTokens.messageSentDarkColor)
    static let cloudAction = color(AppTypographyTokens.cloudActionColor, AppTypographyTokens.cloudActionDarkColor)
    static let cloudProgress = color(AppTypographyTokens.cloudProgressColor, AppTypographyTokens.cloudProgressDarkColor)
    static let disabled = color(AppTypographyTokens.disabledColor, AppTypographyTokens.disabledDarkColor)
    static let codeKeyword = color(AppTypographyTokens.codeKeywordColor, AppTypographyTokens.codeKeywordDarkColor)
    static let codeString = color(AppTypographyTokens.codeStringColor, AppTypographyTokens.codeStringDarkColor)
    static let codeComment = color(AppTypographyTokens.codeCommentColor, AppTypographyTokens.codeCommentDarkColor)
    static let codeNumber = color(AppTypographyTokens.codeNumberColor, AppTypographyTokens.codeNumberDarkColor)
    static let popupBorder = color(AppTypographyTokens.popupBorderColor, AppTypographyTokens.popupBorderDarkColor)
    static let controlBorder = color(AppTypographyTokens.controlBorderColor, AppTypographyTokens.controlBorderDarkColor)
    // Filled neutral actions invert with the theme; media overlays keep explicit white.
    static let onAccent = color(AppTypographyTokens.onAccentColor, AppTypographyTokens.onAccentDarkColor)
}

// App-owned sheet content has a visible boundary in either theme. This is an
// overlay only: it does not intercept touches or recolor images/system pickers.
struct AppSheetSurface<Content: View>: View {
    @ViewBuilder let content: () -> Content
    var body: some View {
        content()
            .tint(AppAppearance.accent)
            .foregroundStyle(AppAppearance.text)
            .background(AppAppearance.panel)
            .overlay {
                RoundedRectangle(cornerRadius: AppAppearance.popupCornerRadius(20), style: .continuous)
                    .strokeBorder(AppAppearance.popupBorder, lineWidth: AppAppearance.popupBorderWidth)
                    .allowsHitTesting(false)
                    .accessibilityHidden(true)
            }
    }
}

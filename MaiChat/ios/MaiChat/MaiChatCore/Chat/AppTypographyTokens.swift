// Generated from Presentation/typography.json and appearance.json; run generate-typography.py.
import Foundation

public enum AppTextRole: String, CaseIterable, Sendable {
    case body, detail, metadata, heading1, heading2, heading3, title, section, display, hero

    public var points: Double {
        switch self {
        case .body: return 16.000
        case .detail: return 14.000
        case .metadata: return 12.000
        case .heading1: return 22.000
        case .heading2: return 20.000
        case .heading3: return 18.000
        case .title: return 20.000
        case .section: return 18.000
        case .display: return 28.000
        case .hero: return 32.000
        }
    }
}

public enum AppTextSize: String, CaseIterable, Sendable {
    case system, standard, large, extraLarge
    public func scale(systemScale: Double = 1) -> Double {
        switch self {
        case .system: return systemScale.isFinite && systemScale > 0 ? systemScale : 1
        case .standard: return 1.0
        case .large: return 1.125
        case .extraLarge: return 1.25
        }
    }
}

public enum AppTypographyTokens {
    public static let styleId = "classic"
    public static let styleTitle = "经典白"
    public static let popupBorderWidth: Double = 2
    public static let popupRadius: Double = 16
    public static let defaultPreset = AppTextSize.standard
    public static let preferenceKey = "maichat.preferences.text-size"
    public static func heading(_ level: Int) -> AppTextRole {
        switch level {
        case 1: return .heading1
        case 2: return .heading2
        case 3: return .heading3
        default: return .body
        }
    }
    public static let textColor: UInt32 = 0x171717
    public static let secondaryColor: UInt32 = 0x737373
    public static let linkColor: UInt32 = 0x0066cc
    public static let headingColor: UInt32 = 0x111111
    public static let codeColor: UInt32 = 0x262626
    public static let codeBackgroundColor: UInt32 = 0xf5f5f5
    public static let inlineCodeBackgroundColor: UInt32 = 0xf0f0f0
    public static let tableHeaderColor: UInt32 = 0xededed
    public static let tableAlternateColor: UInt32 = 0xfafafa
    public static let borderColor: UInt32 = 0xdedede
    public static let quoteTextColor: UInt32 = 0x525252
    public static let quoteBackgroundColor: UInt32 = 0xf5f5f5
    public static let quoteAccentColor: UInt32 = 0x737373
    public static let pageColor: UInt32 = 0xfafafa
    public static let groupedPageColor: UInt32 = 0xf5f5f5
    public static let panelColor: UInt32 = 0xffffff
    public static let incomingBubbleColor: UInt32 = 0xfafafa
    public static let outgoingBubbleColor: UInt32 = 0xf0f0f0
    public static let blueSoftColor: UInt32 = 0xededed
    public static let greenSoftColor: UInt32 = 0xf2f2f2
    public static let purpleSoftColor: UInt32 = 0xededed
    public static let contactSoftColor: UInt32 = 0xf0f0f0
    public static let profileSoftColor: UInt32 = 0xededed
    public static let noteColor: UInt32 = 0x525252
    public static let tipColor: UInt32 = 0x525252
    public static let importantColor: UInt32 = 0x262626
    public static let warningColor: UInt32 = 0xc62828
    public static let cautionColor: UInt32 = 0xc62828
    public static let accentColor: UInt32 = 0x171717
    public static let accentSoftColor: UInt32 = 0xededed
    public static let dangerColor: UInt32 = 0xc62828
    public static let dangerSoftColor: UInt32 = 0xfff1f1
    public static let focusColor: UInt32 = 0x525252
    public static let selectionColor: UInt32 = 0xdedede
    public static let selectionTextColor: UInt32 = 0x111111
    public static let successColor: UInt32 = 0x525252
    public static let disabledColor: UInt32 = 0xa3a3a3
    public static let codeKeywordColor: UInt32 = 0x171717
    public static let codeStringColor: UInt32 = 0x525252
    public static let codeCommentColor: UInt32 = 0x737373
    public static let codeNumberColor: UInt32 = 0x404040
    public static let popupBorderColor: UInt32 = 0x929292
    public static let controlBorderColor: UInt32 = 0xb3b3b3
    public static let onAccentColor: UInt32 = 0xffffff
    public static let messageSentColor: UInt32 = 0x69b98b
    public static let cloudActionColor: UInt32 = 0x397aaf
    public static let cloudProgressColor: UInt32 = 0x80b9df
    public static let textDarkColor: UInt32 = 0xf5f5f5
    public static let secondaryDarkColor: UInt32 = 0xa3a3a3
    public static let linkDarkColor: UInt32 = 0x66b3ff
    public static let headingDarkColor: UInt32 = 0xfafafa
    public static let codeDarkColor: UInt32 = 0xe5e5e5
    public static let codeBackgroundDarkColor: UInt32 = 0x242424
    public static let inlineCodeBackgroundDarkColor: UInt32 = 0x2a2a2a
    public static let tableHeaderDarkColor: UInt32 = 0x2c2c2c
    public static let tableAlternateDarkColor: UInt32 = 0x1f1f1f
    public static let borderDarkColor: UInt32 = 0x404040
    public static let quoteTextDarkColor: UInt32 = 0xd4d4d4
    public static let quoteBackgroundDarkColor: UInt32 = 0x232323
    public static let quoteAccentDarkColor: UInt32 = 0xa3a3a3
    public static let pageDarkColor: UInt32 = 0x111111
    public static let groupedPageDarkColor: UInt32 = 0x0a0a0a
    public static let panelDarkColor: UInt32 = 0x1c1c1c
    public static let incomingBubbleDarkColor: UInt32 = 0x222222
    public static let outgoingBubbleDarkColor: UInt32 = 0x303030
    public static let blueSoftDarkColor: UInt32 = 0x2a2a2a
    public static let greenSoftDarkColor: UInt32 = 0x242424
    public static let purpleSoftDarkColor: UInt32 = 0x2a2a2a
    public static let contactSoftDarkColor: UInt32 = 0x262626
    public static let profileSoftDarkColor: UInt32 = 0x2a2a2a
    public static let noteDarkColor: UInt32 = 0xb4b4b4
    public static let tipDarkColor: UInt32 = 0xb4b4b4
    public static let importantDarkColor: UInt32 = 0xe5e5e5
    public static let warningDarkColor: UInt32 = 0xff8080
    public static let cautionDarkColor: UInt32 = 0xff8080
    public static let accentDarkColor: UInt32 = 0xf5f5f5
    public static let accentSoftDarkColor: UInt32 = 0x303030
    public static let dangerDarkColor: UInt32 = 0xff8080
    public static let dangerSoftDarkColor: UInt32 = 0x382020
    public static let focusDarkColor: UInt32 = 0xbbbbbb
    public static let selectionDarkColor: UInt32 = 0x454545
    public static let selectionTextDarkColor: UInt32 = 0xffffff
    public static let successDarkColor: UInt32 = 0xa3a3a3
    public static let disabledDarkColor: UInt32 = 0x737373
    public static let codeKeywordDarkColor: UInt32 = 0xf5f5f5
    public static let codeStringDarkColor: UInt32 = 0xd4d4d4
    public static let codeCommentDarkColor: UInt32 = 0xa3a3a3
    public static let codeNumberDarkColor: UInt32 = 0xbbbbbb
    public static let popupBorderDarkColor: UInt32 = 0x737373
    public static let controlBorderDarkColor: UInt32 = 0x737373
    public static let onAccentDarkColor: UInt32 = 0x171717
    public static let messageSentDarkColor: UInt32 = 0x8cd3ab
    public static let cloudActionDarkColor: UInt32 = 0x8dbfe3
    public static let cloudProgressDarkColor: UInt32 = 0x71a9d0
    public static let lineGapRatio: Double = 0.375
    public static let paragraphGapRatio: Double = 1.0
    public static let listGapRatio: Double = 0.5
    public static let tablePaddingHRatio: Double = 0.75
    public static let tablePaddingVRatio: Double = 0.625
    public static let contentPaddingRatio: Double = 0.75
    public static let radiusRatio: Double = 0.625
}

public enum AppFontFamily: String, CaseIterable, Sendable {
    case system, notoSans, notoSerif, microsoftYaHei, simSun
    public var title: String {
        switch self {
        case .system: return "系统默认"
        case .notoSans: return "黑体（Noto Sans SC）"
        case .notoSerif: return "宋体（Noto Serif SC）"
        case .microsoftYaHei: return "微软雅黑"
        case .simSun: return "宋体（Windows）"
        }
    }
    public var familyName: String {
        switch self {
        case .system: return ""
        case .notoSans: return "Noto Sans SC"
        case .notoSerif: return "Noto Serif SC"
        case .microsoftYaHei: return "Microsoft YaHei"
        case .simSun: return "SimSun"
        }
    }
    public var regularName: String {
        switch self {
        case .system: return ""
        case .notoSans: return "NotoSansSC-Regular"
        case .notoSerif: return "NotoSerifSC-Regular"
        case .microsoftYaHei: return ""
        case .simSun: return ""
        }
    }
    public var mediumName: String {
        switch self {
        case .system: return ""
        case .notoSans: return "NotoSansSC-Medium"
        case .notoSerif: return "NotoSerifSC-Medium"
        case .microsoftYaHei: return ""
        case .simSun: return ""
        }
    }
    public var semiboldName: String {
        switch self {
        case .system: return ""
        case .notoSans: return "NotoSansSC-Medium"
        case .notoSerif: return "NotoSerifSC-SemiBold"
        case .microsoftYaHei: return ""
        case .simSun: return ""
        }
    }
    public var boldName: String {
        switch self {
        case .system: return ""
        case .notoSans: return "NotoSansSC-Bold"
        case .notoSerif: return "NotoSerifSC-Bold"
        case .microsoftYaHei: return ""
        case .simSun: return ""
        }
    }
    public var windowsOnly: Bool { self == .microsoftYaHei || self == .simSun }
}
public enum AppFontFamilyTokens {
    public static let preferenceKey = "maichat.preferences.font-family"
    public static let defaultFamily = AppFontFamily.system
}

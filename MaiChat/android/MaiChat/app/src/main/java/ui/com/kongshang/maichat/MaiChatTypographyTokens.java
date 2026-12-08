// Generated from Presentation/typography.json and appearance.json; run generate-typography.py.
package com.kongshang.maichat;

public final class MaiChatTypographyTokens {
    private MaiChatTypographyTokens() {}
    public static final String STYLE_ID = "classic";
    public static final String STYLE_TITLE = "经典白";
    public static final float POPUP_BORDER_WIDTH = 2f;
    public static final float POPUP_RADIUS = 16f;
    public enum Role {
        BODY(16.000f), DETAIL(14.000f), METADATA(12.000f), HEADING1(22.000f), HEADING2(20.000f), HEADING3(18.000f), TITLE(20.000f), SECTION(18.000f), DISPLAY(28.000f), HERO(32.000f);
        public final float points;
        Role(float points) { this.points = points; }
    }
    public static final String DEFAULT_PRESET = "standard";
    public static float scale(String preset, float systemScale) {
        switch (preset) {
            case "system": return Float.isFinite(systemScale) && systemScale > 0 ? systemScale : 1;
            case "standard": return 1.0f;
            case "large": return 1.125f;
            case "extraLarge": return 1.25f;
            default: return 1;
        }
    }
    public static float headingRatio(int level) {
        return level == 1 ? 1.375f : level == 2 ? 1.25f : level == 3 ? 1.125f : 1f;
    }
    public static final int TEXT_COLOR = 0xff171717;
    public static final int SECONDARY_COLOR = 0xff737373;
    public static final int LINK_COLOR = 0xff0066cc;
    public static final int HEADING_COLOR = 0xff111111;
    public static final int CODE_COLOR = 0xff262626;
    public static final int CODEBACKGROUND_COLOR = 0xfff5f5f5;
    public static final int INLINECODEBACKGROUND_COLOR = 0xfff0f0f0;
    public static final int TABLEHEADER_COLOR = 0xffededed;
    public static final int TABLEALTERNATE_COLOR = 0xfffafafa;
    public static final int BORDER_COLOR = 0xffdedede;
    public static final int QUOTETEXT_COLOR = 0xff525252;
    public static final int QUOTEBACKGROUND_COLOR = 0xfff5f5f5;
    public static final int QUOTEACCENT_COLOR = 0xff737373;
    public static final int PAGE_COLOR = 0xfffafafa;
    public static final int GROUPEDPAGE_COLOR = 0xfff5f5f5;
    public static final int PANEL_COLOR = 0xffffffff;
    public static final int INCOMINGBUBBLE_COLOR = 0xfffafafa;
    public static final int OUTGOINGBUBBLE_COLOR = 0xfff0f0f0;
    public static final int BLUESOFT_COLOR = 0xffededed;
    public static final int GREENSOFT_COLOR = 0xfff2f2f2;
    public static final int PURPLESOFT_COLOR = 0xffededed;
    public static final int CONTACTSOFT_COLOR = 0xfff0f0f0;
    public static final int PROFILESOFT_COLOR = 0xffededed;
    public static final int NOTE_COLOR = 0xff525252;
    public static final int TIP_COLOR = 0xff525252;
    public static final int IMPORTANT_COLOR = 0xff262626;
    public static final int WARNING_COLOR = 0xffc62828;
    public static final int CAUTION_COLOR = 0xffc62828;
    public static final int ACCENT_COLOR = 0xff171717;
    public static final int ACCENTSOFT_COLOR = 0xffededed;
    public static final int DANGER_COLOR = 0xffc62828;
    public static final int DANGERSOFT_COLOR = 0xfffff1f1;
    public static final int FOCUS_COLOR = 0xff525252;
    public static final int SELECTION_COLOR = 0xffdedede;
    public static final int SELECTIONTEXT_COLOR = 0xff111111;
    public static final int SUCCESS_COLOR = 0xff525252;
    public static final int DISABLED_COLOR = 0xffa3a3a3;
    public static final int CODEKEYWORD_COLOR = 0xff171717;
    public static final int CODESTRING_COLOR = 0xff525252;
    public static final int CODECOMMENT_COLOR = 0xff737373;
    public static final int CODENUMBER_COLOR = 0xff404040;
    public static final int POPUPBORDER_COLOR = 0xff929292;
    public static final int CONTROLBORDER_COLOR = 0xffb3b3b3;
    public static final int ONACCENT_COLOR = 0xffffffff;
    public static final int MESSAGESENT_COLOR = 0xff69b98b;
    public static final int CLOUDACTION_COLOR = 0xff397aaf;
    public static final int CLOUDPROGRESS_COLOR = 0xff80b9df;
    public static final int TEXT_DARK_COLOR = 0xfff5f5f5;
    public static final int SECONDARY_DARK_COLOR = 0xffa3a3a3;
    public static final int LINK_DARK_COLOR = 0xff66b3ff;
    public static final int HEADING_DARK_COLOR = 0xfffafafa;
    public static final int CODE_DARK_COLOR = 0xffe5e5e5;
    public static final int CODEBACKGROUND_DARK_COLOR = 0xff242424;
    public static final int INLINECODEBACKGROUND_DARK_COLOR = 0xff2a2a2a;
    public static final int TABLEHEADER_DARK_COLOR = 0xff2c2c2c;
    public static final int TABLEALTERNATE_DARK_COLOR = 0xff1f1f1f;
    public static final int BORDER_DARK_COLOR = 0xff404040;
    public static final int QUOTETEXT_DARK_COLOR = 0xffd4d4d4;
    public static final int QUOTEBACKGROUND_DARK_COLOR = 0xff232323;
    public static final int QUOTEACCENT_DARK_COLOR = 0xffa3a3a3;
    public static final int PAGE_DARK_COLOR = 0xff111111;
    public static final int GROUPEDPAGE_DARK_COLOR = 0xff0a0a0a;
    public static final int PANEL_DARK_COLOR = 0xff1c1c1c;
    public static final int INCOMINGBUBBLE_DARK_COLOR = 0xff222222;
    public static final int OUTGOINGBUBBLE_DARK_COLOR = 0xff303030;
    public static final int BLUESOFT_DARK_COLOR = 0xff2a2a2a;
    public static final int GREENSOFT_DARK_COLOR = 0xff242424;
    public static final int PURPLESOFT_DARK_COLOR = 0xff2a2a2a;
    public static final int CONTACTSOFT_DARK_COLOR = 0xff262626;
    public static final int PROFILESOFT_DARK_COLOR = 0xff2a2a2a;
    public static final int NOTE_DARK_COLOR = 0xffb4b4b4;
    public static final int TIP_DARK_COLOR = 0xffb4b4b4;
    public static final int IMPORTANT_DARK_COLOR = 0xffe5e5e5;
    public static final int WARNING_DARK_COLOR = 0xffff8080;
    public static final int CAUTION_DARK_COLOR = 0xffff8080;
    public static final int ACCENT_DARK_COLOR = 0xfff5f5f5;
    public static final int ACCENTSOFT_DARK_COLOR = 0xff303030;
    public static final int DANGER_DARK_COLOR = 0xffff8080;
    public static final int DANGERSOFT_DARK_COLOR = 0xff382020;
    public static final int FOCUS_DARK_COLOR = 0xffbbbbbb;
    public static final int SELECTION_DARK_COLOR = 0xff454545;
    public static final int SELECTIONTEXT_DARK_COLOR = 0xffffffff;
    public static final int SUCCESS_DARK_COLOR = 0xffa3a3a3;
    public static final int DISABLED_DARK_COLOR = 0xff737373;
    public static final int CODEKEYWORD_DARK_COLOR = 0xfff5f5f5;
    public static final int CODESTRING_DARK_COLOR = 0xffd4d4d4;
    public static final int CODECOMMENT_DARK_COLOR = 0xffa3a3a3;
    public static final int CODENUMBER_DARK_COLOR = 0xffbbbbbb;
    public static final int POPUPBORDER_DARK_COLOR = 0xff737373;
    public static final int CONTROLBORDER_DARK_COLOR = 0xff737373;
    public static final int ONACCENT_DARK_COLOR = 0xff171717;
    public static final int MESSAGESENT_DARK_COLOR = 0xff8cd3ab;
    public static final int CLOUDACTION_DARK_COLOR = 0xff8dbfe3;
    public static final int CLOUDPROGRESS_DARK_COLOR = 0xff71a9d0;
    public static final float LINEGAP_RATIO = 0.375f;
    public static final float PARAGRAPHGAP_RATIO = 1.0f;
    public static final float LISTGAP_RATIO = 0.5f;
    public static final float TABLEPADDINGH_RATIO = 0.75f;
    public static final float TABLEPADDINGV_RATIO = 0.625f;
    public static final float CONTENTPADDING_RATIO = 0.75f;
    public static final float RADIUS_RATIO = 0.625f;
}

final class MaiChatFontFamilyTokens {
    private MaiChatFontFamilyTokens() {}
    static final String PREFERENCE_KEY = "maichat.preferences.font-family";
    enum Family {
        SYSTEM("system", "系统默认", "", "", "", "", "", false),
        NOTOSANS("notoSans", "黑体（Noto Sans SC）", "Noto Sans SC", "NotoSansSC-Regular", "NotoSansSC-Medium", "NotoSansSC-Medium", "NotoSansSC-Bold", false),
        NOTOSERIF("notoSerif", "宋体（Noto Serif SC）", "Noto Serif SC", "NotoSerifSC-Regular", "NotoSerifSC-Medium", "NotoSerifSC-SemiBold", "NotoSerifSC-Bold", false),
        MICROSOFTYAHEI("microsoftYaHei", "微软雅黑", "Microsoft YaHei", "", "", "", "", true),
        SIMSUN("simSun", "宋体（Windows）", "SimSun", "", "", "", "", true);
        final String id, title, family, regular, medium, semibold, bold;
        final boolean windowsOnly;
        Family(String id, String title, String family, String regular, String medium, String semibold, String bold, boolean windowsOnly) {
            this.id = id; this.title = title; this.family = family; this.regular = regular; this.medium = medium; this.semibold = semibold; this.bold = bold; this.windowsOnly = windowsOnly;
        }
        static Family fromId(String id) { for (Family family : values()) if (family.id.equals(id)) return family; return SYSTEM; }
    }
}

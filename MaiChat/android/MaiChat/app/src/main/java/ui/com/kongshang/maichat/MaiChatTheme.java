// 文件作用：Android 跨页面复用的界面组件；MaiChatTheme 负责界面颜色和视觉令牌，本文件给出其实现。
// 主要入口：dp、rounded、gradientAvatar、text。
package com.kongshang.maichat;

import android.content.Context;
import android.graphics.Color;
import android.graphics.Typeface;
import android.graphics.drawable.GradientDrawable;
import android.view.Gravity;
import android.widget.TextView;

public final class MaiChatTheme {
    // Shared semantic colors: normal actions are neutral; danger and alerts use red.
    public static int PAGE = MaiChatTypographyTokens.PAGE_COLOR;
    public static int GROUPED_PAGE = MaiChatTypographyTokens.GROUPEDPAGE_COLOR;
    public static int PANEL = MaiChatTypographyTokens.PANEL_COLOR;
    public static int BORDER = MaiChatTypographyTokens.BORDER_COLOR;
    public static int TEXT = MaiChatTypographyTokens.TEXT_COLOR;
    public static int SECONDARY = MaiChatTypographyTokens.SECONDARY_COLOR;
    public static int ACCENT = MaiChatTypographyTokens.ACCENT_COLOR;
    public static int ACCENT_SOFT = MaiChatTypographyTokens.ACCENTSOFT_COLOR;
    public static int LINK = MaiChatTypographyTokens.LINK_COLOR;
    public static int DANGER = MaiChatTypographyTokens.DANGER_COLOR;
    public static int DANGER_SOFT = MaiChatTypographyTokens.DANGERSOFT_COLOR;
    public static int SUCCESS = MaiChatTypographyTokens.SUCCESS_COLOR;
    // Delivery receipts are a dedicated user-selected accent, not generic success UI.
    public static int MESSAGE_SENT = MaiChatTypographyTokens.MESSAGESENT_COLOR;
    public static int DISABLED = MaiChatTypographyTokens.DISABLED_COLOR;
    public static int SELECTION = MaiChatTypographyTokens.SELECTION_COLOR;
    public static int POPUP_BORDER = MaiChatTypographyTokens.POPUPBORDER_COLOR;
    public static int CONTROL_BORDER = MaiChatTypographyTokens.CONTROLBORDER_COLOR;
    public static int ON_ACCENT = MaiChatTypographyTokens.ONACCENT_COLOR;

    private static boolean dark;
    public static boolean isDark() { return dark; }
    public static void configure(Context context) {
        dark = (context.getResources().getConfiguration().uiMode
            & android.content.res.Configuration.UI_MODE_NIGHT_MASK)
            == android.content.res.Configuration.UI_MODE_NIGHT_YES;
        PAGE = dark ? MaiChatTypographyTokens.PAGE_DARK_COLOR : MaiChatTypographyTokens.PAGE_COLOR;
        GROUPED_PAGE = dark ? MaiChatTypographyTokens.GROUPEDPAGE_DARK_COLOR : MaiChatTypographyTokens.GROUPEDPAGE_COLOR;
        PANEL = dark ? MaiChatTypographyTokens.PANEL_DARK_COLOR : MaiChatTypographyTokens.PANEL_COLOR;
        BORDER = dark ? MaiChatTypographyTokens.BORDER_DARK_COLOR : MaiChatTypographyTokens.BORDER_COLOR;
        TEXT = dark ? MaiChatTypographyTokens.TEXT_DARK_COLOR : MaiChatTypographyTokens.TEXT_COLOR;
        SECONDARY = dark ? MaiChatTypographyTokens.SECONDARY_DARK_COLOR : MaiChatTypographyTokens.SECONDARY_COLOR;
        ACCENT = dark ? MaiChatTypographyTokens.ACCENT_DARK_COLOR : MaiChatTypographyTokens.ACCENT_COLOR;
        ACCENT_SOFT = dark ? MaiChatTypographyTokens.ACCENTSOFT_DARK_COLOR : MaiChatTypographyTokens.ACCENTSOFT_COLOR;
        LINK = dark ? MaiChatTypographyTokens.LINK_DARK_COLOR : MaiChatTypographyTokens.LINK_COLOR;
        DANGER = dark ? MaiChatTypographyTokens.DANGER_DARK_COLOR : MaiChatTypographyTokens.DANGER_COLOR;
        DANGER_SOFT = dark ? MaiChatTypographyTokens.DANGERSOFT_DARK_COLOR : MaiChatTypographyTokens.DANGERSOFT_COLOR;
        SUCCESS = dark ? MaiChatTypographyTokens.SUCCESS_DARK_COLOR : MaiChatTypographyTokens.SUCCESS_COLOR;
        MESSAGE_SENT = dark ? MaiChatTypographyTokens.MESSAGESENT_DARK_COLOR : MaiChatTypographyTokens.MESSAGESENT_COLOR;
        DISABLED = dark ? MaiChatTypographyTokens.DISABLED_DARK_COLOR : MaiChatTypographyTokens.DISABLED_COLOR;
        SELECTION = dark ? MaiChatTypographyTokens.SELECTION_DARK_COLOR : MaiChatTypographyTokens.SELECTION_COLOR;
        POPUP_BORDER = dark ? MaiChatTypographyTokens.POPUPBORDER_DARK_COLOR : MaiChatTypographyTokens.POPUPBORDER_COLOR;
        CONTROL_BORDER = dark ? MaiChatTypographyTokens.CONTROLBORDER_DARK_COLOR : MaiChatTypographyTokens.CONTROLBORDER_COLOR;
        ON_ACCENT = dark ? MaiChatTypographyTokens.ONACCENT_DARK_COLOR : MaiChatTypographyTokens.ONACCENT_COLOR;
    }

    private MaiChatTheme() {
    }

    public static int dp(Context context, float value) {
        return Math.round(value * context.getResources().getDisplayMetrics().density);
    }

    public static GradientDrawable rounded(int color, float radiusDp, Context context) {
        GradientDrawable drawable = new GradientDrawable();
        drawable.setColor(color);
        drawable.setCornerRadius(dp(context, radiusDp));
        return drawable;
    }

    public static GradientDrawable bordered(
        int fill,
        int stroke,
        float radiusDp,
        Context context
    ) {
        GradientDrawable drawable = rounded(fill, radiusDp, context);
        // Controls need an edge distinct from the subtle separators used inside lists.
        drawable.setStroke(dp(context, 1.5f), stroke == BORDER ? CONTROL_BORDER : stroke);
        return drawable;
    }

    /** Shared contour for app-owned dialogs, sheets and popup shells. */
    public static GradientDrawable popup(float radiusDp, Context context) {
        return popup(PANEL, POPUP_BORDER, radiusDp, context);
    }

    /** Preserve each shell's classic radius and padding while applying the compiled style.
     * The shared 2-unit contour corresponds to the existing 1.5dp mobile contour. */
    public static GradientDrawable popup(int fill, int stroke, float radiusDp, Context context) {
        GradientDrawable drawable = rounded(fill, popupRadius(radiusDp), context);
        drawable.setStroke(dp(context, MaiChatTypographyTokens.POPUP_BORDER_WIDTH * .75f), stroke);
        return drawable;
    }

    public static float popupRadius(float classicRadiusDp) {
        return classicRadiusDp * MaiChatTypographyTokens.POPUP_RADIUS / 16f;
    }

    /** Generated account placeholders are neutral; downloaded avatar pixels never enter here. */
    public static GradientDrawable gradientAvatar(boolean outgoing, Context context) {
        int[] colors = outgoing
            ? new int[]{Color.rgb(115, 115, 115), Color.rgb(38, 38, 38)}
            : new int[]{Color.rgb(163, 163, 163), Color.rgb(64, 64, 64)};
        GradientDrawable drawable = new GradientDrawable(
            GradientDrawable.Orientation.TL_BR,
            colors
        );
        drawable.setCornerRadius(dp(context, 10));
        return drawable;
    }

    public static TextView text(Context context, String value, MaiChatTypographyTokens.Role role, int color) {
        TextView view = new TextView(context);
        view.setText(value);
        MaiChatTypography.apply(view, role);
        view.setTextColor(color);
        view.setGravity(Gravity.CENTER_VERTICAL);
        view.setIncludeFontPadding(false);
        return view;
    }

    public static TextView label(Context context, String value, MaiChatTypographyTokens.Role role, int color) {
        TextView view = text(context, value, role, color);
        if (role.points > MaiChatTypographyTokens.Role.BODY.points) view.setTypeface(MaiChatTypography.semibold());
        return view;
    }

    /** Physical icon glyphs keep their geometry when the user's text preference changes. */
    public static TextView symbol(Context context, String value, float points, int color) {
        TextView view = new TextView(context); view.setText(value);
        view.setTextSize(android.util.TypedValue.COMPLEX_UNIT_PX, dp(context, points));
        view.setTextColor(color); view.setGravity(Gravity.CENTER_VERTICAL);
        view.setIncludeFontPadding(false); return view;
    }

}

// 文件作用：创作中心与普通 IM 共用的工具卡片视觉；只设置原生视图和文本绘制，不读取或执行工具。
package com.kongshang.maichat;

import android.content.Context;
import android.graphics.Canvas;
import android.graphics.Paint;
import android.graphics.Typeface;
import android.text.SpannableString;
import android.text.Spanned;
import android.text.TextUtils;
import android.text.style.RelativeSizeSpan;
import android.text.style.ReplacementSpan;
import android.view.Gravity;
import android.view.View;
import android.widget.LinearLayout;
import android.widget.TextView;

/** Shares the creator's native presentation without sharing either entry's tool state. */
final class ToolCallPresentation {
    private ToolCallPresentation() { }

    static TextView groupSummary(Context context) {
        TextView view = MaiChatTheme.text(context, "", MaiChatTypographyTokens.Role.METADATA, MaiChatTheme.SECONDARY);
        applyGroupSummary(view);
        return view;
    }

    static void applyGroupSummary(TextView view) {
        MaiChatTypography.apply(view, MaiChatTypographyTokens.Role.METADATA);
        view.setTextColor(MaiChatTheme.SECONDARY);
        disclosure(view);
        // Tool surfaces replace the normal message bubble padding.
        int inset = dp(view.getContext(), 13);
        view.setPadding(inset, dp(view.getContext(), 4), inset, dp(view.getContext(), 4));
    }

    static LinearLayout.LayoutParams groupSummaryLayout(Context context) {
        return layout(context, 4);
    }

    static void applyCard(View view) {
        Context context = view.getContext();
        view.setPadding(dp(context, 13), dp(context, 6), dp(context, 13), dp(context, 10));
        view.setBackground(MaiChatTheme.bordered(MaiChatTheme.PANEL, MaiChatTheme.BORDER, 14, context));
    }

    static LinearLayout.LayoutParams cardLayout(Context context) {
        return layout(context, 8);
    }

    static void applyTitle(TextView view) {
        MaiChatTypography.apply(view, MaiChatTypographyTokens.Role.DETAIL);
        view.setTextColor(MaiChatTheme.TEXT);
        disclosure(view);
        view.setGravity(Gravity.CENTER_VERTICAL);
        view.setPadding(0, 0, 0, 0);
    }

    static LinearLayout.LayoutParams contentLayout(Context context) {
        return layout(context, 4);
    }

    static void applyDetail(TextView view) {
        applyDetailText(view);
        applyDetailContainer(view);
    }

    static void applyDetailText(TextView view) {
        MaiChatTypography.apply(view, MaiChatTypographyTokens.Role.DETAIL);
        view.setTextColor(MaiChatTheme.TEXT);
        view.setTypeface(Typeface.MONOSPACE);
        view.setTextIsSelectable(true);
    }

    static void applyDetailContainer(View view) {
        Context context = view.getContext();
        view.setPadding(dp(context, 12), dp(context, 10), dp(context, 12), dp(context, 10));
        view.setBackground(MaiChatTheme.bordered(MaiChatTheme.ACCENT_SOFT, MaiChatTheme.BORDER, 10, context));
    }

    // Styling preserves the original characters, so copying and accessible titles
    // remain owned by their entry while the disclosure and badge draw identically.
    static CharSequence disclosureText(String value) {
        SpannableString styled = new SpannableString(value);
        if (!value.isEmpty()) styled.setSpan(new RelativeSizeSpan(1.8f), value.length() - 1, value.length(),
            Spanned.SPAN_EXCLUSIVE_EXCLUSIVE);
        return styled;
    }

    static CharSequence cardText(Context context, String value, String status, String state) {
        SpannableString styled = new SpannableString(disclosureText(value));
        boolean failed = state.equals("error"), completed = state.equals("completed");
        int fill = failed ? MaiChatTheme.DANGER_SOFT : MaiChatTheme.ACCENT_SOFT;
        int ink = failed ? MaiChatTheme.DANGER : completed ? MaiChatTheme.SUCCESS : MaiChatTheme.LINK;
        if (!status.isEmpty()) styled.setSpan(new ToolStatusBadge(fill, ink, dp(context, 8), dp(context, 3), dp(context, 8)),
            0, status.length(), Spanned.SPAN_EXCLUSIVE_EXCLUSIVE);
        return styled;
    }

    private static void disclosure(TextView view) {
        view.setSingleLine(true);
        view.setEllipsize(TextUtils.TruncateAt.MIDDLE);
        view.setMinHeight(dp(view.getContext(), 44));
        view.setFocusable(true);
        view.setClickable(true);
    }

    private static LinearLayout.LayoutParams layout(Context context, int bottomMargin) {
        LinearLayout.LayoutParams params = new LinearLayout.LayoutParams(-1, -2);
        params.bottomMargin = dp(context, bottomMargin);
        return params;
    }

    private static int dp(Context context, int value) { return MaiChatTheme.dp(context, value); }

    private static final class ToolStatusBadge extends ReplacementSpan {
        private final int fill, ink, horizontal, vertical, radius;
        ToolStatusBadge(int fill, int ink, int horizontal, int vertical, int radius) {
            this.fill = fill; this.ink = ink; this.horizontal = horizontal;
            this.vertical = vertical; this.radius = radius;
        }
        @Override public int getSize(Paint paint, CharSequence text, int start, int end, Paint.FontMetricsInt metrics) {
            if (metrics != null) {
                paint.getFontMetricsInt(metrics);
                metrics.ascent -= vertical; metrics.top -= vertical;
                metrics.descent += vertical; metrics.bottom += vertical;
            }
            return (int) Math.ceil(paint.measureText(text, start, end)) + horizontal * 2;
        }
        @Override public void draw(Canvas canvas, CharSequence text, int start, int end,
                                   float x, int top, int y, int bottom, Paint paint) {
            int oldColor = paint.getColor();
            Paint.FontMetrics metrics = paint.getFontMetrics();
            float width = paint.measureText(text, start, end) + horizontal * 2;
            paint.setColor(fill);
            canvas.drawRoundRect(x, y + metrics.ascent - vertical, x + width,
                y + metrics.descent + vertical, radius, radius, paint);
            paint.setColor(ink);
            canvas.drawText(text, start, end, x + horizontal, y, paint);
            paint.setColor(oldColor);
        }
    }
}

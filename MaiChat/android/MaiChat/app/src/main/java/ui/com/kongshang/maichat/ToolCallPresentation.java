// 文件作用：创作中心与普通 IM 共用的工具卡片视觉；只设置原生视图和文本绘制，不读取或执行工具。
package com.kongshang.maichat;

import android.content.Context;
import android.graphics.Canvas;
import android.graphics.Paint;
import android.graphics.Typeface;
import android.graphics.drawable.Drawable;
import android.text.TextUtils;
import android.view.Gravity;
import android.view.View;
import android.widget.LinearLayout;
import android.widget.TextView;

/** Shares the creator's native presentation without sharing either entry's tool state. */
final class ToolCallPresentation {
    private ToolCallPresentation() { }

    static TextView groupSummary(Context context) {
        TextView view = MaiChatTheme.text(context, "", MaiChatTypographyTokens.Role.DETAIL, MaiChatTheme.SECONDARY);
        applyGroupSummary(view);
        return view;
    }

    static void applyGroupSummary(TextView view) {
        MaiChatTypography.apply(view, MaiChatTypographyTokens.Role.DETAIL);
        view.setTextColor(MaiChatTheme.SECONDARY);
        disclosure(view);
        // Tool surfaces replace the normal message bubble padding.
        int inset = dp(view.getContext(), 13);
        view.setPadding(inset, 0, inset, 0);
    }

    static LinearLayout.LayoutParams groupSummaryLayout(Context context) {
        return layout(context, 4);
    }

    static void applyCard(View view) {
        Context context = view.getContext();
        view.setPadding(dp(context, 13), 0, dp(context, 13), 0);
        view.setBackground(null);
    }

    static LinearLayout.LayoutParams cardLayout(Context context) {
        return layout(context, 8);
    }

    static void applyTitle(TextView view) {
        MaiChatTypography.apply(view, MaiChatTypographyTokens.Role.DETAIL);
        view.setTextColor(MaiChatTheme.TEXT);
        disclosure(view);
        view.setTypeface(MaiChatTypography.semibold());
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

    // Reserve the trailing width outside the ellipsized text. Neither a
    // long tool name nor a narrow split pane can obscure its status or arrow.
    static void bind(TextView view, String title, String status, String phase, boolean expanded) {
        String name = !status.isEmpty() && title.startsWith(status + " ")
            ? title.substring(status.length() + 1) : title;
        view.setText(name);
        view.setCompoundDrawablesRelative(null, null,
            new Indicator(view.getContext(), status, phase, expanded), null);
        view.setContentDescription(title + (expanded ? "，收起详情" : "，展开详情"));
    }

    private static void disclosure(TextView view) {
        view.setSingleLine(true);
        view.setEllipsize(TextUtils.TruncateAt.END);
        view.setGravity(Gravity.START | Gravity.CENTER_VERTICAL);
        view.setCompoundDrawablePadding(dp(view.getContext(), 8));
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

    static final class Indicator extends Drawable {
        final boolean expanded;
        final String status;
        final int ink, fill;
        private final Paint paint = new Paint(Paint.ANTI_ALIAS_FLAG);
        private final float scale;
        private final int badgeWidth, badgeHeight;

        Indicator(Context context, String status, String phase, boolean expanded) {
            this.expanded = expanded;
            this.status = status;
            ink = "error".equals(phase) || "failed".equals(phase) || "pending".equals(phase)
                ? MaiChatTheme.DANGER : "running".equals(phase) ? MaiChatTheme.LINK
                : "completed".equals(phase) ? MaiChatTheme.SUCCESS : MaiChatTheme.SECONDARY;
            fill = androidx.core.graphics.ColorUtils.setAlphaComponent(ink, 26);
            scale = context.getResources().getDisplayMetrics().density;
            paint.setTextSize(MaiChatTypography.pixels(context, MaiChatTypographyTokens.Role.METADATA));
            paint.setTypeface(MaiChatTypography.semibold());
            badgeWidth = status.isEmpty() ? 0 : (int) Math.ceil(paint.measureText(status)) + dp(context, 16);
            badgeHeight = (int) Math.ceil(paint.descent() - paint.ascent()) + dp(context, 8);
            setBounds(0, 0, badgeWidth + dp(context, status.isEmpty() ? 24 : 32),
                Math.max(dp(context, 24), badgeHeight));
        }

        @Override public void draw(Canvas canvas) {
            int saved = canvas.save();
            canvas.translate(getBounds().left, getBounds().exactCenterY());
            if (!status.isEmpty()) {
                float r = badgeHeight / 2f;
                paint.setStyle(Paint.Style.FILL);
                paint.setColor(fill);
                canvas.drawRoundRect(0, -r, badgeWidth, r, r, r, paint);
                paint.setColor(ink);
                canvas.drawText(status, 8 * scale, -(paint.ascent() + paint.descent()) / 2, paint);
            }
            canvas.translate(getBounds().width() - 12 * scale, 0);
            if (expanded) canvas.rotate(90);
            paint.setStrokeCap(Paint.Cap.ROUND);
            paint.setStrokeWidth(2.3f * scale);
            paint.setColor(MaiChatTheme.SECONDARY);
            canvas.drawLine(-3 * scale, -6 * scale, 3 * scale, 0, paint);
            canvas.drawLine(-3 * scale, 6 * scale, 3 * scale, 0, paint);
            canvas.restoreToCount(saved);
        }

        @Override public int getOpacity() { return android.graphics.PixelFormat.TRANSLUCENT; }
        @Override public void setAlpha(int alpha) { paint.setAlpha(alpha); }
        @Override public void setColorFilter(android.graphics.ColorFilter filter) { paint.setColorFilter(filter); }
    }
}

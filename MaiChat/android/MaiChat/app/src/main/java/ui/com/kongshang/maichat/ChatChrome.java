package com.kongshang.maichat;

import android.content.Context;
import android.graphics.Color;
import android.graphics.drawable.ColorDrawable;
import android.text.TextUtils;
import android.view.Gravity;
import android.view.View;
import android.widget.FrameLayout;
import android.widget.LinearLayout;
import android.widget.TextView;

// Ordinary and workstation chats share the actual header, icons and editor.
// Callers own drafts and actions, never each other's account or transport.
final class ChatChrome {
    private final Context context;
    ChatChrome(Context context) { this.context = context; }
    private int dp(float n) { return Math.round(n * context.getResources().getDisplayMetrics().density); }

    android.graphics.drawable.Drawable barSurface(boolean topEdge) {
        android.graphics.drawable.LayerDrawable result = new android.graphics.drawable.LayerDrawable(
            new android.graphics.drawable.Drawable[] {
                new android.graphics.drawable.ColorDrawable(MaiChatTheme.PAGE),
                new android.graphics.drawable.ColorDrawable(
                    androidx.core.graphics.ColorUtils.setAlphaComponent(MaiChatTheme.TEXT, 26))
            });
        result.setLayerHeight(1, Math.max(1, dp(.5f)));
        result.setLayerGravity(1, Gravity.FILL_HORIZONTAL | (topEdge ? Gravity.TOP : Gravity.BOTTOM));
        return result;
    }

    View symbolButton(
        MaiChatSymbolView.Symbol symbol,
        int color,
        int iconSizeDp,
        int backgroundColor,
        int cornerRadiusDp
    ) {
        FrameLayout button = new FrameLayout(context);
        button.setClickable(true);
        button.setFocusable(true);
        button.setBackground(
            cornerRadiusDp > 0
                ? MaiChatTheme.rounded(backgroundColor, cornerRadiusDp, context)
                : new ColorDrawable(backgroundColor)
        );
        MaiChatSymbolView icon = new MaiChatSymbolView(context, symbol);
        icon.setSymbolColor(color);
        button.addView(
            icon,
            new FrameLayout.LayoutParams(dp(iconSizeDp), dp(iconSizeDp), Gravity.CENTER)
        );
        return button;
    }

    TextView chatTitle(String name) {
        TextView title = MaiChatTheme.label(context, name, MaiChatTypographyTokens.Role.BODY, MaiChatTheme.TEXT);
        title.setTextSize(15);
        title.setTypeface(MaiChatTypography.semibold());
        title.setSingleLine(true);
        title.setEllipsize(TextUtils.TruncateAt.MIDDLE);
        title.setGravity(Gravity.CENTER);
        return title;
    }

    LinearLayout chatHeader(TextView title, Runnable navigateBack) {
        LinearLayout header = new LinearLayout(context);
        header.setOrientation(LinearLayout.HORIZONTAL);
        header.setGravity(Gravity.CENTER_VERTICAL);
        header.setPadding(dp(8), dp(5), dp(8), dp(5));
        header.setBackground(barSurface(false));

        View back = symbolButton(
            MaiChatSymbolView.Symbol.CHEVRON_LEFT,
            MaiChatTheme.TEXT,
            24,
            Color.TRANSPARENT,
            0
        );
        back.setContentDescription("返回会话列表");
        MaiNavigationIcons.apply(back);
        back.setOnClickListener(view -> navigateBack.run());
        header.addView(back, new LinearLayout.LayoutParams(dp(44), dp(44)));
        header.addView(title, new LinearLayout.LayoutParams(0, dp(44), 1));
        return header;
    }

    View voiceModeButton(boolean voiceMode) {
        View voiceToggle = symbolButton(
            voiceMode ? MaiChatSymbolView.Symbol.KEYBOARD : MaiChatSymbolView.Symbol.SPEAKER,
            MaiChatTheme.TEXT,
            22,
            MaiChatTheme.ACCENT_SOFT,
            22
        );
        // Reuse the outline glyph; only its drawing changes, not the 44dp hit target.
        voiceToggle.setBackground(ChatComposerStyle.circle(context, MaiChatTheme.ACCENT_SOFT, true));
        voiceToggle.setContentDescription(voiceMode ? "切换键盘" : "切换语音");
        return voiceToggle;
    }

    GrowingMessageEditText chatEditor(String draftText) {
        GrowingMessageEditText messageInput = new GrowingMessageEditText(context);
        messageInput.setText(draftText);
        messageInput.setSelection(messageInput.length());
        messageInput.setHint("可按住 转文字");
        messageInput.setContentDescription("消息输入框，可按住转文字");
        MaiChatTypography.apply(messageInput, MaiChatTypographyTokens.Role.BODY);
        ChatComposerStyle.editor(messageInput);
        messageInput.setTextColor(MaiChatTheme.TEXT);
        messageInput.setHintTextColor(MaiChatTheme.SECONDARY);
        return messageInput;
    }

    View attachmentToggle() {
        View plus = symbolButton(MaiChatSymbolView.Symbol.PLUS, MaiChatTheme.TEXT, 19,
            MaiChatTheme.PANEL, 22);
        plus.setBackground(ChatComposerStyle.circle(context, MaiChatTheme.PANEL, true));
        plus.setContentDescription("添加附件");
        return plus;
    }

}

// Shared IM action menu surface used by both message source adapters.
// Clipboard/SDK/media execution remains in the existing scoped host, allowing an
// owned test host to capture exact action strings without touching the clipboard.
package com.kongshang.maichat;

import android.app.Activity;
import android.app.Dialog;
import android.graphics.Color;
import android.graphics.drawable.ColorDrawable;
import android.view.Gravity;
import android.view.View;
import android.view.ViewGroup;
import android.view.Window;
import android.widget.LinearLayout;
import android.widget.TextView;

final class MessageActionMenu implements AutoCloseable {
    private final Activity activity;
    private Dialog dialog;
    private View anchor;
    private MessagePresentation.Binding binding;
    private MessageRowActions actions;
    private final View.OnAttachStateChangeListener lifetime = new View.OnAttachStateChangeListener() {
        @Override public void onViewAttachedToWindow(View view) { }
        @Override public void onViewDetachedFromWindow(View view) { close(); }
    };
    MessageActionMenu(Activity activity) { this.activity = activity; }

    void show(View anchor, MessagePresentation value, MessagePresentation.Binding binding,
              String targetBlockKey, MessageRowActions actions) {
        close();
        if (!anchor.isAttachedToWindow() || !actions.current(binding)) return;
        this.anchor = anchor; this.binding = binding; this.actions = actions;
        anchor.addOnAttachStateChangeListener(lifetime);
        Dialog shown = new Dialog(activity);
        dialog = shown;
        LinearLayout card = new LinearLayout(activity);
        card.setOrientation(LinearLayout.VERTICAL);
        card.setPadding(dp(12), dp(12), dp(12), dp(12));
        card.setBackground(MaiChatTheme.popup(14, activity));
        add(card, value, binding, targetBlockKey, actions, MessagePresentation.Action.QUOTE, "引用回复");
        add(card, value, binding, targetBlockKey, actions, MessagePresentation.Action.FORWARD, "转发");
        add(card, value, binding, targetBlockKey, actions, MessagePresentation.Action.COPY_BODY, "复制消息内容");
        add(card, value, binding, targetBlockKey, actions, MessagePresentation.Action.COPY_INFO, "复制完整信息");
        if (value.enabled(MessagePresentation.Action.RECALL))
            add(card, value, binding, targetBlockKey, actions, MessagePresentation.Action.RECALL, "撤回");
        if (value.actions.containsKey(MessagePresentation.Action.SAVE_MEDIA))
            add(card, value, binding, targetBlockKey, actions, MessagePresentation.Action.SAVE_MEDIA, "保存到相册");
        if (value.actions.containsKey(MessagePresentation.Action.SHARE_MEDIA))
            add(card, value, binding, targetBlockKey, actions, MessagePresentation.Action.SHARE_MEDIA, "分享媒体");
        shown.setContentView(card);
        shown.setOnDismissListener(ignored -> {
            if (dialog == shown) release();
        });
        shown.show();
        Window window = shown.getWindow();
        if (window != null) {
            window.setBackgroundDrawable(new ColorDrawable(Color.TRANSPARENT));
            window.setLayout(dp(260), ViewGroup.LayoutParams.WRAP_CONTENT);
        }
    }

    private void add(LinearLayout card, MessagePresentation value, MessagePresentation.Binding binding,
                     String blockKey, MessageRowActions actions, MessagePresentation.Action action, String title) {
        TextView button = MaiChatTheme.text(activity, title, MaiChatTypographyTokens.Role.DETAIL, MaiChatTheme.TEXT);
        button.setGravity(Gravity.CENTER);
        button.setBackground(MaiChatTheme.rounded(MaiChatTheme.PAGE, 9, activity));
        button.setEnabled(value.enabled(action));
        button.setAlpha(button.isEnabled() ? 1f : .45f);
        button.setOnClickListener(ignored -> {
            boolean current = this.binding == binding && this.anchor != null
                && this.anchor.isAttachedToWindow() && actions.current(binding);
            close();
            if (current && value.enabled(action)) actions.perform(action, value, binding, blockKey);
        });
        card.addView(button, new LinearLayout.LayoutParams(-1, dp(46)));
    }

    // Call from owner/account/rebind lifecycle as well as the anchor detach hook.
    void dismissIfStale() {
        if (dialog != null && (anchor == null || !anchor.isAttachedToWindow() || !actions.current(binding))) close();
    }
    @Override public void close() {
        Dialog previous = dialog;
        release();
        if (previous != null) previous.dismiss();
    }
    private void release() {
        if (anchor != null) anchor.removeOnAttachStateChangeListener(lifetime);
        dialog = null; anchor = null; binding = null; actions = null;
    }
    private int dp(int value) { return MaiChatTheme.dp(activity, value); }
}

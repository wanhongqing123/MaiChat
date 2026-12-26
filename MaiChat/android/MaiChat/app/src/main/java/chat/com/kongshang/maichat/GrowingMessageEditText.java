// 文件作用：Android 聊天会话的消息呈现与输入；GrowingMessageEditText 负责文本内容的整理与展示，本文件给出其实现。
// 类型关系：GrowingMessageEditText extends android.widget.EditText；审阅时可据此追踪父类、接口或回调契约。
// 主要入口：configure。
package com.kongshang.maichat;

import android.content.Context;
import android.text.InputType;
import android.util.AttributeSet;
import android.view.KeyEvent;
import android.view.inputmethod.BaseInputConnection;
import android.view.inputmethod.EditorInfo;
import android.widget.EditText;

public final class GrowingMessageEditText extends android.widget.EditText {
    public GrowingMessageEditText(Context context) {
        super(context);
        configure();
    }

    public GrowingMessageEditText(Context context, AttributeSet attrs) {
        super(context, attrs);
        configure();
    }

    // Keep wrapping in the view. TYPE_TEXT_FLAG_MULTI_LINE makes Android override
    // IME_ACTION_SEND with NO_ENTER_ACTION, even on keyboards with a Send key.
    static void configureSendInput(EditText editor) {
        editor.setSingleLine(false);
        editor.setRawInputType(InputType.TYPE_CLASS_TEXT | InputType.TYPE_TEXT_FLAG_CAP_SENTENCES);
        editor.setImeOptions(EditorInfo.IME_ACTION_SEND | EditorInfo.IME_FLAG_NO_EXTRACT_UI);
    }

    static boolean isSendAction(EditText editor, int action, KeyEvent event) {
        if (event == null) return action == EditorInfo.IME_ACTION_SEND;
        // Physical Enter may be committing an IME candidate or inserting a newline.
        return event.getKeyCode() == KeyEvent.KEYCODE_ENTER && event.getAction() == KeyEvent.ACTION_DOWN
            && !event.isShiftPressed() && BaseInputConnection.getComposingSpanStart(editor.getText()) < 0;
    }

    // Ordinary text is submitted by the keyboard. Keep a separate, focusable
    // action for touch exploration and for drafts which have no text at all.
    static boolean needsSendButton(Context context, boolean attachmentOnly) {
        android.view.accessibility.AccessibilityManager access =
            context.getSystemService(android.view.accessibility.AccessibilityManager.class);
        return attachmentOnly || (access != null && access.isTouchExplorationEnabled());
    }

    private void configure() {
        configureSendInput(this);
        setMinLines(1);
        setMaxLines(5);
        setGravity(android.view.Gravity.TOP | android.view.Gravity.START);
        setVerticalScrollBarEnabled(true);
        setOverScrollMode(OVER_SCROLL_IF_CONTENT_SCROLLS);
        setBackgroundColor(android.graphics.Color.TRANSPARENT);
        setPadding(
            MaiChatTheme.dp(getContext(), 13),
            MaiChatTheme.dp(getContext(), 11),
            MaiChatTheme.dp(getContext(), 13),
            MaiChatTheme.dp(getContext(), 9)
        );
    }
}

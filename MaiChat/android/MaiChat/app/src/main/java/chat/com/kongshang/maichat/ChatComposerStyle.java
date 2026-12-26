package com.kongshang.maichat;

import android.content.Context;
import android.graphics.drawable.GradientDrawable;
import android.graphics.drawable.InsetDrawable;
import android.view.Gravity;
import android.view.View;
import android.widget.EditText;

// Shared by private chat and creation. Only the painted area shrinks on
// narrow screens. Gesture targets, draft ownership and line limits stay local.
final class ChatComposerStyle {
    static final int SPLIT_BAR_DP = 66;
    private ChatComposerStyle() {}

    private static int inset(Context context) {
        int visible = Math.round(context.getResources().getDisplayMetrics().widthPixels * 44f / 430f);
        return Math.max(0, Math.min(MaiChatTheme.dp(context, 4),
            (MaiChatTheme.dp(context, 44) - visible) / 2));
    }

    static void spacing(View row, boolean aboveTabs, boolean panelVisible) {
        spacing(row, aboveTabs, panelVisible, false);
    }

    static void spacing(View row, boolean aboveTabs, boolean panelVisible, boolean split) {
        Context context = row.getContext();
        int side = MaiChatTheme.dp(context, 10);
        // The host already accounts for system insets. Only reserve extra
        // space at rest, not between the editor and the IME or attachment grid.
        int bottom = panelVisible ? 8 : aboveTabs ? 16 : 24;
        int top = MaiChatTheme.dp(context, 8);
        int bottomPx = split && !panelVisible
            ? MaiChatTheme.dp(context, SPLIT_BAR_DP) - top - MaiChatTheme.dp(context, 44)
            : MaiChatTheme.dp(context, bottom);
        row.setPadding(side, top, side, bottomPx);
    }

    static void editor(EditText editor) {
        Context context = editor.getContext();
        editor.setMinHeight(MaiChatTheme.dp(context, 44));
        editor.setBackground(field(context, MaiChatTheme.PANEL));
        editor.setTextSize(15);
        editor.setGravity(Gravity.CENTER_VERTICAL | Gravity.START);
        int x = MaiChatTheme.dp(context, 12), y = MaiChatTheme.dp(context, 9);
        editor.setPadding(x, y, x, y);
    }

    static InsetDrawable field(Context context, int fill) {
        int inset = inset(context);
        GradientDrawable outline = MaiChatTheme.rounded(fill, 12, context);
        outline.setStroke(MaiChatTheme.dp(context, 1), MaiChatTheme.CONTROL_BORDER);
        return new InsetDrawable(outline, 0, inset, 0, inset);
    }

    static void draft(EditText editor, boolean hasDraft) {
        if (!(editor.getBackground() instanceof InsetDrawable)) return;
        GradientDrawable outline = (GradientDrawable) ((InsetDrawable) editor.getBackground()).getDrawable();
        int focus = MaiChatTheme.isDark() ? MaiChatTypographyTokens.FOCUS_DARK_COLOR
                                         : MaiChatTypographyTokens.FOCUS_COLOR;
        outline.setStroke(MaiChatTheme.dp(editor.getContext(), hasDraft ? 1.5f : 1f),
            hasDraft ? focus : MaiChatTheme.CONTROL_BORDER);
    }

    static InsetDrawable circle(Context context, int fill, boolean outlined) {
        GradientDrawable shape = MaiChatTheme.rounded(fill, 22, context);
        if (outlined) shape.setStroke(Math.max(1, MaiChatTheme.dp(context, 1)), MaiChatTheme.BORDER);
        return new InsetDrawable(shape, inset(context));
    }
}

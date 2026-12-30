package com.kongshang.maichat;

import android.content.Context;
import android.graphics.Typeface;
import android.text.SpannableStringBuilder;
import android.text.Spanned;
import android.text.TextUtils;
import android.text.style.BackgroundColorSpan;
import android.text.style.ForegroundColorSpan;
import android.view.Gravity;
import android.widget.HorizontalScrollView;
import android.widget.LinearLayout;
import android.widget.TextView;

// Only actual diff hunks receive color. A single selectable text layout keeps
// source lines and their numbers aligned while the viewport scrolls horizontally.
final class StudioFileCard extends LinearLayout {
    StudioFileCard(Context context, StudioCommentary.Paragraph step, boolean open,
                   boolean readable, Runnable toggle) {
        super(context);
        setOrientation(VERTICAL);
        StudioFileChange file = step.tool.file;
        boolean done = "completed".equals(step.tool.phase);
        boolean dark = android.graphics.Color.red(MaiChatTheme.TEXT) > 150;
        int green = dark ? 0xff70db95 : 0xff147437;
        int red = dark ? 0xffff9496 : 0xffbd252c;
        LinearLayout header = new LinearLayout(context);
        header.setGravity(Gravity.CENTER_VERTICAL);
        header.setMinimumHeight(dp(48));
        header.setOnClickListener(v -> toggle.run());
        TextView name = label("📄  " + file.name(), MaiChatTheme.TEXT);
        name.setMaxLines(1);
        name.setEllipsize(TextUtils.TruncateAt.MIDDLE);
        header.addView(name,new LayoutParams(0,-2,1));
        header.addView(label(done ? file.label() : ConversationToolStatus.label(step.tool.phase),
            done ? MaiChatTheme.SECONDARY : red));
        if (done && file.action.equals("update")) {
            header.addView(label("+" + file.additions, green));
            header.addView(label("−" + file.deletions, red));
        }
        header.addView(label(open ? "⌄" : "›", MaiChatTheme.SECONDARY));
        addView(header,-1,-2);
        if (!open) return;
        addView(label(file.oldPath.isEmpty() ? file.path : file.oldPath+" → "+file.path, MaiChatTheme.SECONDARY));
        if (!done) return;
        StudioToolDetail.Result detail = step.received;
        if (detail == null || detail.content == null) {
            addView(label(!readable ? "详情暂不可用" : step.reading ? "正在读取文件详情…" :
                "详情暂不可用，重新展开可重试", MaiChatTheme.SECONDARY));
            return;
        }
        SpannableStringBuilder text = new SpannableStringBuilder();
        file.render(detail.content,(number,sign,line) -> {
            if (text.length()>0) text.append('\n');
            int start = text.length();
            String n = number == 0 ? "" : Long.toString(number);
            for (int i=n.length(); i<4; ++i) text.append(' ');
            text.append(n).append("  ");
            if (file.patch()) text.append(sign).append(' ');
            text.append(line);
            if (sign==' ') return;
            int bg = sign=='+' ? (dark ? 0xff183b29 : 0xffe2f4e6) : (dark ? 0xff4f252a : 0xffffe6e5);
            text.setSpan(new BackgroundColorSpan(bg),start,text.length(),Spanned.SPAN_EXCLUSIVE_EXCLUSIVE);
            text.setSpan(new ForegroundColorSpan(sign=='+' ? green : red),start,text.length(),Spanned.SPAN_EXCLUSIVE_EXCLUSIVE);
        });
        HorizontalScrollView scroll = new HorizontalScrollView(context);
        TextView code = label("", MaiChatTheme.TEXT);
        code.setTypeface(Typeface.MONOSPACE);
        code.setTextIsSelectable(true);
        code.setText(text.length()==0 ? (file.patch() ? "无正文变更" : "空文件") : text);
        scroll.addView(code,-2,-2);
        addView(scroll,-1,-2);
        if (detail.truncated) addView(label("内容已截断", MaiChatTheme.SECONDARY));
    }

    private int dp(int size) { return Math.round(size * getResources().getDisplayMetrics().density); }

    private TextView label(String text, int color) {
        TextView label = MaiChatTheme.text(getContext(),text,MaiChatTypographyTokens.Role.DETAIL,color);
        label.setPadding(dp(4),dp(6),dp(4),dp(6));
        return label;
    }
}

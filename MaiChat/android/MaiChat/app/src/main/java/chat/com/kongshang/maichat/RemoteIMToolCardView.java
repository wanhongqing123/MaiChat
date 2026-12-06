// 文件作用：以独立原生区块披露规范远端工具的参数、工作目录和结果；不执行命令、读取路径或发请求。
package com.kongshang.maichat;

import android.content.Context;
import android.view.View;
import android.widget.LinearLayout;
import android.widget.TextView;
import java.util.HashMap;
import java.util.Map;

final class RemoteIMToolCardView extends LinearLayout {
    static final String TAG = "remote-im-tool-card";
    static final class State {
        boolean expanded;
        final Map<String, Integer> limits = new HashMap<>();
    }
    private final State state;
    private final TextView summary, metadata, note;
    private final LinearLayout details;
    private final Map<String, TextView> texts = new HashMap<>(), buttons = new HashMap<>();
    private final Map<String, LinearLayout> fields = new HashMap<>();
    private RemoteIMToolCard card;

    RemoteIMToolCardView(Context context, RemoteIMToolCard card, State state) {
        super(context); this.state = state;
        setTag(TAG); setOrientation(VERTICAL);
        ToolCallPresentation.applyCard(this);
        summary = MaiChatTheme.text(context, "", MaiChatTypographyTokens.Role.DETAIL, MaiChatTheme.TEXT);
        ToolCallPresentation.applyTitle(summary);
        summary.setOnClickListener(ignored -> { state.expanded = !state.expanded; refresh(); });
        addView(summary, ToolCallPresentation.contentLayout(context));
        details = new LinearLayout(context); details.setOrientation(VERTICAL);
        ToolCallPresentation.applyDetailContainer(details);
        addView(details, ToolCallPresentation.contentLayout(context));
        metadata = MaiChatTheme.text(context, "", MaiChatTypographyTokens.Role.METADATA, MaiChatTheme.SECONDARY);
        details.addView(metadata, new LayoutParams(-1, -2));
        note = MaiChatTheme.text(context, "", MaiChatTypographyTokens.Role.METADATA, MaiChatTheme.SECONDARY);
        details.addView(note, new LayoutParams(-1, -2));
        for (String field : new String[] {"input", "workingDirectory", "output", "error"}) {
            LinearLayout block = new LinearLayout(context); block.setOrientation(VERTICAL);
            block.setPadding(0, dp(7), 0, dp(4));
            TextView heading = MaiChatTheme.text(context, field.equals("input") ? "参数"
                : field.equals("workingDirectory") ? "工作目录" : field.equals("output") ? "输出" : "错误",
                MaiChatTypographyTokens.Role.METADATA, MaiChatTheme.SECONDARY);
            block.addView(heading, new LayoutParams(-1, -2));
            TextView text = MaiChatTheme.text(context, "", MaiChatTypographyTokens.Role.DETAIL, MaiChatTheme.TEXT);
            ToolCallPresentation.applyDetailText(text);
            block.addView(text, new LayoutParams(-1, -2)); texts.put(field, text);
            TextView more = MaiChatTheme.text(context, "显示更多", MaiChatTypographyTokens.Role.METADATA, MaiChatTheme.LINK);
            more.setMinHeight(dp(44)); more.setOnClickListener(ignored -> {
                state.limits.put(field, state.limits.getOrDefault(field, 8192) + 8192); refresh();
            });
            block.addView(more, new LayoutParams(-1, -2)); buttons.put(field, more);
            details.addView(block, new LayoutParams(-1, -2)); fields.put(field, block);
        }
        setCard(card);
    }
    static TextView disclosure(Context context) {
        return ToolCallPresentation.groupSummary(context);
    }
    void setCard(RemoteIMToolCard value) { card = value; refresh(); }
    private void refresh() {
        // The canonical title already carries the entry's leading status words;
        // share only their drawing and keep all remote state and text unchanged.
        String status = card.title.substring(0, card.title.indexOf(' '));
        summary.setText(ToolCallPresentation.cardText(getContext(),
            card.title + (state.expanded ? "  ⌄" : "  ›"), status,
            card.phase.equals("failed") ? "error" : card.phase));
        summary.setContentDescription(card.title + (state.expanded ? "，收起详情" : "，展开详情"));
        details.setVisibility(state.expanded ? VISIBLE : GONE);
        metadata.setText(card.metadata); metadata.setVisibility(card.metadata.isEmpty() ? GONE : VISIBLE);
        note.setText(card.note); note.setVisibility(card.note.isEmpty() ? GONE : VISIBLE);
        for (String field : new String[] {"input", "workingDirectory", "output", "error"}) {
            String value = field.equals("input") ? card.input : field.equals("workingDirectory") ? card.workingDirectory
                : field.equals("output") ? card.output : card.error;
            fields.get(field).setVisibility(value.isEmpty() ? GONE : VISIBLE);
            // Hidden calls retain only their canonical snapshot. Populate bounded text
            // when disclosed; no large field mounts a full unbounded TextView.
            if (!state.expanded) continue;
            int end = Math.min(state.limits.getOrDefault(field, 8192), value.length());
            if (end > 0 && end < value.length() && Character.isHighSurrogate(value.charAt(end - 1))) end--;
            String shown = value.substring(0, end);
            TextView text = texts.get(field); if (!shown.contentEquals(text.getText())) text.setText(shown);
            buttons.get(field).setVisibility(end < value.length() ? VISIBLE : GONE);
        }
    }
    private int dp(int value) { return MaiChatTheme.dp(getContext(), value); }
}

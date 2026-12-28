// The single typed tool-card renderer used by both source adapters. Selectable
// values remain separate from labels, directories, read status and page actions.
package com.kongshang.maichat;

import android.content.Context;
import android.view.View;
import android.widget.LinearLayout;
import android.widget.TextView;
import java.util.LinkedHashMap;
import java.util.Map;

class MessageToolCardView extends LinearLayout {
    static final String TAG = "message-tool-card";
    interface Events {
        void disclosure(MessagePresentation.Tool tool, boolean expanded);
        void more(MessagePresentation.Tool tool, MessagePresentation.ToolField field, boolean restart);
        void autoRead(MessagePresentation.Tool tool, MessagePresentation.ToolField field);
    }
    private final Events events;
    private final TextView title, metadata, note;
    private final LinearLayout details;
    private final Map<String, Field> fields = new LinkedHashMap<>();
    private final Map<String, String> requested = new LinkedHashMap<>();
    private MessagePresentation.Tool value;
    private static final class Field {
        LinearLayout block;
        TextView heading, value, status, more, restart;
    }
    MessageToolCardView(Context context, Events events) {
        super(context); this.events = events; setOrientation(VERTICAL); setTag(TAG);
        ToolCallPresentation.applyCard(this);
        title = text("", MaiChatTypographyTokens.Role.DETAIL, MaiChatTheme.TEXT); ToolCallPresentation.applyTitle(title);
        addView(title, ToolCallPresentation.contentLayout(context));
        details = new LinearLayout(context); details.setOrientation(VERTICAL); ToolCallPresentation.applyDetailContainer(details);
        addView(details, ToolCallPresentation.contentLayout(context));
        metadata = text("", MaiChatTypographyTokens.Role.METADATA, MaiChatTheme.SECONDARY); details.addView(metadata);
        note = text("", MaiChatTypographyTokens.Role.METADATA, MaiChatTheme.SECONDARY); details.addView(note);
    }
    void bind(MessagePresentation.Tool next) {
        value = next;
        ToolCallPresentation.bind(title, next.title, next.statusLabel, next.phase, next.expanded);
        title.setOnClickListener(ignored -> events.disclosure(value, !value.expanded));
        details.setVisibility(next.expanded ? VISIBLE : GONE);
        metadata.setText(next.metadata); metadata.setVisibility(next.metadata.isEmpty() ? GONE : VISIBLE);
        note.setText(next.note); note.setVisibility(next.note.isEmpty() ? GONE : VISIBLE);
        note.setOnClickListener(next.retryDetail ? ignored -> events.disclosure(value, true) : null);
        note.setClickable(next.retryDetail);
        note.setMinHeight(next.retryDetail ? dp(44) : 0);
        note.setTextColor(next.retryDetail ? MaiChatTheme.LINK : MaiChatTheme.SECONDARY);
        java.util.Set<String> present = new java.util.HashSet<>();
        for (MessagePresentation.ToolField data : next.fields) {
            present.add(data.name); Field field = fields.get(data.name);
            if (field == null) { field = create(data.name); fields.put(data.name, field); details.addView(field.block, new LayoutParams(-1, -2)); }
            field.block.setVisibility(!data.shown.isEmpty() || data.showEmpty || !data.available || data.loading || !data.error.isEmpty() ? VISIBLE : GONE);
            if ("command".equals(data.name)) {
                // A prefix is not a safe command to copy or select.
                field.value.setTextIsSelectable(!next.truncatedCommand);
                field.value.setLongClickable(!next.truncatedCommand);
            }
            if (next.expanded && !data.shown.contentEquals(field.value.getText())) field.value.setText(data.shown);
            String status = !data.available ? data.loading ? "正在读取所属设备…" : data.error.isEmpty() ? "尚未加载，点击读取" : data.error
                : data.loading ? "正在读取下一页…" : data.error;
            field.status.setText(status); field.status.setVisibility(status.isEmpty() ? GONE : VISIBLE);
            field.more.setText(next.readDetails ? (data.hasMore ? "继续加载" : data.error.isEmpty() ? "重新读取" : "重试读取") + heading(data.name) : "显示更多");
            field.more.setVisibility(data.hasMore || next.readDetails && data.readable ? VISIBLE : GONE);
            field.more.setEnabled(!data.loading);
            field.restart.setText("从头读取" + heading(data.name)); field.restart.setVisibility(data.prefixOmitted && data.hasMore && data.readable ? VISIBLE : GONE);
            field.restart.setEnabled(!data.loading);
            field.more.setOnClickListener(ignored -> events.more(value, data, false));
            field.restart.setOnClickListener(ignored -> events.more(value, data, true));
            if (next.expanded && next.readDetails && data.readable && isShown()
                && !data.sourceRevision.equals(requested.get(data.name))) {
                requested.put(data.name, data.sourceRevision); events.autoRead(next, data);
            }
        }
        for (Map.Entry<String, Field> entry : fields.entrySet()) if (!present.contains(entry.getKey())) entry.getValue().block.setVisibility(GONE);
    }
    private Field create(String name) {
        Field field = new Field(); field.block = new LinearLayout(getContext()); field.block.setOrientation(VERTICAL);
        field.block.setPadding(0, dp(7), 0, dp(4));
        field.heading = text(heading(name), MaiChatTypographyTokens.Role.METADATA, MaiChatTheme.SECONDARY); field.block.addView(field.heading);
        field.value = text("", MaiChatTypographyTokens.Role.DETAIL, MaiChatTheme.TEXT); ToolCallPresentation.applyDetailText(field.value);
        field.value.setSaveEnabled(false);
        field.block.addView(field.value, new LayoutParams(-1, -2));
        field.status = text("", MaiChatTypographyTokens.Role.METADATA, MaiChatTheme.SECONDARY); field.block.addView(field.status);
        field.more = text("", MaiChatTypographyTokens.Role.METADATA, MaiChatTheme.LINK); field.more.setMinHeight(dp(44)); field.block.addView(field.more);
        field.restart = text("", MaiChatTypographyTokens.Role.METADATA, MaiChatTheme.LINK); field.restart.setMinHeight(dp(44)); field.block.addView(field.restart);
        return field;
    }
    @Override protected void onAttachedToWindow() { super.onAttachedToWindow(); if (value != null) bind(value); }
    static TextView disclosure(Context context) { return ToolCallPresentation.groupSummary(context); }
    private TextView text(String value, MaiChatTypographyTokens.Role role, int color) { return MaiChatTheme.text(getContext(), value, role, color); }
    private int dp(int value) { return MaiChatTheme.dp(getContext(), value); }
    private static String heading(String name) { return name.equals("command") ? "命令" : name.equals("input") ? "参数" : name.equals("workingDirectory") ? "工作目录" : name.equals("output") ? "输出" : "错误"; }
}

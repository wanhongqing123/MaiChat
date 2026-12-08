// 文件作用：Android 聊天会话的消息呈现与输入；ChatMessageList 负责列表内容、选择状态和滚动行为，本文件给出其实现。
// 类型关系：ChatMessageList extends ListView；审阅时可据此追踪父类、接口或回调契约。
// 主要入口：targetPosition、key。
package com.kongshang.maichat;

import android.content.Context;
import android.view.View;
import android.view.ViewGroup;
import android.widget.BaseAdapter;
import android.widget.ListView;
import java.util.ArrayList;
import java.util.HashMap;
import java.util.List;
import java.util.Map;
import java.util.Objects;

/** Recycles rows, preserves a visible message anchor, and only scrolls on explicit intent. */
final class ChatMessageList extends ListView {
    interface Renderer {
        View messageView(RemoteIMMessage message);
        default View toolView(RemoteIMMessage message, RemoteIMToolCard card, RemoteIMToolCardView.State state) {
            return messageView(message);
        }
    }
    private final Renderer renderer;
    private final Rows adapter = new Rows();
    private List<RemoteIMMessage> messages = new ArrayList<>();
    private final ChatMessageRows projection = new ChatMessageRows();
    private final Map<String, RemoteIMToolCardView.State> toolStates = new HashMap<>();
    private String toolScope = "", owner = "", peer = "";
    private RemoteIMActivitySignal activity;
    private final Map<String, Long> stableIds = new HashMap<>();
    private long nextId;
    private int bindingRevision;
    private enum Position { NONE, LATEST, MESSAGE_BOTTOM, SEARCH, RESTORE }
    private Position position = Position.NONE;
    private String targetId;
    private int targetOffset;
    private long intentGeneration;
    private boolean keyboardPin;
    private long keyboardIntent;
    private String keyboardAnchor;
    private int bottomPadding = -1;

    ChatMessageList(Context context, Renderer renderer) {
        super(context);
        this.renderer = renderer;
        setDivider(null); setDividerHeight(0); setCacheColorHint(android.graphics.Color.TRANSPARENT);
        setSelector(new android.graphics.drawable.ColorDrawable(android.graphics.Color.TRANSPARENT));
        setItemsCanFocus(true);
        setStackFromBottom(false); setTranscriptMode(TRANSCRIPT_MODE_DISABLED);
        setAdapter(adapter);
    }
    void requestLatestAfterUpdate() { position = Position.LATEST; targetId = null; intentGeneration++; }
    void showLatest() { requestLatestAfterUpdate(); requestLayout(); }
    void beginKeyboardReveal() {
        showLatest(); keyboardPin = true; keyboardIntent = intentGeneration; keyboardAnchor = null;
    }
    private boolean pinsKeyboard() { return keyboardPin && keyboardIntent == intentGeneration; }
    void endKeyboardReveal() {
        if (pinsKeyboard() && keyboardAnchor != null && position == Position.NONE) {
            position = Position.MESSAGE_BOTTOM; targetId = keyboardAnchor; requestLayout();
        }
        keyboardPin = false; keyboardAnchor = null;
    }
    void requestMessageBottomAfterUpdate(String id) {
        position = Position.MESSAGE_BOTTOM; targetId = id; intentGeneration++;
    }
    void showMessage(String id) {
        if (projection.reveal(id)) refreshProjection();
        position = Position.SEARCH; targetId = id; intentGeneration++; requestLayout();
    }
    long cancelPositionIntent() { position = Position.NONE; targetId = null; return ++intentGeneration; }
    boolean acceptsIntent(long generation) { return intentGeneration == generation; }
    String firstVisibleMessageId() {
        if (getChildCount() == 0) return null;
        Object tag = getChildAt(0).getTag();
        if (tag instanceof Binding && ((Binding) tag).row != null) return ((Binding) tag).row.anchor();
        return null;
    }
    int firstVisibleOffset() { return getChildCount() > 0 ? getChildAt(0).getTop() - getPaddingTop() : 0; }
    void restoreMessage(String id, int offset) {
        position = Position.RESTORE; targetId = id; targetOffset = offset; requestLayout();
    }
    boolean hasPendingHistoryRestore() { return position == Position.RESTORE; }
    @Override public boolean onTouchEvent(android.view.MotionEvent event) {
        // A prepend may schedule a pre-draw restore while the same drag is
        // still active. A newer finger movement always supersedes that intent.
        if (event.getActionMasked() == android.view.MotionEvent.ACTION_DOWN
            || event.getActionMasked() == android.view.MotionEvent.ACTION_MOVE && position != Position.NONE)
            cancelPositionIntent();
        return super.onTouchEvent(event);
    }
    private int targetPosition() {
        if (position == Position.LATEST) return adapter.getCount() - 1;
        for (int index = 0; index < adapter.getCount(); index++)
            if (rowStableKeyAt(index).equals(targetId)
                || (index < projection.rows().size() && projection.rows().get(index).group != null
                    && !projection.rows().get(index).group.expanded
                    && projection.rows().get(index).group.contains(targetId)))
                return index;
        return -1;
    }
    @Override protected void onLayout(boolean changed, int left, int top, int right, int bottom) {
        // 先让 ListView 完成数据集同步；过早执行定位意图会被它保存的选中项或行 ID 覆盖。
        super.onLayout(changed, left, top, right, bottom);
        if (position == Position.NONE && pinsKeyboard() && keyboardAnchor != null) {
            position = Position.MESSAGE_BOTTOM; targetId = keyboardAnchor;
        }
        if (position == Position.NONE) return;
        int target = targetPosition();
        if (target < 0) return;
        if (pinsKeyboard() && keyboardAnchor == null) keyboardAnchor = rowStableKeyAt(target);
        Position requested = position;
        int requestedOffset = targetOffset;
        position = Position.NONE; targetId = null;
        boolean allRowsFit = getFirstVisiblePosition() == 0
            && getLastVisiblePosition() == adapter.getCount() - 1;
        if (allRowsFit && (requested == Position.LATEST || requested == Position.MESSAGE_BOTTOM)) {
            setSelectionFromTop(0, 0);
            layoutChildren();
            return;
        }
        int offset = requested == Position.RESTORE ? requestedOffset
                : requested == Position.SEARCH     ? getHeight() / 3
                                                   : 0;
        setSelectionFromTop(target, offset);
        layoutChildren();
        if (requested == Position.LATEST || requested == Position.MESSAGE_BOTTOM) {
            View row = getChildAt(target - getFirstVisiblePosition());
            if (row != null) {
                int bottomReserve = getPaddingBottom();
                if (requested == Position.MESSAGE_BOTTOM && target == projection.rows().size() - 1 && activity != null) {
                    bottomReserve += Math.round(48 * getResources().getDisplayMetrics().density);
                }
                int y = getHeight() - bottomReserve - getPaddingTop() - row.getHeight();
                setSelectionFromTop(target, y);
                layoutChildren();
            }
        }
        // 两次布局都在绘制前完成，不产生可见的第二次延迟滚动。
    }
    void update(List<RemoteIMMessage> values, RemoteIMActivitySignal nextActivity, int revision) {
        update(values, nextActivity, revision, "", "", "");
    }
    void update(List<RemoteIMMessage> values, RemoteIMActivitySignal nextActivity, int revision,
                String scope, String owner, String peer) {
        ChatMessageRows.Group anchorGroup = null;
        if (getChildCount() > 0 && getChildAt(0).getTag() instanceof Binding) {
            Binding binding = (Binding) getChildAt(0).getTag();
            if (binding.row != null) anchorGroup = binding.row.group;
        }
        String anchor = anchorGroup == null ? firstVisibleMessageId() : anchorGroup.key;
        int offset = firstVisibleOffset();
        boolean sameActivity = activity == null ? nextActivity == null : nextActivity != null
            && activity.activityId.equals(nextActivity.activityId) && activity.kind == nextActivity.kind
            && activity.startedAtMs == nextActivity.startedAtMs
            && activity.taskStartedAtMs == nextActivity.taskStartedAtMs;
        boolean scopeChanged = !Objects.equals(toolScope, scope) || !Objects.equals(this.owner, owner) || !Objects.equals(this.peer, peer);
        boolean changed = !messages.equals(values) || !sameActivity || bindingRevision != revision || scopeChanged;
        if (changed) {
            // 空闲时预留下一条回复的位置。显示“正在输入”行时用该行替换占位，
            // 不推移历史消息，也不额外滚动。
            if (bottomPadding < 0) bottomPadding = getPaddingBottom();
            int reserve = nextActivity == null ? Math.round(48 * getResources().getDisplayMetrics().density) : 0;
            setPadding(getPaddingLeft(), getPaddingTop(), getPaddingRight(), bottomPadding + reserve);
            messages = new ArrayList<>();
            for (RemoteIMMessage message : values) messages.add(message.snapshot());
            activity = nextActivity; bindingRevision = revision;
            toolScope = scope; this.owner = owner; this.peer = peer;
            if (scopeChanged) { toolStates.clear(); stableIds.clear(); }
            java.util.Set<String> present = new java.util.HashSet<>();
            for (RemoteIMMessage message : messages) present.add(message.id());
            toolStates.keySet().retainAll(present);
            projection.update(messages, scope, owner, peer);
            if (position == Position.SEARCH) projection.reveal(targetId);
            refreshProjection();
            if (scopeChanged) anchor = null;
            else if (anchorGroup != null) {
                // A summary and its first original message are different viewport
                // anchors. Earlier history may rename the summary; follow its old
                // member to the new header rather than scrolling that header away.
                String member = anchorGroup.members.get(0).id();
                anchor = member;
                for (ChatMessageRows.Row row : projection.rows()) if (row.group != null && row.group.contains(member)) {
                    anchor = row.key(); break;
                }
            }
        }
        if (pinsKeyboard() && keyboardAnchor != null && position == Position.NONE) {
            position = Position.MESSAGE_BOTTOM; targetId = keyboardAnchor; requestLayout();
        } else if ((position == Position.NONE || position == Position.RESTORE) && changed && anchor != null) {
            restoreMessage(anchor, offset);
        } else if (position != Position.NONE) requestLayout();
    }
    private String rowStableKeyAt(int position) {
        return position < projection.rows().size() ? projection.rows().get(position).key() : "activity:" + activity.activityId;
    }
    private void refreshProjection() {
        Map<String, Long> ids = new HashMap<>();
        // Hidden originals retain their row IDs across disclosure and live updates.
        for (RemoteIMMessage message : messages)
            ids.put(message.id(), stableIds.containsKey(message.id()) ? stableIds.get(message.id()) : ++nextId);
        for (int i = 0; i < adapter.getCount(); i++) {
            String key = rowStableKeyAt(i);
            ids.put(key, stableIds.containsKey(key) ? stableIds.get(key) : ids.containsKey(key) ? ids.get(key) : ++nextId);
        }
        stableIds.clear(); stableIds.putAll(ids);
        adapter.notifyDataSetChanged();
    }
    private void toggleGroup(String key) {
        String anchor = firstVisibleMessageId(); int offset = firstVisibleOffset();
        if (getChildCount() > 0 && getChildAt(0).getTag() instanceof Binding) {
            Binding binding = (Binding) getChildAt(0).getTag();
            if (binding.row != null) anchor = binding.row.key();
        }
        if (!projection.toggle(key)) return;
        refreshProjection();
        if (anchor != null && position == Position.NONE) restoreMessage(anchor, offset);
    }
    private static final class Binding {
        ChatMessageRows.Row row;
        RemoteIMMessage message;
        RemoteIMActivitySignal.Kind activityKind;
        String activityId;
        long activityStartedAtMs, taskStartedAtMs;
        int revision;
    }
    private final class Rows extends BaseAdapter {
        @Override public int getCount() { return projection.rows().size() + (activity == null ? 0 : 1); }
        @Override
        public Object getItem(int position) {
            if (position >= projection.rows().size()) return activity;
            ChatMessageRows.Row row = projection.rows().get(position);
            return row.group == null ? row.message : row.group;
        }
        @Override public long getItemId(int position) { return stableIds.getOrDefault(rowStableKeyAt(position), -1L); }
        @Override public boolean hasStableIds() { return true; }
        @Override public int getViewTypeCount() { return 3; }
        @Override public int getItemViewType(int position) {
            return position >= projection.rows().size() ? 1 : projection.rows().get(position).group == null ? 0 : 2;
        }
        @Override public boolean isEnabled(int position) { return true; }
        @Override public View getView(int position, View convertView, ViewGroup parent) {
            Binding previous = convertView != null && convertView.getTag() instanceof Binding
                    ? (Binding) convertView.getTag()
                    : null;
            Binding next = new Binding(); next.revision = bindingRevision;
            if (position < projection.rows().size()) {
                next.row = projection.rows().get(position);
                if (next.row.group != null) {
                    ChatMessageRows.Group group = next.row.group;
                    // The wrapper supplies the same bottom margin as a creator
                    // summary; its root keeps the list's binding and anchor tag.
                    android.widget.LinearLayout shell = convertView instanceof android.widget.LinearLayout
                        ? (android.widget.LinearLayout) convertView : new android.widget.LinearLayout(getContext());
                    shell.setOrientation(android.widget.LinearLayout.VERTICAL);
                    if (shell.getChildCount() == 0) shell.addView(RemoteIMToolCardView.disclosure(getContext()),
                        ToolCallPresentation.groupSummaryLayout(getContext()));
                    android.widget.TextView summary = (android.widget.TextView) shell.getChildAt(0);
                    summary.setText(ToolCallPresentation.disclosureText(
                        "⌘  " + group.title + (group.expanded ? "  ⌄" : "  ›")));
                    summary.setContentDescription(group.title + (group.expanded ? "，收起工具调用" : "，展开工具调用"));
                    summary.setOnClickListener(ignored -> toggleGroup(group.key));
                    shell.setTag(next); return shell;
                }
                next.message = next.row.message;
                if (previous != null && Objects.equals(previous.message, next.message)
                        && previous.revision == next.revision)
                    return convertView;
                RemoteIMToolCardView cardView = convertView == null ? null : convertView.findViewWithTag(RemoteIMToolCardView.TAG);
                if (next.row.card != null && previous != null && previous.row != null && previous.row.card != null
                    && next.row.card.groups(next.message) && previous.row.card.groups(previous.message)
                    && previous.message.id().equals(next.message.id()) && previous.message.status() == next.message.status()
                    && previous.message.text().equals(next.message.text())
                    && previous.message.direction() == next.message.direction()
                    && previous.message.createdAtMillis() == next.message.createdAtMillis() && previous.revision == next.revision
                    && Objects.equals(previous.message.quote(), next.message.quote()) && cardView != null) {
                    // Output-only updates retain the mounted disclosure and output pages.
                    // A changed text must rebind the shell's original-message actions.
                    cardView.setCard(next.row.card);
                } else {
                    convertView = next.row.card == null ? renderer.messageView(next.message)
                        : renderer.toolView(next.message, next.row.card,
                            toolStates.computeIfAbsent(next.message.id(), ignored -> new RemoteIMToolCardView.State()));
                }
            } else {
                next.activityKind = activity.kind; next.activityId = activity.activityId;
                next.activityStartedAtMs = activity.startedAtMs;
                next.taskStartedAtMs = activity.taskStartedAtMs;
                if (previous != null && previous.activityKind == next.activityKind
                    && Objects.equals(previous.activityId, next.activityId)
                    && previous.activityStartedAtMs == next.activityStartedAtMs
                    && previous.taskStartedAtMs == next.taskStartedAtMs) return convertView;
                convertView = new ActivityBubbleView(getContext(), activity);
            }
            convertView.setTag(next);
            return convertView;
        }
    }
}

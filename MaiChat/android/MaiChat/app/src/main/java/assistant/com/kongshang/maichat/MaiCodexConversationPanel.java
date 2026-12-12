// Codex conversation surface. Native ownership and receipts stay in the source;
// message content uses the same renderer and action menu as IM and MaiAgent.
package com.kongshang.maichat;

import android.app.AlertDialog;
import android.content.ClipData;
import android.content.ClipboardManager;
import android.content.Context;
import android.text.Editable;
import android.text.InputType;
import android.text.TextUtils;
import android.text.TextWatcher;
import android.view.Gravity;
import android.view.MotionEvent;
import android.view.View;
import android.view.ViewGroup;
import android.view.inputmethod.EditorInfo;
import android.widget.AbsListView;
import android.widget.BaseAdapter;
import android.widget.Button;
import android.widget.EditText;
import android.widget.FrameLayout;
import android.widget.LinearLayout;
import android.widget.ListView;
import android.widget.RadioButton;
import android.widget.RadioGroup;
import android.widget.ScrollView;
import android.widget.TextView;
import android.widget.Toast;
import java.util.ArrayList;
import java.util.Collections;
import java.util.HashSet;
import java.util.LinkedHashMap;
import java.util.List;
import java.util.Map;
import java.util.Set;
import java.util.function.BooleanSupplier;
import java.util.function.Consumer;
import org.json.JSONArray;
import org.json.JSONObject;

final class MaiCodexConversationPanel extends LinearLayout {
    private final MainActivity activity;
    private final MessageActionMenu menu;
    private final TextView session, model, status, empty;
    private final Button create, retry, older, send, stop;
    private final EditText composer;
    private final ConversationList list;
    private final Rows adapter = new Rows();
    private final Consumer<MaiCodexConversations.Snapshot> listener = this::render;
    private final Map<String, ScrollAnchor> scrolls = new LinkedHashMap<String, ScrollAnchor>() {
        @Override protected boolean removeEldestEntry(Map.Entry<String, ScrollAnchor> value) { return size() > 32; }
    };
    private final Set<String> decisions = new HashSet<>();
    private MaiCodexConversations source;
    private MaiCodexConversations.Snapshot state;
    private List<MessagePresentation> rows = Collections.emptyList();
    private AlertDialog dialog;
    private boolean foreground = true, disposed, applyingDraft, following = true, userScrolling;
    private long rowSignature, renderGeneration, touchGeneration, pendingDraftRevision;
    private String initializationError = "";

    MaiCodexConversationPanel(MainActivity activity) {
        super(activity);
        this.activity = activity;
        menu = new MessageActionMenu(activity);
        setOrientation(VERTICAL);
        setBackgroundColor(MaiChatTheme.PAGE);

        LinearLayout header = horizontal();
        header.setPadding(dp(16), dp(8), dp(12), dp(4));
        session = label("Codex 会话 ▾", MaiChatTypographyTokens.Role.BODY, MaiChatTheme.TEXT);
        session.setSingleLine(true);
        session.setEllipsize(TextUtils.TruncateAt.END);
        session.setGravity(Gravity.CENTER_VERTICAL);
        session.setContentDescription("选择 Codex 会话");
        session.setOnClickListener(view -> showSessions());
        header.addView(session, new LayoutParams(0, dp(48), 1));
        create = button("新建", view -> createSession(state));
        header.addView(create, new LayoutParams(dp(64), dp(48)));
        addView(header, new LayoutParams(-1, -2));

        model = label("正在读取模型…", MaiChatTypographyTokens.Role.DETAIL, MaiChatTheme.SECONDARY);
        model.setPadding(dp(16), 0, dp(16), 0);
        model.setGravity(Gravity.CENTER_VERTICAL);
        model.setSingleLine(true);
        model.setEllipsize(TextUtils.TruncateAt.END);
        model.setContentDescription("选择 Codex 模型和推理强度");
        model.setOnClickListener(view -> showModels());
        addView(model, new LayoutParams(-1, dp(44)));

        LinearLayout feedback = horizontal();
        feedback.setPadding(dp(16), 0, dp(12), 0);
        status = label("正在连接 Codex…", MaiChatTypographyTokens.Role.DETAIL, MaiChatTheme.SECONDARY);
        status.setPadding(0, dp(6), dp(8), dp(6));
        feedback.addView(status, new LayoutParams(0, -2, 1));
        retry = button("重试", view -> connect(true));
        feedback.addView(retry, new LayoutParams(dp(64), dp(44)));
        addView(feedback, new LayoutParams(-1, -2));

        older = button("加载更早的消息", view -> {
            if (live(state)) { reading(); source.older(state.epoch); }
        });
        older.setVisibility(GONE);
        addView(older, new LayoutParams(-1, dp(44)));
        FrameLayout conversation = new FrameLayout(activity);
        list = new ConversationList();
        list.setDivider(null);
        list.setStackFromBottom(true);
        list.setTranscriptMode(AbsListView.TRANSCRIPT_MODE_DISABLED);
        list.setPadding(dp(12), 0, dp(12), dp(8));
        list.setClipToPadding(false);
        list.setAdapter(adapter);
        list.setOnScrollListener(new AbsListView.OnScrollListener() {
            @Override public void onScrollStateChanged(AbsListView view, int value) {
                if (value == SCROLL_STATE_TOUCH_SCROLL || value == SCROLL_STATE_FLING) {
                    userScrolling = true;
                    following = atBottom();
                } else if (value == SCROLL_STATE_IDLE && userScrolling) {
                    // Only the end of an actual gesture can establish a new
                    // follow intent. Output/layout callbacks cannot revoke it.
                    following = atBottom();
                    userScrolling = false;
                    rememberScroll();
                    if (following) list.scheduleLatestAlignment();
                }
            }
            @Override public void onScroll(AbsListView view, int first, int visible, int total) {
                if (userScrolling && total > 0) following = atBottom();
            }
        });
        conversation.addView(list, new FrameLayout.LayoutParams(-1, -1));
        empty = label("正在加载会话…", MaiChatTypographyTokens.Role.BODY, MaiChatTheme.SECONDARY);
        empty.setGravity(Gravity.CENTER);
        empty.setPadding(dp(24), dp(24), dp(24), dp(24));
        conversation.addView(empty, new FrameLayout.LayoutParams(-1, -1));
        addView(conversation, new LayoutParams(-1, 0, 1));

        LinearLayout input = horizontal();
        input.setGravity(Gravity.BOTTOM);
        input.setPadding(dp(16), dp(10), dp(12), dp(10));
        composer = new EditText(activity);
        composer.setTag("codex-composer");
        composer.setContentDescription("Codex 消息输入框");
        composer.setHint("向 Codex 发送消息");
        MaiChatTypography.apply(composer, MaiChatTypographyTokens.Role.BODY);
        composer.setTextColor(MaiChatTheme.TEXT);
        composer.setHintTextColor(MaiChatTheme.SECONDARY);
        composer.setMinLines(1);
        composer.setMaxLines(6);
        composer.setMinHeight(dp(44));
        composer.setPadding(dp(13), dp(9), dp(13), dp(9));
        composer.setBackground(MaiChatTheme.bordered(MaiChatTheme.GROUPED_PAGE, MaiChatTheme.ACCENT, 14, activity));
        composer.setInputType(InputType.TYPE_CLASS_TEXT | InputType.TYPE_TEXT_FLAG_MULTI_LINE | InputType.TYPE_TEXT_FLAG_CAP_SENTENCES);
        composer.setImeOptions(EditorInfo.IME_ACTION_SEND);
        composer.setOnEditorActionListener((view, action, event) -> {
            if (action != EditorInfo.IME_ACTION_SEND) return false;
            submit(); return true;
        });
        composer.addTextChangedListener(new TextWatcher() {
            @Override public void beforeTextChanged(CharSequence text, int start, int count, int after) { }
            @Override public void onTextChanged(CharSequence text, int start, int before, int count) {
                if (!applyingDraft && live(state))
                    pendingDraftRevision = source.editDraft(state.selected, state.epoch, text.toString());
                updateComposer();
            }
            @Override public void afterTextChanged(Editable text) { }
        });
        input.addView(composer, new LayoutParams(0, -2, 1));
        send = button("发送", view -> submit());
        LayoutParams sendLayout = new LayoutParams(dp(64), dp(44));
        sendLayout.leftMargin = dp(8);
        input.addView(send, sendLayout);
        stop = button("停止", view -> { if (live(state)) source.stop(state.epoch); });
        stop.setVisibility(GONE);
        input.addView(stop, new LayoutParams(dp(64), dp(44)));
        addView(input, new LayoutParams(-1, -2));
        updateComposer();
        connect(false);
    }

    void setForeground(boolean value) {
        foreground = value;
        if (!value) { rememberScroll(); userScrolling = false; closeDialog(); menu.close(); }
        else if (source != null) render(source.snapshot());
        updateComposer();
    }

    boolean closeSessionDrawerOnBack() { return false; }

    void dispose() {
        if (disposed) return;
        rememberScroll();
        disposed = true;
        if (source != null) source.removeListener(listener);
        closeDialog(); menu.close();
        decisions.clear();
        pendingDraftRevision = 0;
    }

    private void connect(boolean reconnect) {
        if (disposed) return;
        try {
            if (source == null) {
                source = MaiCodexConversations.get(activity);
                pendingDraftRevision = 0;
                source.addListener(listener);
            } else if (reconnect) source.reconnect();
            initializationError = "";
            render(source.snapshot());
        } catch (Exception failure) {
            initializationError = failure.getMessage() == null ? "Codex 暂时无法连接" : failure.getMessage();
            render(null);
        }
    }

    private boolean live(MaiCodexConversations.Snapshot owner) {
        return !disposed && foreground && source != null && owner != null && source.current(owner);
    }

    private void submit() {
        MaiCodexConversations.Snapshot owner = state;
        String text = composer.getText().toString();
        if (!live(owner) || !owner.ready || owner.sending || owner.creating || text.trim().isEmpty()) return;
        source.send(text, owner.epoch);
        // Only the source's original native receipt may clear the draft.
    }

    private void createSession(MaiCodexConversations.Snapshot owner) {
        if (!live(owner) || !owner.ready || owner.creating || owner.choices.isEmpty()) return;
        MaiCodexConversations.Choice choice = owner.choices.get(0);
        for (MaiCodexConversations.Choice candidate : owner.choices)
            if (candidate.id.equals(owner.model)) { choice = candidate; break; }
        String effort = choice.efforts.contains(owner.effort) ? owner.effort
            : choice.efforts.isEmpty() ? "" : choice.efforts.get(0);
        source.create(choice.id, effort);
    }

    private void updateComposer() {
        boolean ready = live(state) && state.ready && !state.selected.isEmpty();
        composer.setEnabled(ready);
        send.setEnabled(ready && !state.sending && !state.creating && !composer.getText().toString().trim().isEmpty());
        send.setText(state != null && state.sending ? "发送中" : "发送");
        stop.setVisibility(state != null && state.busy ? VISIBLE : GONE);
        stop.setEnabled(ready && state.busy);
    }

    private void render(MaiCodexConversations.Snapshot next) {
        if (disposed) return;
        MaiCodexConversations.Snapshot previous = state;
        boolean ownerChanged = previous == null || next == null || previous.epoch != next.epoch
            || !previous.selected.equals(next.selected);
        ScrollAnchor anchor = captureScroll();
        rememberScroll();
        if (ownerChanged) {
            closeDialog(); menu.close(); decisions.clear();
            pendingDraftRevision = 0;
            userScrolling = false;
        }
        state = next;
        String error = !initializationError.isEmpty() ? initializationError : next == null ? "" : next.error;
        String note = !error.isEmpty() ? error : next == null ? "正在连接 Codex…"
            : !next.ready ? "正在准备 Codex…" : next.creating ? "正在创建会话…"
            : next.loading ? "正在加载消息…" : next.busy ? "Codex 正在处理…" : "";
        setText(status, note);
        status.setTextColor(error.isEmpty() ? MaiChatTheme.SECONDARY : MaiChatTheme.DANGER);
        status.setVisibility(note.isEmpty() ? GONE : VISIBLE);
        retry.setVisibility(!error.isEmpty() || next != null && !next.ready ? VISIBLE : GONE);
        session.setEnabled(live(next) && !next.creating);
        create.setEnabled(live(next) && next.ready && !next.creating && !next.choices.isEmpty());
        model.setEnabled(live(next) && next.ready && !next.creating && !next.choices.isEmpty());
        String title = "Codex 会话";
        if (next != null) for (MaiCodexConversations.Session item : next.sessions)
            if (item.id.equals(next.selected)) { title = item.title.isEmpty() ? "未命名会话" : item.title; break; }
        setText(session, title + " ▾");
        setText(model, next == null || next.choices.isEmpty() ? "尚无可用模型" : next.model.isEmpty() ? "选择模型 ▾" : next.model
            + (next.effort.isEmpty() ? "" : " · " + next.effort) + " ▾");
        older.setVisibility(next != null && next.hasMore ? VISIBLE : GONE);
        older.setEnabled(live(next) && next.hasMore && !next.loading);
        older.setText(next != null && next.loading ? "正在加载…" : "加载更早的消息");
        // A worker snapshot may have been published before the latest UI edit.
        // Its receipt revision must catch up before it can replace that text;
        // rows, loading and other controls still consume every snapshot.
        boolean draftCurrent = next != null && next.draftRevision >= pendingDraftRevision;
        String draft = draftCurrent ? next.draft : composer.getText().toString();
        if (draftCurrent) pendingDraftRevision = 0;
        if (!composer.getText().toString().equals(draft)) {
            int start = composer.getSelectionStart(), end = composer.getSelectionEnd();
            applyingDraft = true;
            try {
                composer.setText(draft);
                if (!ownerChanged && start >= 0 && end >= 0)
                    composer.setSelection(Math.min(start, draft.length()), Math.min(end, draft.length()));
                else composer.setSelection(draft.length());
            } finally { applyingDraft = false; }
        }
        List<MessagePresentation> incoming = next == null ? Collections.emptyList() : next.rows;
        long signature = signature(incoming);
        boolean changed = ownerChanged || rowSignature != signature;
        rows = incoming;
        if (changed) {
            rowSignature = signature;
            ScrollAnchor restore = ownerChanged && next != null ? scrolls.get(next.selected) : anchor;
            following = restore == null || restore.following;
            long generation = ++renderGeneration;
            long touch = touchGeneration;
            adapter.notifyDataSetChanged();
            list.post(() -> {
                if (disposed || generation != renderGeneration || touch != touchGeneration) return;
                // A current pan/fling owns its position, including when live
                // data invalidates rows between gesture callbacks.
                if (userScrolling) return;
                if (following) list.latest(generation, touch);
                else if (restore != null) {
                    for (int i = 0; i < rows.size(); i++) if (rows.get(i).displayRowId.equals(restore.id)) {
                        list.setSelectionFromTop(i, restore.top); break;
                    }
                }
            });
        }
        empty.setVisibility(rows.isEmpty() ? VISIBLE : GONE);
        setText(empty, !error.isEmpty() ? error : next == null || !next.ready ? "正在加载会话…"
            : next.loading ? "正在加载消息…" : "发送消息，开始与 Codex 协作");
        menu.dismissIfStale();
        updateComposer();
        if (following) list.scheduleLatestAlignment();
    }

    private boolean atBottom() {
        if (adapter.getCount() == 0 || list.getChildCount() == 0) return true;
        View last = list.getChildAt(list.getChildCount() - 1);
        return list.getLastVisiblePosition() >= adapter.getCount() - 1
            && last.getBottom() <= list.getHeight() - list.getPaddingBottom() + dp(8);
    }

    private ScrollAnchor captureScroll() {
        int first = list.getFirstVisiblePosition();
        View child = list.getChildAt(0);
        return new ScrollAnchor(first >= 0 && first < rows.size() ? rows.get(first).displayRowId : "",
            child == null ? 0 : child.getTop(), following);
    }

    private void rememberScroll() {
        if (state != null && !state.selected.isEmpty()) scrolls.put(state.selected, captureScroll());
    }

    private void reading() {
        // Inspecting tools/history is an explicit reading action, even if the
        // list happened to be at its bottom before the expanded content arrived.
        following = false;
        touchGeneration++;
        rememberScroll();
    }

    private static final class ScrollAnchor {
        final String id;
        final int top;
        final boolean following;
        ScrollAnchor(String id, int top, boolean following) { this.id = id; this.top = top; this.following = following; }
    }

    private final class ConversationList extends ListView {
        private long alignmentToken;
        private boolean alignmentPosted;
        ConversationList() { super(activity); }
        @Override public boolean dispatchTouchEvent(MotionEvent event) {
            if (event.getActionMasked() == MotionEvent.ACTION_DOWN) {
                touchGeneration++;
                alignmentToken++; alignmentPosted = false;
            }
            return super.dispatchTouchEvent(event);
        }
        @Override protected void onLayout(boolean changed, int left, int top, int right, int bottom) {
            super.onLayout(changed, left, top, right, bottom);
            // Streaming Markdown can finish measuring after the first latest
            // callback. Correct only measured overflow, never infer user intent
            // from these programmatic layout scroll notifications.
            scheduleLatestAlignment();
        }
        void latest(long generation, long touch) {
            if (rows.isEmpty() || !following || userScrolling) return;
            int target = rows.size() - 1;
            setSelection(target);
            postOnAnimation(() -> {
                if (disposed || generation != renderGeneration || touch != touchGeneration || target != rows.size() - 1) return;
                scheduleLatestAlignment();
            });
        }
        void scheduleLatestAlignment() {
            if (alignmentPosted || disposed || !foreground || !following || userScrolling || rows.isEmpty()
                || getHeight() <= getPaddingTop() + getPaddingBottom()) return;
            int target = rows.size() - 1;
            View measured = getChildAt(target - getFirstVisiblePosition());
            int bottom = getHeight() - getPaddingBottom();
            if (getLastVisiblePosition() != target || measured == null || measured.getBottom() <= bottom + 1) return;
            long token = ++alignmentToken, generation = renderGeneration, touch = touchGeneration;
            alignmentPosted = true;
            postOnAnimation(() -> {
                if (token != alignmentToken) return;
                alignmentPosted = false;
                if (disposed || !foreground || !following || userScrolling || generation != renderGeneration
                    || touch != touchGeneration || target != rows.size() - 1) return;
                View last = getChildAt(target - getFirstVisiblePosition());
                int viewportBottom = getHeight() - getPaddingBottom();
                if (getLastVisiblePosition() != target || last == null || last.getBottom() <= viewportBottom + 1) return;
                int offset = viewportBottom - getPaddingTop() - last.getHeight();
                if (last.getTop() != getPaddingTop() + offset) setSelectionFromTop(target, offset);
            });
        }
    }

    private final class Rows extends BaseAdapter {
        @Override public int getCount() { return rows.size(); }
        @Override public MessagePresentation getItem(int position) { return rows.get(position); }
        @Override public long getItemId(int position) { return position; }
        @Override public View getView(int position, View convert, ViewGroup parent) {
            MessageRowView row = convert instanceof MessageRowView ? (MessageRowView) convert : null;
            // A new selection epoch must create a new renderer lease even for A/B/A
            // where a recycled row has the same display identity and generation.
            if (row == null || !(row.actions() instanceof RowActions) || ((RowActions) row.actions()).owner.epoch != state.epoch
                || ((RowActions) row.actions()).differentSource(getItem(position)))
                row = new MessageRowView(activity, new RowActions(state), menu, activity.messageArtifacts());
            row.setLayoutParams(new AbsListView.LayoutParams(-1, -2));
            row.bind(withPending(getItem(position)));
            return row;
        }
    }

    private MessagePresentation withPending(MessagePresentation value) {
        if (decisions.isEmpty()) return value;
        List<MessagePresentation.Block> blocks = new ArrayList<>();
        boolean changed = false;
        for (MessagePresentation.Block raw : value.blocks) {
            if (raw instanceof MessagePresentation.DecisionBlock && decisions.contains(((MessagePresentation.DecisionBlock) raw).targetId)) {
                MessagePresentation.DecisionBlock block = (MessagePresentation.DecisionBlock) raw;
                raw = new MessagePresentation.DecisionBlock(block.key, block.source, block.revision, block.kind,
                    MessagePresentation.DecisionState.SENDING, block.targetId, block.title, block.description, block.options);
                changed = true;
            }
            blocks.add(raw);
        }
        return !changed ? value : new MessagePresentation(value.visibleScope, value.source, value.displayRowId,
            value.createdAtMillis, value.direction, value.delivery, blocks, value.actions, value.copyBody, value.copyInfo,
            value.forward, value.metadataOwner);
    }

    // One memory-only lease per recycled row. The renderer's weak callback guards
    // its actual attached binding; source.current additionally guards account/epoch.
    private final class RowActions implements MessageRowActions {
        final MaiCodexConversations.Snapshot owner;
        private MessagePresentation.Binding binding;
        private BooleanSupplier viewCurrent = () -> false;
        RowActions(MaiCodexConversations.Snapshot owner) { this.owner = owner; }
        boolean differentSource(MessagePresentation value) {
            return binding != null && binding.displayRowId.equals(value.displayRowId) && !binding.source.equals(value.source);
        }
        @Override public void lifetime(MessagePresentation.Binding value, BooleanSupplier currentView) {
            binding = value; viewCurrent = currentView;
        }
        @Override public boolean current(MessagePresentation.Binding value) {
            return binding == value && viewCurrent.getAsBoolean() && live(owner)
                && state != null && state.epoch == owner.epoch;
        }
        @Override public boolean ownerCurrentForWorker(MessagePresentation.Binding value) { return false; }
        @Override public void perform(MessagePresentation.Action action, MessagePresentation value,
                                      MessagePresentation.Binding clicked, String blockKey) {
            if (!current(clicked) || !value.enabled(action)) return;
            if (action == MessagePresentation.Action.QUOTE) {
                String quote = "> " + value.copyBody.replace("\n", "\n> ") + "\n\n";
                composer.getText().insert(Math.max(0, composer.getSelectionStart()), quote);
                composer.requestFocus();
            } else if (action == MessagePresentation.Action.COPY_BODY || action == MessagePresentation.Action.COPY_INFO) {
                ClipboardManager clipboard = (ClipboardManager) activity.getSystemService(Context.CLIPBOARD_SERVICE);
                if (clipboard != null) clipboard.setPrimaryClip(ClipData.newPlainText("Codex", action == MessagePresentation.Action.COPY_BODY ? value.copyBody : value.copyInfo));
            }
        }
        @Override public void disclosure(MessagePresentation.Binding clicked, String key, boolean expanded,
                                         Consumer<MessagePresentation> updated) {
            if (current(clicked)) { reading(); source.disclose(key, expanded, owner.epoch); }
            else recoverRows();
        }
        @Override public void requestToolField(MessagePresentation.Binding clicked, MessagePresentation.ToolField field, boolean restart) {
            if (current(clicked)) { reading(); source.detail(field.source, field.name, restart, owner.epoch); }
            // A rejected stale field request has no loading snapshot to repaint
            // the renderer's temporarily disabled button.
            recoverRows();
        }
        @Override public void requestToolField(MessagePresentation.Binding clicked, MessagePresentation.ToolField field) {
            // The two-argument entry is the common renderer's automatic read
            // after bind/attach. Only its explicit three-argument click entry
            // changes the user's reading intent.
            if (current(clicked)) source.detail(field.source, field.name, false, owner.epoch);
        }
        @Override public void decide(MessagePresentation.Binding clicked, MessagePresentation.DecisionBlock block,
                                     MessagePresentation.DecisionOption option) {
            if (!current(clicked) || !option.enabled || block.state != MessagePresentation.DecisionState.AVAILABLE
                || decisions.contains(block.targetId)) { recoverRows(); return; }
            if (block.kind == MessagePresentation.DecisionKind.QUESTION) {
                // The row lease may predate a later live question in the same
                // epoch. Read its current common DTO after validating that lease.
                showQuestion(state, clicked, this, block); return;
            }
            decisions.add(block.targetId);
            recoverRows();
            source.decide(block.targetId, option.actionId, owner.epoch, accepted -> {
                if (!live(owner)) return;
                decisions.remove(block.targetId);
                recoverRows();
                if (!accepted) toast("操作未被接受，请重试");
            });
        }
    }

    private void recoverRows() { if (!disposed) list.post(() -> { if (!disposed) adapter.notifyDataSetChanged(); }); }

    private void showSessions() {
        MaiCodexConversations.Snapshot owner = state;
        if (!live(owner)) return;
        String[] titles = new String[owner.sessions.size()];
        for (int i = 0; i < titles.length; i++) {
            MaiCodexConversations.Session item = owner.sessions.get(i);
            titles[i] = (item.id.equals(owner.selected) ? "✓ " : "") + (item.title.isEmpty() ? "未命名会话" : item.title) + (item.busy ? " · 处理中" : "");
        }
        AlertDialog shown = new AlertDialog.Builder(activity).setTitle("Codex 会话")
            .setItems(titles, (ignored, index) -> { if (live(owner)) source.select(owner.sessions.get(index).id); })
            .setPositiveButton("新建会话", (ignored, which) -> createSession(owner))
            .setNegativeButton("关闭", null).create();
        showDialog(shown);
    }

    private void showModels() {
        MaiCodexConversations.Snapshot owner = state;
        if (!live(owner) || owner.choices.isEmpty()) return;
        String[] titles = new String[owner.choices.size()];
        for (int i = 0; i < titles.length; i++) {
            MaiCodexConversations.Choice item = owner.choices.get(i);
            titles[i] = (item.id.equals(owner.model) ? "✓ " : "") + item.id + (item.provider.isEmpty() ? "" : " · " + item.provider);
        }
        AlertDialog shown = new AlertDialog.Builder(activity).setTitle("选择模型")
            .setItems(titles, (ignored, index) -> {
                if (!live(owner)) return;
                MaiCodexConversations.Choice choice = owner.choices.get(index);
                // Post after dismissal so the single dialog owner cannot dismiss
                // the next chooser while releasing the previous one.
                post(() -> showEfforts(owner, choice));
            }).setNegativeButton("取消", null).create();
        showDialog(shown);
    }

    private void showEfforts(MaiCodexConversations.Snapshot owner, MaiCodexConversations.Choice choice) {
        if (!live(owner)) return;
        if (choice.efforts.isEmpty()) { source.selectModel(choice.id, "", owner.epoch); return; }
        String[] titles = choice.efforts.toArray(new String[0]);
        AlertDialog shown = new AlertDialog.Builder(activity).setTitle("推理强度 · " + choice.id)
            .setItems(titles, (ignored, index) -> { if (live(owner)) source.selectModel(choice.id, titles[index], owner.epoch); })
            .setNegativeButton("取消", null).create();
        showDialog(shown);
    }

    private void showQuestion(MaiCodexConversations.Snapshot owner, MessagePresentation.Binding clicked,
                              RowActions actions, MessagePresentation.DecisionBlock block) {
        JSONObject request = owner.questions.get(block.targetId);
        if (request == null) { recoverRows(); toast("问题已失效，请刷新后重试"); return; }
        // This is the common display DTO, whose fields have already been
        // separated from the native runtime's private request payload.
        JSONArray questions = request.optJSONArray("fields");
        if (questions == null) { recoverRows(); toast("问题内容暂不可用"); return; }
        LinearLayout form = new LinearLayout(activity);
        form.setOrientation(VERTICAL);
        form.setPadding(dp(20), dp(8), dp(20), dp(8));
        List<QuestionInput> inputs = new ArrayList<>();
        for (int i = 0; i < questions.length(); i++) {
            JSONObject question = questions.optJSONObject(i);
            if (question == null) continue;
            QuestionInput input = new QuestionInput(question);
            inputs.add(input);
            form.addView(input.container, new LayoutParams(-1, -2));
        }
        if (inputs.isEmpty()) { recoverRows(); toast("问题内容暂不可用"); return; }
        TextView failure = label("", MaiChatTypographyTokens.Role.DETAIL, MaiChatTheme.DANGER);
        form.addView(failure, new LayoutParams(-1, -2));
        ScrollView scroll = new ScrollView(activity);
        scroll.addView(form);
        AlertDialog shown = new AlertDialog.Builder(activity).setTitle(block.title.isEmpty() ? "Codex 需要你的回答" : block.title)
            .setView(scroll).setNegativeButton("取消", null).setPositiveButton("提交", null).create();
        showDialog(shown);
        shown.getButton(AlertDialog.BUTTON_POSITIVE).setOnClickListener(view -> {
            if (!actions.current(clicked) || decisions.contains(block.targetId)) { shown.dismiss(); return; }
            JSONArray answers = new JSONArray();
            for (QuestionInput input : inputs) {
                String answer = input.answer();
                if (answer.trim().isEmpty()) { failure.setText("请完成每个问题后再提交"); return; }
                answers.put(new JSONArray().put(answer));
            }
            decisions.add(block.targetId);
            shown.getButton(AlertDialog.BUTTON_POSITIVE).setEnabled(false);
            shown.getButton(AlertDialog.BUTTON_NEGATIVE).setEnabled(false);
            shown.setCancelable(false);
            for (QuestionInput input : inputs) input.enabled(false);
            recoverRows();
            source.answer(block.targetId, answers, owner.epoch, accepted -> {
                if (!live(owner)) return;
                decisions.remove(block.targetId);
                recoverRows();
                if (accepted) shown.dismiss();
                else {
                    failure.setText("回答未被接受，请重试");
                    shown.getButton(AlertDialog.BUTTON_POSITIVE).setEnabled(true);
                    shown.getButton(AlertDialog.BUTTON_NEGATIVE).setEnabled(true);
                    shown.setCancelable(true);
                    for (QuestionInput input : inputs) input.enabled(true);
                }
            });
        });
    }

    private final class QuestionInput {
        final LinearLayout container = new LinearLayout(activity);
        final RadioGroup options = new RadioGroup(activity);
        final List<String> labels = new ArrayList<>();
        final EditText text = new EditText(activity);
        int otherId = -1;
        QuestionInput(JSONObject question) {
            container.setOrientation(VERTICAL);
            container.setPadding(0, dp(8), 0, dp(12));
            String header = question.optString("header");
            if (!header.isEmpty()) container.addView(label(header, MaiChatTypographyTokens.Role.BODY, MaiChatTheme.TEXT));
            container.addView(label(question.optString("prompt", question.optString("question")), MaiChatTypographyTokens.Role.BODY, MaiChatTheme.TEXT));
            JSONArray values = question.optJSONArray("options");
            if (values != null) for (int i = 0; i < values.length(); i++) {
                JSONObject option = values.optJSONObject(i);
                if (option == null) continue;
                String title = option.optString("label");
                String detail = option.optString("description");
                labels.add(title);
                RadioButton radio = new RadioButton(activity);
                radio.setId(View.generateViewId());
                radio.setTag(title);
                radio.setText(title + (detail.isEmpty() ? "" : "\n" + detail));
                MaiChatTypography.apply(radio, MaiChatTypographyTokens.Role.DETAIL);
                radio.setTextColor(MaiChatTheme.TEXT);
                radio.setMinHeight(dp(48));
                options.addView(radio, new RadioGroup.LayoutParams(-1, -2));
            }
            boolean free = labels.isEmpty();
            if (!free && question.optBoolean("allowOther", question.optBoolean("isOther", false))) {
                RadioButton other = new RadioButton(activity);
                otherId = View.generateViewId(); other.setId(otherId); other.setText("其他");
                MaiChatTypography.apply(other, MaiChatTypographyTokens.Role.DETAIL);
                other.setTextColor(MaiChatTheme.TEXT); other.setMinHeight(dp(48));
                options.addView(other, new RadioGroup.LayoutParams(-1, -2));
            }
            container.addView(options, new LayoutParams(-1, -2));
            MaiChatTypography.apply(text, MaiChatTypographyTokens.Role.BODY);
            text.setTextColor(MaiChatTheme.TEXT);
            text.setHintTextColor(MaiChatTheme.SECONDARY);
            text.setHint("请输入回答"); text.setMinHeight(dp(48)); text.setSaveEnabled(false);
            // Secret responses exist only in this transient field and native call;
            // Android view-state persistence and ordinary composer drafts are excluded.
            boolean secret = question.optBoolean("secret", question.optBoolean("isSecret", false));
            text.setInputType(InputType.TYPE_CLASS_TEXT | (secret ? InputType.TYPE_TEXT_VARIATION_PASSWORD : InputType.TYPE_TEXT_FLAG_MULTI_LINE));
            text.setVisibility(free ? VISIBLE : GONE);
            if (free || otherId != -1) container.addView(text, new LayoutParams(-1, -2));
            options.setOnCheckedChangeListener((group, checked) -> text.setVisibility(checked == otherId ? VISIBLE : GONE));
        }
        String answer() {
            if (labels.isEmpty() || options.getCheckedRadioButtonId() == otherId) return text.getText().toString();
            View chosen = options.findViewById(options.getCheckedRadioButtonId());
            return chosen != null && chosen.getTag() instanceof String ? (String) chosen.getTag() : "";
        }
        void enabled(boolean enabled) {
            text.setEnabled(enabled);
            for (int i = 0; i < options.getChildCount(); i++) options.getChildAt(i).setEnabled(enabled);
        }
    }

    private void showDialog(AlertDialog shown) {
        closeDialog(); menu.close();
        dialog = shown;
        shown.setOnDismissListener(ignored -> {
            if (dialog == shown) dialog = null;
            recoverRows();
        });
        shown.show();
    }

    private void closeDialog() {
        AlertDialog old = dialog; dialog = null;
        if (old != null) old.dismiss();
    }

    private static long signature(List<MessagePresentation> values) {
        long result = 1;
        for (MessagePresentation value : values) {
            result = result * 31 + value.displayRowId.hashCode();
            result = result * 31 + value.source.hashCode();
            result = result * 31 + value.copyBody.hashCode();
            result = result * 31 + value.copyInfo.hashCode();
            result = result * 31 + value.createdAtMillis;
            result = result * 31 + value.actions.hashCode();
            result = result * 31 + value.delivery.ordinal();
            for (MessagePresentation.Block block : value.blocks) result = result * 31 + blockSignature(block);
        }
        return result;
    }

    private static long blockSignature(MessagePresentation.Block block) {
        long result = block.key.hashCode() * 31L + block.revision;
        if (block instanceof MessagePresentation.Text) {
            MessagePresentation.Text text = (MessagePresentation.Text) block;
            return result * 31 + text.raw.hashCode() + (text.streaming ? 1 : 0);
        }
        if (block instanceof MessagePresentation.Metadata) return result * 31 + ((MessagePresentation.Metadata) block).text.hashCode();
        if (block instanceof MessagePresentation.ToolRun) {
            MessagePresentation.ToolRun run = (MessagePresentation.ToolRun) block;
            result = result * 31 + run.title.hashCode() + run.phase.hashCode() + (run.expanded ? 1 : 0);
            for (MessagePresentation.Tool tool : run.calls) result = result * 31 + blockSignature(tool);
        } else if (block instanceof MessagePresentation.Tool) {
            MessagePresentation.Tool tool = (MessagePresentation.Tool) block;
            result = result * 31 + tool.title.hashCode() + tool.phase.hashCode() + tool.statusLabel.hashCode()
                + tool.metadata.hashCode() + tool.note.hashCode() + tool.detailText.hashCode() + (tool.expanded ? 1 : 0);
            for (MessagePresentation.ToolField field : tool.fields) result = result * 31 + field.name.hashCode()
                + field.shown.hashCode() + field.error.hashCode() + field.sourceRevision.hashCode() + field.nextOffsetBytes
                + (field.loading ? 1 : 0) + (field.hasMore ? 2 : 0) + (field.readable ? 4 : 0) + (field.available ? 8 : 0);
        } else if (block instanceof MessagePresentation.DecisionBlock) {
            MessagePresentation.DecisionBlock decision = (MessagePresentation.DecisionBlock) block;
            result = result * 31 + decision.targetId.hashCode() + decision.state.ordinal() + decision.title.hashCode() + decision.description.hashCode();
            for (MessagePresentation.DecisionOption option : decision.options)
                result = result * 31 + option.actionId.hashCode() + option.label.hashCode() + (option.enabled ? 1 : 0);
        }
        return result;
    }

    private LinearLayout horizontal() { LinearLayout view = new LinearLayout(activity); view.setOrientation(HORIZONTAL); view.setGravity(Gravity.CENTER_VERTICAL); return view; }
    private TextView label(String text, MaiChatTypographyTokens.Role role, int color) { return MaiChatTheme.text(activity, text, role, color); }
    private Button button(String title, OnClickListener listener) {
        Button view = MaiChatTypography.button(activity);
        view.setText(title); view.setAllCaps(false);
        MaiChatTypography.apply(view, MaiChatTypographyTokens.Role.DETAIL);
        view.setTextColor(MaiChatTheme.ACCENT);
        view.setPadding(dp(4), 0, dp(4), 0);
        view.setBackground(MaiChatTheme.rounded(MaiChatTheme.GROUPED_PAGE, 12, activity));
        view.setOnClickListener(listener); return view;
    }
    private static void setText(TextView view, String value) { if (!TextUtils.equals(view.getText(), value)) view.setText(value); }
    private void toast(String value) { Toast.makeText(activity, value, Toast.LENGTH_SHORT).show(); }
    private int dp(int value) { return MaiChatTheme.dp(activity, value); }
}

// Cache-only extra regression. Current b2 APIs only: the native/read seam is
// owned, while Controller adoption, Panel/ListView and activity Views are real.
package com.kongshang.maichat;

import static org.junit.Assert.*;

import android.app.Activity;
import android.database.DataSetObserver;
import android.graphics.Bitmap;
import android.graphics.Canvas;
import android.os.Handler;
import android.os.Looper;
import android.view.View;
import android.view.ViewGroup;
import android.widget.ImageButton;
import android.widget.ListView;
import android.widget.TextView;
import java.util.ArrayList;
import java.util.List;
import java.util.concurrent.CompletableFuture;
import java.util.concurrent.TimeUnit;
import java.util.concurrent.atomic.AtomicInteger;
import java.util.function.BiConsumer;
import org.json.JSONArray;
import org.json.JSONObject;
import org.junit.After;
import org.junit.Before;
import org.junit.Test;
import org.junit.runner.RunWith;
import org.robolectric.Robolectric;
import org.robolectric.RobolectricTestRunner;
import org.robolectric.Shadows;
import org.robolectric.annotation.Config;
import org.robolectric.annotation.GraphicsMode;
import org.robolectric.annotation.Implementation;
import org.robolectric.annotation.Implements;
import org.robolectric.util.ReflectionHelpers;

@RunWith(RobolectricTestRunner.class)
@GraphicsMode(GraphicsMode.Mode.NATIVE)
@Config(sdk = 34, qualifiers = "w400dp-h800dp-mdpi", shadows = {
    AIAssistantActivityTailTest.OwnedNative.class,
    AIAssistantSessionDrawerTest.OwnedImageLoader.class})
public final class AIAssistantActivityTailTest {
    private static final String SESSION = "owned-tail-session";
    private static final String OTHER = "owned-tail-other";
    private static final String TURN = "msg_002";
    private static final String DONE = "OWNED_TAIL_COMPLETED_BODY";
    private static final String ROOT = "OWNED_TAIL_ROOT_BODY";
    private static final String STEER = "OWNED_TAIL_STEERING_BODY";
    private static final String CHILD = "OWNED_TAIL_CHILD_BODY";
    private Activity activity;
    private AIAssistantController controller;
    private AIAssistantPanel panel;
    private ListView list;
    private Reads reads;

    @Before public void setup() throws Exception {
        activity = Robolectric.buildActivity(Activity.class).setup().get();
        reads = new Reads();
        OwnedNative.snapshot = snapshot(SESSION, true, TURN, JSONObject.NULL, false, false);
        OwnedNative.snapshots.set(0);
        OwnedNative.clears.set(0);
        controller = new AIAssistantController(activity, "http://owned.invalid", reads);
        // Only startup readiness is supplied by the same owned seam as the
        // accepted retry13. Busy/pending/retry/tail state is never privately set.
        worker(() -> ReflectionHelpers.setField(controller, "ready", true));
        select(SESSION);
        panel = new AIAssistantPanel(activity, controller);
        activity.setContentView(panel);
        list = ReflectionHelpers.getField(panel, "list");
        show();
        body(ROOT); // Actual source must already be mounted before an absence/type assertion.
    }

    @After public void close() {
        if (panel != null) panel.setForeground(false);
        if (controller != null) controller.close();
        if (activity != null) activity.finish();
    }

    private void tapSurface(float x, float y) {
        View surface = (View) list.getParent();
        long now = android.os.SystemClock.uptimeMillis();
        for (int action : new int[]{android.view.MotionEvent.ACTION_DOWN, android.view.MotionEvent.ACTION_UP}) {
            android.view.MotionEvent event = android.view.MotionEvent.obtain(now, now + action * 60, action, x, y, 0);
            surface.dispatchTouchEvent(event);
            event.recycle();
        }
        Shadows.shadowOf(Looper.getMainLooper()).idle();
    }

    @Test public void continuousTypingKeepsVoiceAndLayoutStable() throws Exception {
        local(snapshot(SESSION, false, "", JSONObject.NULL, false, false), true);
        panel.composer.requestFocus();
        ImageButton voice = ReflectionHelpers.getField(panel, "voiceModeButton");
        android.graphics.drawable.Drawable glyph = voice.getDrawable();
        android.view.inputmethod.InputConnection ime =
            panel.composer.onCreateInputConnection(new android.view.inputmethod.EditorInfo());
        assertTrue(ime.setComposingText("ni", 1));
        assertTrue(ime.commitText("你", 1));
        layout();
        int before = panel.composer.getHeight();
        int requests = 0;
        for (int i = 0; i < 12; ++i) {
            assertTrue(ime.commitText("a", 1));
            if (panel.composer.isLayoutRequested()) requests++;
            layout();
            assertEquals(1, panel.composer.getLineCount());
            assertEquals(before, panel.composer.getHeight());
            assertSame(glyph, voice.getDrawable());
            assertEquals(View.VISIBLE, voice.getVisibility());
        }
        assertEquals("你" + "a".repeat(12), panel.composer.getText().toString());
        assertEquals(0, requests);
        assertTrue(ime.commitText("继续输入长文本".repeat(10), 1));
        layout();
        assertTrue(panel.composer.getHeight() > before);
        panel.composer.setText("");
        layout();
        assertEquals(before, panel.composer.getHeight());
    }

    @Test public void composerDraftKeepsPlusAndKeyboardSend() throws Exception {
        local(snapshot(SESSION, false, "", JSONObject.NULL, false, false), true);
        panel.composer.requestFocus();
        panel.composer.setText("草稿");
        layout();
        View plus = descendants(panel).stream().filter(v -> description(v).equals("展开更多功能")).findFirst().orElse(null);
        assertNotNull(plus);
        assertTrue(plus.isShown());
        assertFalse(panel.send.isShown());
        // Compact artwork still has the full keyboard/attachment hit area.
        assertEquals(10, panel.getWidth() - plus.getRight());
        assertEquals(44, plus.getWidth());
        assertEquals(44, plus.getHeight());
        assertEquals("可按住 转文字", panel.composer.getHint().toString());
        android.view.inputmethod.EditorInfo info = new android.view.inputmethod.EditorInfo();
        assertNotNull(panel.composer.onCreateInputConnection(info));
        assertEquals(android.view.inputmethod.EditorInfo.IME_ACTION_SEND,
            info.imeOptions & android.view.inputmethod.EditorInfo.IME_MASK_ACTION);
        assertEquals(0, info.imeOptions & android.view.inputmethod.EditorInfo.IME_FLAG_NO_ENTER_ACTION);
        AIAssistantActionMenuTest.captureMenu(panel, "creator-draft.png");
        assertTrue(plus.performClick());
        Shadows.shadowOf(Looper.getMainLooper()).idleFor(java.time.Duration.ofMillis(250));
        layout();
        assertTrue(panel.findViewWithTag("ai-attachment-panel").isShown());
        AIAssistantActionMenuTest.captureMenu(panel, "creator-grid.png");
        layout();
        assertFalse(panel.composer.hasFocus());
        assertEquals("草稿", panel.composer.getText().toString());
        tapSurface(6, 10);
        assertFalse((Boolean) ReflectionHelpers.getField(panel, "attachmentPanelVisible"));
        assertEquals("草稿", panel.composer.getText().toString());
    }

    @Test public void tappingEmptySpaceInsideTheFullWidthReplyReleasesFocus() throws Exception {
        panel.composer.requestFocus();
        panel.composer.setText("保留输入");
        layout();
        assertTrue(panel.composer.hasFocus());
        View row = body(ROOT);
        // Incoming rows span the list. Tap the blank right end of their copy target.
        tapSurface(list.getWidth() - list.getPaddingRight() - 5, row.getTop() + row.getHeight() / 2f);
        assertFalse(panel.composer.hasFocus());
        assertEquals("保留输入", panel.composer.getText().toString());
    }

    @Test public void selectedSessionShowsTaskClockAndDividersWithoutUsageChrome() {
        View tasks = panel.findViewWithTag("ai-session-tasks-entry");
        assertNotNull(tasks);
        assertEquals(View.VISIBLE, tasks.getVisibility());
        assertEquals("定时任务", tasks.getContentDescription());
        assertNull(panel.findViewWithTag("ai-context-usage"));
        assertNull(panel.findViewWithTag("ai-context-usage-bar"));
        assertEquals(0, list.getDividerHeight());
        Bitmap rows = Bitmap.createBitmap(list.getWidth(), list.getHeight(), Bitmap.Config.ARGB_8888);
        try {
            Canvas canvas = new Canvas(rows);
            canvas.drawColor(MaiChatTheme.PANEL);
            list.draw(canvas);
            assertTrue(list.getChildCount() >= 2);
            assertEquals(0, list.getFirstVisiblePosition());
            for (int i = 0; i < list.getChildCount(); ++i) {
                View row = list.getChildAt(i);
                if (row instanceof ActivityBubbleView) {
                    assertEquals(list.getChildAt(i - 1).getBottom(), row.getTop());
                } else {
                    assertEquals(i == 0 ? 0 : 28, row.getPaddingTop());
                    if (i > 0) assertNotEquals(MaiChatTheme.PANEL,
                        rows.getPixel(rows.getWidth() / 2, row.getTop() + 14));
                }
            }
        } finally { rows.recycle(); }
    }

    @Test public void busyWithoutPromptNeverCreatesTheFirstRow() throws Exception {
        List<JSONObject> rows = new ArrayList<>();
        assertFalse(AIAssistantMessagePresentation.hasTurnPrompt(rows, TURN));
        rows.add(message(SESSION, "previous", DONE, 10, false));
        rows.add(message(SESSION, TURN, "", 20, true));
        assertFalse(AIAssistantMessagePresentation.hasTurnPrompt(rows, TURN));
        rows.add(1, message(SESSION, "prompt", "hello", 15, false).put("role", "user").put("turnId", TURN));
        assertTrue(AIAssistantMessagePresentation.hasTurnPrompt(rows, TURN));
        assertFalse(AIAssistantMessagePresentation.hasTurnPrompt(rows, "later"));
    }

    @Test public void busyRootSteeringAndChildShareOneNeutralTailAfterRealBodyRows() throws Exception {
        JSONObject active = snapshot(SESSION, true, TURN, JSONObject.NULL, true, true);
        active.getJSONArray("messages").getJSONObject(1).put("created", System.currentTimeMillis() - 67000);
        local(active, true);
        body(DONE); body(ROOT); body(STEER); body(CHILD);
        ActivityBubbleView tail = singleTail();
        assertEquals("正在执行1分7秒，任务总耗时1分7秒", description(tail));
        String capture = System.getenv("MAICHAT_TEST_ACTIVITY_CAPTURE");
        if (capture != null && !capture.isEmpty()) {
            Bitmap screen = Bitmap.createBitmap(panel.getWidth(), panel.getHeight(), Bitmap.Config.ARGB_8888);
            try (java.io.FileOutputStream stream = new java.io.FileOutputStream(capture)) {
                panel.draw(new Canvas(screen));
                assertTrue(screen.compress(Bitmap.CompressFormat.PNG, 100, stream));
            } finally { screen.recycle(); }
        }
        assertSame("Tail belongs after all message rows, not inside the latest assistant",
            tail, list.getChildAt(list.getChildCount() - 1));
        assertEquals("One shared fixed-height activity widget", 42, tail.getHeight());
        assertTrue("The actual mounted tail has measurable width", tail.getWidth() > 8);
        assertNull("The neutral tail must not borrow an outgoing/body bubble background", tail.getBackground());
        Bitmap pixels = Bitmap.createBitmap(tail.getWidth(), tail.getHeight(), Bitmap.Config.ARGB_8888);
        try {
            tail.draw(new Canvas(pixels));
            assertEquals("Creation has no filled activity capsule",
                android.graphics.Color.TRANSPARENT, pixels.getPixel(1, tail.getHeight() / 2));
        } finally { pixels.recycle(); }
        assertNoPerMessageActivity(body(ROOT));
        assertNoPerMessageActivity(body(STEER));
        assertNoPerMessageActivity(body(CHILD));
    }

    @Test public void pendingAssistantDoesNotReserveAnEmptyRowBeforeProgress() throws Exception {
        JSONObject active = snapshot(SESSION, true, TURN, JSONObject.NULL, false, false);
        JSONArray rows = active.getJSONArray("messages");
        rows.getJSONObject(0).put("role", "user").put("turnId", TURN);
        rows.getJSONObject(0).getJSONArray("parts").getJSONObject(0).put("text", ROOT);
        rows.getJSONObject(1).put("parts", new JSONArray()
            .put(new JSONObject().put("kind","reasoning"))
            .put(new JSONObject().put("kind","text").put("text","  ")));
        // Start from a fresh remote page. Reusing the local test's completed
        // body would exercise protection against a regressing snapshot.
        assertTrue(AIAssistantMessagePresentation.emptyAssistant(rows.getJSONObject(1)));
        remote(active);
        assertEquals(2, list.getAdapter().getCount());
        assertEquals(list.getChildAt(0).getBottom(), singleTail().getTop());
    }

    @Test public void phaseAndPromptUseSeparateClocksWithoutAStopButtonInTheRow() throws Exception {
        JSONObject active = snapshot(SESSION, true, TURN, JSONObject.NULL, false, false);
        JSONArray rows = active.getJSONArray("messages");
        long now = System.currentTimeMillis();
        rows.getJSONObject(0).put("role", "user").put("turnId", TURN).put("created", now - 71000);
        rows.getJSONObject(1).put("created", now - 2000);
        local(active, true);
        assertEquals("正在执行2秒，任务总耗时1分11秒", description(singleTail()));
        assertTrue(panel.canStopCurrentTurn());
        assertFalse(descendants(panel).stream().anyMatch(v -> description(v).equals("停止")));
    }

    @Test public void desktopUsesOriginalTurnTimeAcrossDistinctMessageIds() throws Exception {
        JSONObject active = snapshot(SESSION, true, TURN, JSONObject.NULL, true, false);
        JSONArray rows = active.getJSONArray("messages");
        long now = System.currentTimeMillis();
        rows.getJSONObject(1).put("id", "cx_later").put("turnId", TURN).put("created", now - 1000);
        rows.getJSONObject(2).put("id", "cx_start").put("turnId", TURN).put("created", now - 7000);
        remote(active);
        assertEquals("正在执行7秒，任务总耗时7秒", description(singleTail()));
    }

    @Test public void childBusyAloneCannotCreateASelectedRootTail() throws Exception {
        JSONObject value = snapshot(SESSION, false, "", JSONObject.NULL, false, true);
        local(value, true);
        body(DONE); body(ROOT); body(CHILD);
        assertFalse(controller.state.busy());
        assertTrue("A busy child is not a second/root runtime", tails().isEmpty());
    }

    @Test public void retryMetadataUpdatesTheSameTailWithoutBodyRebindOrAdapterNotify() throws Exception {
        ActivityBubbleView tail = singleTail();
        View originalBody = body(ROOT);
        Object originalMessages = ReflectionHelpers.getField(panel, "messages");
        int hash = controller.state.messageHash, length = controller.state.messageLength;
        AtomicInteger notifications = observeAdapter();
        panel.composer.setText("Owned unsent tail draft");
        int snapshots = OwnedNative.snapshots.get();
        local(snapshot(SESSION, true, TURN, retry(SESSION, TURN, 2, 5, 200, false), false, false), false);
        assertSame(tail, singleTail());
        assertFinite(tail, 2, 5);
        assertSame(originalBody, body(ROOT));
        assertSame(originalMessages, ReflectionHelpers.getField(panel, "messages"));
        assertEquals(hash, controller.state.messageHash);
        assertEquals(length, controller.state.messageLength);
        assertEquals("Retry metadata must not notify/rebind the message adapter", 0, notifications.get());
        assertEquals(snapshots + 1, OwnedNative.snapshots.get());
        assertInputAndStop();
        local(snapshot(SESSION, true, TURN, retry(SESSION, TURN, 3, 0, 5000, true), false, false), false);
        assertSame(tail, singleTail());
        assertWaiting(tail, 3);
        assertSame(originalMessages, ReflectionHelpers.getField(panel, "messages"));
        assertEquals(hash, controller.state.messageHash);
        assertEquals(0, notifications.get());
        assertInputAndStop();
    }

    @Test public void unchangedRetainsAndExplicitNullClearsRetryOnTheSameBusyTail() throws Exception {
        local(snapshot(SESSION, true, TURN, retry(SESSION, TURN, 1, 5, 200, false), false, false), true);
        ActivityBubbleView tail = singleTail();
        AIAssistantController.State retained = controller.state;
        AtomicInteger notifications = observeAdapter();
        local(new JSONObject().put("ok", true).put("changed", false), false);
        assertSame(retained, controller.state);
        assertSame(tail, singleTail());
        assertFinite(tail, 1, 5);
        local(snapshot(SESSION, true, TURN, JSONObject.NULL, false, false), false);
        assertSame("Null retry clears progress, not the still-busy runtime tail", tail, singleTail());
        assertNoRetry(tail);
        assertTrue(description(tail), description(tail).startsWith("正在执行"));
        assertEquals(0, notifications.get());
    }

    @Test public void successFailureAndCancellationRemoveTheTail() throws Exception {
        for (String outcome : new String[]{"success", "error", "cancel"}) {
            local(snapshot(SESSION, true, TURN, retry(SESSION, TURN, 1, 5, 200, false), false, false), true);
            ActivityBubbleView previous = singleTail();
            JSONObject terminal = snapshot(SESSION, false, "", JSONObject.NULL, false, false);
            terminal.getJSONArray("messages").getJSONObject(1)
                .put("completed", outcome.equals("success") ? 8000 : 0);
            if (outcome.equals("error")) terminal.put("error", "Owned terminal transport failure");
            local(terminal, true);
            body(ROOT);
            assertTrue("Terminal " + outcome + " must remove the selected runtime tail", tails().isEmpty());
            assertFalse(previous.isAttachedToWindow() && previous.isShown());
        }
    }

    @Test public void completedRowsHaveNoLegacyPerMessageQuoteElapsedOrCopyFooter() throws Exception {
        local(snapshot(SESSION, false, "", JSONObject.NULL, false, false), true);
        body(DONE); body(ROOT);
        assertTrue(tails().isEmpty());
        for (int index = 0; index < list.getChildCount(); index++) {
            List<View> widgets = descendants(list.getChildAt(index));
            for (View widget : widgets) {
                String text = widget instanceof TextView ? ((TextView) widget).getText().toString() : "";
                String accessibility = description(widget);
                assertFalse("Legacy completed elapsed/copy footer: " + text,
                    text.contains("复制") && (text.contains("用时") || text.contains("已中断")));
                assertFalse("Legacy standalone quote footer", accessibility.equals("引用这条消息")
                    || text.contains("↩") && text.contains("引用"));
            }
        }
    }

    @Test public void remoteForwardedInputIsOneBubbleNotAComposerNotice() throws Exception {
        remote();
        String prompt = "LOCAL_PREVIEW_ONCE";
        JSONObject owner = owner();
        AIAssistantOutgoingQueue queue = new AIAssistantOutgoingQueue(new AIAssistantOutgoingQueue.Storage() {
            @Override public String read() { return ""; }
            @Override public boolean write(String value) { return true; }
        });
        String request = queue.enqueue(AIAssistantController.outgoingOwner(SESSION, owner),
            new JSONObject().put("session", SESSION).put("remote", owner)
                .put("operation", "enqueue").put("text", prompt));
        queue.transition(request, "dispatching", null);
        queue.transition(request, "forwarded", null);
        worker(() -> {
            ReflectionHelpers.setField(controller, "outgoingQueue", queue);
            ReflectionHelpers.callInstanceMethod(controller, "publishState");
        });
        show();
        View row = body(prompt);
        assertSame(list, row.getParent());
        ViewGroup pending = ReflectionHelpers.getField(panel, "pending");
        assertEquals(0, pending.getChildCount());
        queue.transition(request, "unknown", null);
        worker(() -> ReflectionHelpers.callInstanceMethod(controller, "publishState"));
        show();
        assertNull(findBody(prompt));
        assertTrue(pending.getChildCount() > 0);
    }

    @Test public void ordinarySelectionAndClearCannotCarryTheOldTailIntoAnotherOwner() throws Exception {
        ActivityBubbleView previous = singleTail();
        OwnedNative.snapshot = snapshot(OTHER, false, "", JSONObject.NULL, false, false);
        select(OTHER); show();
        assertEquals(OTHER, controller.state.selected);
        body(ROOT);
        assertTrue(tails().isEmpty());
        assertFalse(previous.isAttachedToWindow() && previous.isShown());
        JSONObject empty = snapshot(OTHER, false, "", JSONObject.NULL, false, false)
            .put("messages", new JSONArray());
        OwnedNative.snapshot = empty;
        CompletableFuture<Boolean> cleared = new CompletableFuture<>();
        controller.action("clear", new JSONObject().put("session", OTHER), () -> cleared.complete(true));
        barrier();
        assertTrue(cleared.get(3, TimeUnit.SECONDS));
        show();
        assertEquals(1, OwnedNative.clears.get());
        assertTrue(tails().isEmpty());
        assertNull(findBody(ROOT));
    }

    @Test public void remoteRetryUsesOneTailAndRejectsForeignOwnerAndOldTurnWithoutAnotherHistoryRead() throws Exception {
        remote();
        ActivityBubbleView tail = singleTail();
        View mounted = body(ROOT);
        Object messages = ReflectionHelpers.getField(panel, "messages");
        int hash = controller.state.messageHash;
        AtomicInteger notifications = observeAdapter();
        receipt(envelope("owned-tail-login", 10), remoteDelta(retry(SESSION, TURN, 2, 5, 200, false)));
        assertSame(tail, singleTail()); assertFinite(tail, 2, 5);
        receipt(envelope("obsolete-tail-login", 11), remoteDelta(retry(SESSION, TURN, 4, 5, 200, false)));
        assertFinite(tail, 2, 5);
        receipt(envelope("owned-tail-login", 12), remoteDelta(retry(SESSION, "msg_001", 4, 5, 200, false))
            .put("turnId", "msg_001"));
        assertFinite(tail, 2, 5);
        receipt(envelope("owned-tail-login", 13), remoteDelta(JSONObject.NULL).put("changed", false));
        assertFinite(tail, 2, 5);
        receipt(envelope("owned-tail-login", 14), remoteDelta(JSONObject.NULL));
        assertSame(tail, singleTail()); assertNoRetry(tail);
        assertSame(mounted, body(ROOT));
        assertSame(messages, ReflectionHelpers.getField(panel, "messages"));
        assertEquals(hash, controller.state.messageHash);
        assertEquals(0, notifications.get());
        assertEquals("Progress never requests another history page", 1, reads.histories.get());
    }

    private AtomicInteger observeAdapter() {
        AtomicInteger changes = new AtomicInteger();
        list.getAdapter().registerDataSetObserver(new DataSetObserver() {
            @Override public void onChanged() { changes.incrementAndGet(); }
        });
        return changes;
    }

    private void assertInputAndStop() {
        assertEquals("Owned unsent tail draft", panel.composer.getText().toString());
        assertTrue(panel.composer.isEnabled()); assertTrue(panel.composer.isFocusable());
        View send = ReflectionHelpers.getField(panel, "send");
        assertTrue(send.isEnabled());
        assertTrue(panel.canStopCurrentTurn());
        assertFalse(descendants(panel).stream().anyMatch(v -> description(v).equals("停止")));
        assertTrue(descendants(panel).stream().anyMatch(v -> description(v).equals("展开更多功能")));
    }

    private List<ActivityBubbleView> tails() {
        List<ActivityBubbleView> values = new ArrayList<>();
        for (View widget : descendants(list))
            if (widget instanceof ActivityBubbleView && widget.isAttachedToWindow() && widget.isShown())
                values.add((ActivityBubbleView) widget);
        return values;
    }

    private ActivityBubbleView singleTail() {
        body(ROOT);
        List<ActivityBubbleView> values = tails();
        assertEquals("Busy selected root must mount exactly one actual ActivityBubbleView tail", 1, values.size());
        ActivityBubbleView value = values.get(0);
        assertSame("Activity belongs to the list tail, never to a message/footer", list, value.getParent());
        assertSame(value, list.getChildAt(list.getChildCount() - 1));
        return value;
    }

    private void assertNoPerMessageActivity(View row) {
        for (View widget : descendants(row)) {
            assertFalse(widget instanceof ActivityBubbleView);
            if (widget instanceof TextView) {
                String text = ((TextView) widget).getText().toString();
                assertFalse("Runtime progress leaked into a source message: " + text,
                    text.contains("正在思考") || text.contains("正在重新连接模型") || text.contains("等待网络恢复，已保留当前任务"));
            }
        }
    }

    private View body(String source) {
        View found = findBody(source);
        assertNotNull("Actual owned source is mounted before tail assertions: " + source, found);
        return found;
    }

    private View findBody(String source) {
        if (list == null) return null;
        for (int index = 0; index < list.getChildCount(); index++) {
            View row = list.getChildAt(index);
            for (View widget : descendants(row)) {
                if (!widget.isShown()) continue;
                if (widget instanceof MarkdownContentView && ((MarkdownContentView) widget).getMarkdown().contains(source)) return row;
                if (widget instanceof TextView && ((TextView) widget).getText().toString().contains(source)) return row;
            }
        }
        return null;
    }

    private static List<View> descendants(View root) {
        List<View> result = new ArrayList<>(); result.add(root);
        if (root instanceof ViewGroup) for (int index = 0; index < ((ViewGroup) root).getChildCount(); index++)
            result.addAll(descendants(((ViewGroup) root).getChildAt(index)));
        return result;
    }

    private static String description(View view) { return view.getContentDescription() == null ? "" : view.getContentDescription().toString(); }
    private static void assertFinite(View tail, int attempt, int limit) {
        String value = description(tail);
        assertTrue(value, value.contains("重新连接模型") && value.contains(attempt + "/" + limit));
    }
    private static void assertWaiting(View tail, int attempt) {
        String value = description(tail);
        assertTrue(value, value.contains("等待网络恢复，已保留当前任务") && !value.contains("/0"));
    }
    private static void assertNoRetry(View tail) {
        String value = description(tail);
        assertFalse(value, value.contains("重新连接模型") || value.contains("等待网络恢复，已保留当前任务"));
    }

    private void local(JSONObject value, boolean layoutNow) throws Exception {
        OwnedNative.snapshot = new JSONObject(value.toString());
        worker(() -> ReflectionHelpers.callInstanceMethod(controller, "refresh",
            ReflectionHelpers.ClassParameter.from(boolean.class, false)));
        if (layoutNow) show(); else panel.onState(controller.state);
    }
    private void select(String session) throws Exception {
        CompletableFuture<Boolean> selected = new CompletableFuture<>();
        controller.select(session, selected::complete);
        barrier();
        assertTrue("Ordinary owner selection must finish", selected.get(3, TimeUnit.SECONDS));
    }
    private void remote() throws Exception {
        remote(snapshot(SESSION, true, TURN, JSONObject.NULL, false, false));
    }
    private void remote(JSONObject page) throws Exception {
        controller.acceptRemoteCatalog(new JSONArray().put(owner()), new JSONArray(), "android_phone");
        controller.selectRemote(owner(), accepted -> { }); barrier();
        assertNotNull(reads.completion);
        page.remove("changed");
        reads.completion.accept(page, ""); barrier(); barrier(); barrier();
        assertNotNull(controller.state.remoteSession); show(); body(ROOT);
    }
    private void receipt(JSONObject envelope, JSONObject value) throws Exception {
        controller.acceptRemotePayload(envelope, value); barrier(); panel.onState(controller.state);
    }
    private void show() {
        panel.onState(controller.state); Shadows.shadowOf(Looper.getMainLooper()).idle(); layout();
        Shadows.shadowOf(Looper.getMainLooper()).idle(); layout();
    }
    private void layout() {
        panel.measure(View.MeasureSpec.makeMeasureSpec(400, View.MeasureSpec.EXACTLY), View.MeasureSpec.makeMeasureSpec(800, View.MeasureSpec.EXACTLY));
        panel.layout(0, 0, 400, 800);
    }
    private void worker(Runnable action) throws Exception {
        Handler worker = ReflectionHelpers.getField(controller, "worker");
        CompletableFuture<Void> finished = new CompletableFuture<>();
        worker.post(() -> { try { action.run(); finished.complete(null); } catch (Throwable error) { finished.completeExceptionally(error); } });
        finished.get(3, TimeUnit.SECONDS); Shadows.shadowOf(Looper.getMainLooper()).idle();
    }
    private void barrier() throws Exception { worker(() -> { }); }

    private static JSONObject message(String session, String id, String text, long created, boolean active) throws Exception {
        return new JSONObject().put("id", id).put("sessionId", session).put("role", "assistant")
            .put("created", created).put("active", active).put("completed", active ? 0 : created + 1000)
            .put("parts", new JSONArray().put(new JSONObject().put("id", "owned-part-" + id)
                .put("kind", "text").put("text", text).put("created", created)));
    }
    private static JSONObject snapshot(String session, boolean busy, String turn, Object retry, boolean steering, boolean child) throws Exception {
        JSONArray roots = new JSONArray().put(message(session, "msg_001", DONE, 1000, false))
            .put(message(session, TURN, ROOT, 2000, busy));
        if (steering) roots.put(message(session, "msg_003", STEER, 3000, busy));
        JSONArray children = new JSONArray();
        if (child) children.put(message("owned-tail-child", "msg_004", CHILD, 4000, true));
        JSONArray sessions = new JSONArray().put(new JSONObject().put("id", session).put("busy", busy)
            .put("turnId", turn).put("model", "deepseek-flash"));
        if (child) sessions.put(new JSONObject().put("id", "owned-tail-child").put("busy", true).put("turnId", "msg_004"));
        return new JSONObject().put("ok", true).put("changed", true).put("sessions", sessions).put("messages", roots)
            .put("messageUpdates", new JSONArray()).put("permissions", new JSONArray()).put("questions", new JSONArray())
            .put("questionMessages", children).put("busy", busy).put("turnId", turn).put("modelRetry", retry);
    }
    private static JSONObject retry(String session, String turn, int attempt, int limit, long delay, boolean waiting) throws Exception {
        return new JSONObject().put("sessionId", session).put("turnId", turn).put("attempt", attempt).put("limit", limit)
            .put("delayMs", delay).put("waitingForConnection", waiting);
    }
    private static JSONObject owner() throws Exception {
        return new JSONObject().put("id", SESSION).put("device_slot", "owned-tail-desktop").put("device_id", "owned-tail-device")
            .put("login_session_id", "owned-tail-login").put("online", true).put("busy", true).put("turnId", TURN).put("model", "deepseek-flash");
    }
    private static JSONObject envelope(String login, long id) throws Exception {
        return new JSONObject().put("session_id", SESSION).put("from_slot", "owned-tail-desktop").put("from_login_session_id", login).put("id", id);
    }
    private static JSONObject remoteDelta(Object progress) throws Exception {
        return new JSONObject().put("ok", true).put("messages", new JSONArray()).put("busy", true).put("turnId", TURN).put("modelRetry", progress);
    }

    private static final class Reads implements AIAssistantController.SessionReads {
        final AtomicInteger histories = new AtomicInteger();
        volatile BiConsumer<JSONObject, String> completion;
        @Override public void history(JSONObject owner, String before, int limit, BiConsumer<JSONObject, String> completed) {
            histories.incrementAndGet(); completion = completed;
        }
        @Override public String command(JSONObject owner, JSONObject request, BiConsumer<String, String> sent,
                BiConsumer<JSONObject, JSONObject> received) {
            assertEquals("Only existing read-only metadata may be requested", "get_session", request.optString("action"));
            sent.accept("owned-tail-metadata", ""); return "owned-tail-metadata";
        }
    }
    @Implements(value = AIAssistantController.class, isInAndroidSdk = false)
    public static final class OwnedNative {
        static volatile JSONObject snapshot;
        static final AtomicInteger snapshots = new AtomicInteger(), clears = new AtomicInteger();
        @Implementation protected void initialize() { }
        @Implementation protected void setListener(AIAssistantController.Listener listener) { }
        @Implementation protected void clearListener(AIAssistantController.Listener listener) { }
        @Implementation protected boolean modelSettingsReady() { return true; }
        @Implementation protected JSONObject invokeNativeAgent(JSONObject request) throws Exception {
            assertNotSame(Looper.getMainLooper(), Looper.myLooper());
            if (request.optString("op").equals("clear")) {
                assertTrue(request.optString("session").equals(SESSION) || request.optString("session").equals(OTHER));
                clears.incrementAndGet(); return new JSONObject().put("ok", true);
            }
            assertEquals("No model, prompt, tool or mutable native operation", "snapshot", request.optString("op"));
            assertNotNull(snapshot); snapshots.incrementAndGet(); return new JSONObject(snapshot.toString());
        }
    }
}

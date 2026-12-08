// Real worker/snapshot adoption and production Creator rows. Only the native
// transport/startup and remote read boundary are owned; no model, SDK or clipboard.
package com.kongshang.maichat;

import static org.junit.Assert.*;

import android.app.Activity;
import android.database.DataSetObserver;
import android.os.Handler;
import android.os.Looper;
import android.view.View;
import android.widget.ImageButton;
import android.widget.ListView;
import android.widget.TextView;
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
    AIAssistantModelRetryTest.OwnedNative.class,
    AIAssistantSessionDrawerTest.OwnedImageLoader.class})
public final class AIAssistantModelRetryTest {
    private static final String SESSION = "owned-retry-session";
    private static final String TURN = "msg_002";
    private Activity activity;
    private AIAssistantController controller;
    private AIAssistantPanel panel;
    private ListView list;
    private Reads reads;

    @Before public void setup() throws Exception {
        activity = Robolectric.buildActivity(Activity.class).setup().get();
        reads = new Reads();
        OwnedNative.snapshot = null;
        OwnedNative.snapshots.set(0);
        OwnedNative.clears.set(0);
        controller = new AIAssistantController(activity, "http://owned.invalid", reads);
        worker(() -> {
            ReflectionHelpers.setField(controller, "selected", SESSION);
            ReflectionHelpers.setField(controller, "ready", true);
        });
        panel = new AIAssistantPanel(activity, controller);
        activity.setContentView(panel);
        list = ReflectionHelpers.getField(panel, "list");
        local(snapshot(SESSION, true, TURN, JSONObject.NULL));
        assertNotNull("The production active assistant row must be mounted", status());
    }

    @After public void close() {
        if (panel != null) panel.setForeground(false);
        if (controller != null) controller.close();
    }

    @Test public void localRetryUpdatesTheMountedThinkingRowWithoutRebindingMessages() throws Exception {
        View originalRow = row();
        View originalStatus = status();
        Object originalMessages = ReflectionHelpers.getField(panel, "messages");
        int hash = controller.state.messageHash;
        AtomicInteger notifications = new AtomicInteger();
        list.getAdapter().registerDataSetObserver(new DataSetObserver() {
            @Override public void onChanged() { notifications.incrementAndGet(); }
        });
        local(snapshot(SESSION, true, TURN, retry(SESSION, TURN, 2, 5, 500, false)), false);
        assertFiniteRetry(originalStatus, 2, 5);
        assertSame("Retry metadata must update the existing row", originalRow, row());
        assertSame(originalStatus, status());
        assertSame("Question/message projection must not rerun for retry-only metadata", originalMessages,
            ReflectionHelpers.getField(panel, "messages"));
        assertEquals(hash, controller.state.messageHash);
        assertEquals("Retry-only metadata must not notify/rebuild the message adapter", 0, notifications.get());
        assertEquals("Only the two explicit bounded snapshots are read", 2, OwnedNative.snapshots.get());
    }

    @Test public void waitingForConnectionKeepsTheDraftInputSendAndStopAvailable() throws Exception {
        panel.composer.setText("Owned unsent draft");
        local(snapshot(SESSION, true, TURN, retry(SESSION, TURN, 3, 0, 1000, true)), false);
        assertWaiting(status(), 3);
        assertEquals("Owned unsent draft", panel.composer.getText().toString());
        assertTrue(panel.composer.isEnabled());
        assertTrue(panel.composer.isFocusable());
        View send = ReflectionHelpers.getField(panel, "send");
        assertTrue("A recovery wait must not block explicit steering input", send.isEnabled());
        ImageButton stop = ReflectionHelpers.getField(panel, "attachmentOrStopButton");
        assertEquals(View.VISIBLE, stop.getVisibility());
        assertTrue("Stop remains actionable during Core's wait", stop.isEnabled());
        assertEquals("停止", stop.getContentDescription().toString());
    }

    @Test public void unchangedSnapshotRetainsRetryButChangedNullClearsItImmediately() throws Exception {
        local(snapshot(SESSION, true, TURN, retry(SESSION, TURN, 1, 4, 250, false)));
        assertFiniteRetry(status(), 1, 4);
        AIAssistantController.State retained = controller.state;
        local(new JSONObject().put("ok", true).put("changed", false), false);
        assertSame("changed=false carries no replacement retry value", retained, controller.state);
        assertFiniteRetry(status(), 1, 4);
        View original = status();
        local(snapshot(SESSION, true, TURN, JSONObject.NULL), false);
        assertSame("A null progress value updates the same active metadata view", original, status());
        assertNoRetry(status());
        assertTrue("The normal active status returns without a message rebind",
            statusText(status()).startsWith("思考中"));
    }

    @Test public void remoteMetadataMergesRetryAndNullWithoutAnotherHistoryRead() throws Exception {
        remote();
        receipt(envelope("owned-login", 10), remoteDelta(retry(SESSION, TURN, 2, 5, 500, false)));
        JSONObject progress = controller.state.data.optJSONObject("modelRetry");
        assertNotNull("A same-owner live snapshot must adopt typed retry metadata", progress);
        assertEquals(2, progress.getInt("attempt"));
        assertFiniteRetry(status(), 2, 5);
        View mounted = row();
        receipt(envelope("owned-login", 11), remoteDelta(JSONObject.NULL).put("changed", false));
        assertFiniteRetry(status(), 2, 5);
        receipt(envelope("owned-login", 12), remoteDelta(retry(SESSION, TURN, 4, 0, 1000, true)));
        assertWaiting(status(), 4);
        assertSame(mounted, row());
        receipt(envelope("owned-login", 13), remoteDelta(JSONObject.NULL));
        assertTrue("Explicit null clears the previous remote retry", controller.state.data.isNull("modelRetry"));
        assertNoRetry(status());
        assertEquals("Progress must not request another history page", 1, reads.histories.get());
    }

    @Test public void remoteOwnerAndOlderTurnCannotReplaceCurrentRetry() throws Exception {
        remote();
        receipt(envelope("owned-login", 10), remoteDelta(retry(SESSION, TURN, 2, 5, 500, false)));
        assertFiniteRetry(status(), 2, 5);
        String current = controller.state.data.getJSONObject("modelRetry").toString();
        receipt(envelope("old-login", 11), remoteDelta(retry(SESSION, TURN, 4, 5, 500, false)));
        assertEquals(current, controller.state.data.getJSONObject("modelRetry").toString());
        JSONObject older = remoteDelta(retry(SESSION, "msg_001", 4, 5, 500, false)).put("turnId", "msg_001");
        receipt(envelope("owned-login", 12), older);
        assertEquals("Dropping an older turn's busy state must drop its retry replacement too", current,
            controller.state.data.getJSONObject("modelRetry").toString());
        assertFiniteRetry(status(), 2, 5);
        assertEquals(1, reads.histories.get());
    }

    @Test public void foreignInvalidOrIdleTypedValuesAreNotDisplayed() throws Exception {
        Object[] invalid = {
            retry("other-session", TURN, 1, 5, 0, false),
            retry(SESSION, "other-turn", 1, 5, 0, false),
            retry(SESSION, TURN, 0, 5, 0, false),
            retry(SESSION, TURN, 6, 5, 0, false),
            retry(SESSION, TURN, 1, 0, 0, false),
            retry(SESSION, TURN, 1, 5, -1, false),
            retry(SESSION, TURN, 1, 5, 0, true),
            new JSONObject().put("sessionId", SESSION).put("turnId", TURN),
            "retrying 2/5"
        };
        for (Object value : invalid) {
            local(snapshot(SESSION, true, TURN, value));
            assertNoRetry(status());
        }
        local(snapshot(SESSION, false, TURN, retry(SESSION, TURN, 1, 5, 0, false)));
        assertEquals("Idle owners remove the activity tail", 0, tailCount());
        assertNoRetry(status(TURN));
    }

    @Test public void englishDetailCannotCreateARecoveryState() throws Exception {
        JSONObject value = snapshot(SESSION, true, TURN, JSONObject.NULL)
            .put("detail", "Retrying request attempt 2/5 after 500ms; waiting for connection");
        local(value);
        assertNoRetry(status());
        assertTrue(statusText(status()).startsWith("思考中"));
    }

    @Test public void successfulCompletionClearsTheExistingRecoveryStatus() throws Exception {
        terminal("success");
    }

    @Test public void terminalErrorClearsTheExistingRecoveryStatus() throws Exception {
        terminal("error");
    }

    @Test public void cancellationClearsTheExistingRecoveryStatus() throws Exception {
        terminal("cancel");
    }

    @Test public void steeringProgressUsesOnlyTheNewestActiveRootMessage() throws Exception {
        JSONObject value = snapshot(SESSION, true, TURN, retry(SESSION, TURN, 2, 5, 500, false));
        JSONObject newest = new JSONObject(value.getJSONArray("messages").getJSONObject(0).toString())
            .put("id", "msg_003").put("created", 1500);
        newest.getJSONArray("parts").getJSONObject(0).put("id", "owned-steered-text");
        value.getJSONArray("messages").put(newest);
        local(value);
        assertFiniteRetry(status(), 2, 5);
        assertNoRetry(status(TURN));
        assertNull("The older active segment has no historical footer", status(TURN));
        assertNull("The steering segment has no separate historical footer", status("msg_003"));
        assertEquals("Steering still has only one current activity tail", 1, tailCount());
        assertEquals(TURN, controller.state.modelRetry.turnId);
    }

    @Test public void clearAndSessionSwitchCannotCarryOldProgressIntoANewRow() throws Exception {
        local(snapshot(SESSION, true, TURN, retry(SESSION, TURN, 1, 3, 200, false)));
        assertFiniteRetry(status(), 1, 3);
        JSONObject empty = snapshot(SESSION, false, "", JSONObject.NULL).put("messages", new JSONArray());
        // A bounded snapshot is an incremental history read: an empty page does
        // not mean clear. Exercise the ordinary clear action, whose successful
        // owned native receipt resets the production page cache/generation.
        long reset = controller.state.data.optLong("historyResetGeneration");
        OwnedNative.snapshot = empty;
        CompletableFuture<Boolean> cleared = new CompletableFuture<>();
        controller.action("clear", new JSONObject().put("session", SESSION), () -> cleared.complete(true));
        barrier();
        assertTrue("The ordinary clear action must finish successfully", cleared.get(3, TimeUnit.SECONDS));
        assertEquals(1, OwnedNative.clears.get());
        assertEquals(reset + 1, controller.state.data.optLong("historyResetGeneration"));
        show();
        assertTrue("Cleared rows cannot retain a hidden active source", ((java.util.List<?>)
            ReflectionHelpers.getField(panel, "messages")).isEmpty());
        worker(() -> ReflectionHelpers.setField(controller, "selected", "owned-other-session"));
        local(snapshot("owned-other-session", true, TURN, retry(SESSION, TURN, 2, 3, 200, false)));
        assertNoRetry(status());
        assertEquals("owned-other-session", controller.state.selected);
    }

    @Test public void obsoleteAccountGenerationCannotAdoptALateRemoteRetryReceipt() throws Exception {
        remote();
        receipt(envelope("owned-login", 10), remoteDelta(retry(SESSION, TURN, 2, 5, 500, false)));
        assertFiniteRetry(status(), 2, 5);
        AIAssistantController.State accepted = controller.state;
        worker(() -> {
            // Simulate the ordinary account-owner invalidation without changing
            // any account credentials, login state or shared controller instance.
            ReflectionHelpers.setField(controller, "testEndpoint", null);
            ReflectionHelpers.setField(controller, "accountToolLoginGeneration",
                MaiChatAuthClient.shared(activity).accountSessionGeneration() - 1);
        });
        controller.acceptRemotePayload(envelope("owned-login", 11),
            remoteDelta(retry(SESSION, TURN, 4, 5, 500, false)));
        barrier();
        assertSame("An invalidated account owner cannot publish late retry metadata", accepted, controller.state);
    }

    private void local(JSONObject value) throws Exception { local(value, true); }

    private void local(JSONObject value, boolean layoutNow) throws Exception {
        OwnedNative.snapshot = new JSONObject(value.toString());
        worker(() -> ReflectionHelpers.callInstanceMethod(controller, "refresh",
            ReflectionHelpers.ClassParameter.from(boolean.class, false)));
        if (layoutNow) show();
        else panel.onState(controller.state); // Metadata must change before another layout/rebind.
    }

    private void terminal(String terminal) throws Exception {
        local(snapshot(SESSION, true, TURN, retry(SESSION, TURN, 1, 3, 200, false)));
        assertFiniteRetry(status(), 1, 3);
        JSONObject next = snapshot(SESSION, false, "", JSONObject.NULL);
        JSONObject message = next.getJSONArray("messages").getJSONObject(0);
        message.put("active", false).put("completed", terminal.equals("success") ? 2000 : 0);
        if (terminal.equals("error")) next.put("error", "Owned transport failure");
        local(next);
        assertEquals("Completed/error/cancelled owners have no activity tail", 0, tailCount());
        assertNoRetry(status(TURN));
    }

    private void remote() throws Exception {
        controller.acceptRemoteCatalog(new JSONArray().put(owner()), new JSONArray(), "android_phone");
        controller.selectRemote(owner(), accepted -> { });
        barrier();
        assertNotNull("Exercise the actual remote read selection", reads.completion);
        JSONObject initial = snapshot(SESSION, true, TURN, JSONObject.NULL);
        initial.remove("changed");
        reads.completion.accept(initial, "");
        barrier(); barrier(); barrier();
        assertNotNull("Owned remote selection must finish its real owner guards", controller.state.remoteSession);
        assertEquals(SESSION, controller.state.selected);
        show();
    }

    private void receipt(JSONObject envelope, JSONObject value) throws Exception {
        controller.acceptRemotePayload(envelope, value);
        barrier();
        panel.onState(controller.state); // Retry-only receipt cannot rely on another layout.
    }

    private void show() {
        panel.onState(controller.state);
        Shadows.shadowOf(Looper.getMainLooper()).idle();
        layout();
        Shadows.shadowOf(Looper.getMainLooper()).idle();
        layout();
    }

    private void layout() {
        panel.measure(View.MeasureSpec.makeMeasureSpec(400, View.MeasureSpec.EXACTLY),
            View.MeasureSpec.makeMeasureSpec(800, View.MeasureSpec.EXACTLY));
        panel.layout(0, 0, 400, 800);
    }

    private View row() { return row(TURN); }
    private View row(String id) {
        for (int index=0;index<list.getChildCount();index++) {
            Object item=list.getItemAtPosition(list.getFirstVisiblePosition()+index);
            if(item instanceof JSONObject && id.equals(((JSONObject)item).optString("id"))) return list.getChildAt(index);
        }
        throw new AssertionError("The owned original active message must be visibly mounted");
    }
    private int tailCount() {
        int count=0;
        for(int index=0;index<list.getCount();index++) {
            Object item=list.getItemAtPosition(index);
            if(item!=null && !(item instanceof JSONObject)) count++;
        }
        return count;
    }
    private View status() {
        assertEquals("Exactly one current activity tail",1,tailCount());
        for(int index=0;index<list.getChildCount();index++) {
            View child=list.getChildAt(index);
            if(child instanceof ActivityBubbleView) return child;
        }
        throw new AssertionError("The real common activity tail must be mounted");
    }
    // Historical message rows may contain literal text, but never the old
    // clickable thinking/elapsed/copy metadata footer. No clipboard action runs.
    private View status(String id) { return oldFooter(row(id)); }
    private static View oldFooter(View view) {
        if(view instanceof TextView && view.isClickable()) {
            String text=((TextView)view).getText().toString();
            if(text.startsWith("正在思考 ·") || text.startsWith("思考中") || text.startsWith("正在重试")
                || text.startsWith("等待网络连接") || text.startsWith("用时 ") || text.equals("已中断 · 复制")) return view;
        }
        if(view instanceof android.view.ViewGroup) for(int i=0;i<((android.view.ViewGroup)view).getChildCount();i++) {
            View found=oldFooter(((android.view.ViewGroup)view).getChildAt(i)); if(found!=null)return found;
        }
        return null;
    }
    private static String statusText(View view) {
        if(view==null)return "";
        return view instanceof TextView ? ((TextView)view).getText().toString()
            : view.getContentDescription()==null ? "" : view.getContentDescription().toString();
    }
    private static void assertFiniteRetry(View status,int attempt,int limit) {
        String text=statusText(status);
        assertTrue("Typed retry progress must replace the existing thinking line; actual="+text,
            text.contains("重试") && text.contains(attempt+"/"+limit));
    }
    private static void assertWaiting(View status,int attempt) {
        String text=statusText(status);
        assertTrue("Typed unbounded wait must be visible in the same thinking line; actual="+text,
            text.contains("等待网络连接") && text.contains(String.valueOf(attempt)) && !text.contains("/0"));
    }
    private static void assertNoRetry(View status) {
        String text=statusText(status);
        assertFalse("A stale/absent typed status cannot appear as recovery; actual="+text,
            text.contains("重试") || text.contains("等待网络连接"));
    }

    private void worker(Runnable action) throws Exception {
        Handler worker = ReflectionHelpers.getField(controller, "worker");
        CompletableFuture<Void> done = new CompletableFuture<>();
        worker.post(() -> {
            try { action.run(); done.complete(null); }
            catch (Throwable failure) { done.completeExceptionally(failure); }
        });
        done.get(3, TimeUnit.SECONDS);
        Shadows.shadowOf(Looper.getMainLooper()).idle();
    }

    private void barrier() throws Exception { worker(() -> { }); }

    private static JSONObject snapshot(String session, boolean busy, String turn, Object retry) throws Exception {
        JSONObject runtime = new JSONObject().put("id", session).put("busy", busy).put("turnId", turn)
            .put("model", "deepseek-flash");
        JSONObject message = new JSONObject().put("id", TURN).put("role", "assistant")
            .put("created", 1000).put("active", true).put("completed", 0).put("parts", new JSONArray().put(
                new JSONObject().put("id", "owned-retry-text").put("kind", "text").put("text", "Owned live answer")));
        return new JSONObject().put("ok", true).put("changed", true)
            .put("sessions", new JSONArray().put(runtime)).put("messages", new JSONArray().put(message))
            .put("messageUpdates", new JSONArray()).put("permissions", new JSONArray())
            .put("questions", new JSONArray()).put("questionMessages", new JSONArray())
            .put("busy", busy).put("turnId", turn).put("modelRetry", retry);
    }

    private static JSONObject retry(String session, String turn, int attempt, int limit, long delay, boolean waiting)
            throws Exception {
        return new JSONObject().put("sessionId", session).put("turnId", turn).put("attempt", attempt)
            .put("limit", limit).put("delayMs", delay).put("waitingForConnection", waiting);
    }

    private static JSONObject remoteDelta(Object progress) throws Exception {
        return new JSONObject().put("ok", true).put("messages", new JSONArray()).put("busy", true)
            .put("turnId", TURN).put("modelRetry", progress);
    }

    private static JSONObject owner() throws Exception {
        return new JSONObject().put("id", SESSION).put("device_slot", "owned-desktop")
            .put("device_id", "owned-device").put("login_session_id", "owned-login")
            .put("online", true).put("busy", true).put("turnId", TURN).put("model", "deepseek-flash");
    }

    private static JSONObject envelope(String login, long id) throws Exception {
        return new JSONObject().put("session_id", SESSION).put("from_slot", "owned-desktop")
            .put("from_login_session_id", login).put("id", id);
    }

    private static final class Reads implements AIAssistantController.SessionReads {
        final AtomicInteger histories = new AtomicInteger();
        volatile BiConsumer<JSONObject, String> completion;
        @Override public void history(JSONObject owner, String before, int limit,
                BiConsumer<JSONObject, String> completed) {
            histories.incrementAndGet(); completion = completed;
        }
        @Override public String command(JSONObject owner, JSONObject request,
                BiConsumer<String, String> sent, BiConsumer<JSONObject, JSONObject> received) {
            assertEquals("Only the existing read-only model metadata request is permitted", "get_session",
                request.optString("action"));
            sent.accept("owned-retry-metadata", "");
            return "owned-retry-metadata";
        }
    }

    @Implements(value = AIAssistantController.class, isInAndroidSdk = false)
    public static final class OwnedNative {
        static volatile JSONObject snapshot;
        static final AtomicInteger snapshots = new AtomicInteger();
        static final AtomicInteger clears = new AtomicInteger();
        @Implementation protected void initialize() { }
        @Implementation protected void setListener(AIAssistantController.Listener listener) { }
        @Implementation protected void clearListener(AIAssistantController.Listener listener) { }
        @Implementation protected boolean modelSettingsReady() { return true; }
        @Implementation protected JSONObject invokeNativeAgent(JSONObject request) throws Exception {
            assertNotSame("Snapshot transport stays off the UI thread", Looper.getMainLooper(), Looper.myLooper());
            if (request.optString("op").equals("clear")) {
                assertEquals("Only this fixture's owned local session can be cleared", SESSION, request.optString("session"));
                clears.incrementAndGet();
                return new JSONObject().put("ok", true);
            }
            assertEquals("No prompt/model/mutable native operation is allowed", "snapshot", request.optString("op"));
            assertNotNull("Every native read must have an explicit owned result", snapshot);
            snapshots.incrementAndGet();
            return new JSONObject(snapshot.toString());
        }
    }
}

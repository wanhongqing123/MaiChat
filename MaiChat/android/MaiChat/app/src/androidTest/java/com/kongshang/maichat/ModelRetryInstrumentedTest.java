// Real isolated Panel/Controller/native initialization and ordinary snapshot adoption.
// Only read-only remote transport is owned. No prompt, paid model, clipboard or normal account.
package com.kongshang.maichat;

import static org.junit.Assert.*;

import android.app.Instrumentation;
import android.content.Context;
import android.content.ContextWrapper;
import android.content.Intent;
import android.content.SharedPreferences;
import android.database.DataSetObserver;
import android.graphics.Bitmap;
import android.graphics.Rect;
import android.os.Bundle;
import android.os.Handler;
import android.os.Looper;
import android.os.StrictMode;
import android.os.SystemClock;
import android.view.PixelCopy;
import android.view.View;
import android.widget.ImageButton;
import android.widget.ListView;
import android.widget.TextView;
import androidx.test.ext.junit.runners.AndroidJUnit4;
import androidx.test.platform.app.InstrumentationRegistry;
import java.io.File;
import java.io.FileOutputStream;
import java.lang.reflect.Field;
import java.nio.charset.StandardCharsets;
import java.util.Collections;
import java.util.LinkedHashSet;
import java.util.List;
import java.util.Set;
import java.util.UUID;
import java.util.concurrent.CountDownLatch;
import java.util.concurrent.CopyOnWriteArrayList;
import java.util.concurrent.TimeUnit;
import java.util.concurrent.atomic.AtomicInteger;
import java.util.function.BiConsumer;
import org.json.JSONArray;
import org.json.JSONObject;
import org.junit.After;
import org.junit.Before;
import org.junit.Test;
import org.junit.runner.RunWith;

@RunWith(AndroidJUnit4.class)
public final class ModelRetryInstrumentedTest {
    private static final String SESSION = "owned-native-retry-session", TURN = "msg_owned_retry_002";
    private static final String DRAFT = "Owned draft stays editable during reconnect progress";
    private Instrumentation instrumentation;
    private Context target;
    private MarkdownPresentationTestActivity activity;
    private AIAssistantController controller;
    private AIAssistantPanel panel;
    private ListView list;
    private String prefix;
    private File cache, files, noBackup, evidence;
    private OwnedReads reads;
    private StrictMode.ThreadPolicy previousPolicy;
    private final Set<String> preferences = Collections.synchronizedSet(new LinkedHashSet<>());
    private final List<String> violations = new CopyOnWriteArrayList<>(), errors = new CopyOnWriteArrayList<>();
    private final AtomicInteger adapterNotifications = new AtomicInteger();
    private final JSONArray phases = new JSONArray();
    private View originalRow;
    private View originalStatus;
    private Rect originalRowBounds, originalStatusBounds, originalListBounds;
    private Object originalMessages;
    private int originalHash, originalLength;
    private boolean measured;

    private final class OwnedContext extends ContextWrapper {
        OwnedContext(Context base) { super(base); }
        @Override public Context getApplicationContext() { return this; }
        @Override public File getCacheDir() { return cache; }
        @Override public File getFilesDir() { return files; }
        @Override public File getNoBackupFilesDir() { return noBackup; }
        @Override public SharedPreferences getSharedPreferences(String name, int mode) {
            String owned = prefix + name; preferences.add(owned);
            return target.getSharedPreferences(owned, mode);
        }
    }

    @Before public void setup() throws Exception {
        instrumentation = InstrumentationRegistry.getInstrumentation();
        target = instrumentation.getTargetContext();
        assertTrue("Run only the owned isolated native application",
            BuildConfig.DEBUG && target.getPackageName().endsWith(".isolated"));
        assertTrue("Do not borrow an authenticated isolated account",
            MaiChatAuthClient.shared(target).accountId().isEmpty());
        prefix = "owned-model-retry-" + UUID.randomUUID() + "-";
        cache = new File(target.getCacheDir(), prefix);
        files = new File(cache, "files"); noBackup = new File(cache, "no-backup");
        assertTrue(files.mkdirs()); assertTrue(noBackup.mkdirs());
        File external = target.getExternalFilesDir("typed-model-retry");
        assertNotNull(external);
        evidence = new File(external, prefix);
        assertTrue(evidence.mkdirs());
        activity = (MarkdownPresentationTestActivity) instrumentation.startActivitySync(new Intent(target,
            MarkdownPresentationTestActivity.class).putExtra("markdown_fixture", "Owned retry display window")
            .addFlags(Intent.FLAG_ACTIVITY_NEW_TASK));
        await("Owned retry window receives focus", () -> activity.hasWindowFocus(), 15_000);
        reads = new OwnedReads();
        onMain(() -> {
            assertOwnedWindow();
            controller = new AIAssistantController(new OwnedContext(activity), "http://127.0.0.1:9", reads);
            panel = new AIAssistantPanel(activity, controller);
            activity.setContentView(panel);
            list = (ListView) field(panel, "list");
        });
        await("Real native initialization completes without a prompt", () -> controller.state.ready, 60_000);
        assertTrue("The real native controller must be initialized", (Long) field(controller, "handle") != 0);
        File nativeRoot = (File) field(controller, "root");
        assertTrue("Native storage must remain under this fixture's owned no-backup root",
            nativeRoot.getCanonicalPath().startsWith(noBackup.getCanonicalPath() + File.separator));
        controller.acceptRemoteCatalog(new JSONArray().put(reads.owner), new JSONArray(), "owned-phone");
        controller.selectRemote(reads.owner, accepted -> { if (!accepted) errors.add("Owned retry selection rejected"); });
        await("Real panel adopts the owned active source and read-only metadata receipt", () ->
            controller.state.remoteSession != null && list.getCount() == 2 && activeRow() != null && tailRow() != null
                && reads.configurationReads.get() == 1 && ((java.util.Map<?, ?>) field(controller, "outgoingReceipts")).isEmpty(),
            20_000);
        onMain(() -> {
            assertOwnedWindow();
            assertEquals(0, list.getHeaderViewsCount());
            panel.composer.setText(DRAFT);
            panel.composer.setSelection(panel.composer.length());
        });
        frames();
        onMain(() -> {
            originalRow = activeRow(); assertNotNull(originalRow);
            originalStatus = tailRow(); assertNotNull(originalStatus);
            assertTrue("Start with the real normal thinking line", statusText().startsWith("思考中"));
            originalRowBounds = bounds(originalRow); originalStatusBounds = bounds(originalStatus);
            originalListBounds = bounds(list);
            originalMessages = field(panel, "messages");
            originalHash = controller.state.messageHash; originalLength = controller.state.messageLength;
            list.getAdapter().registerDataSetObserver(new DataSetObserver() {
                @Override public void onChanged() { adapterNotifications.incrementAndGet(); }
                @Override public void onInvalidated() { adapterNotifications.incrementAndGet(); }
            });
        });
        // Establish the actual owned render/PixelCopy path before measurement.
        // No gesture, retry state or StrictMode exception is pre-exercised here.
        capture("baseline");
        record("baseline", null);
    }

    @After public void cleanup() throws Exception {
        stopObservation();
        if (panel != null) onMain(() -> { panel.setForeground(false); panel.closeLocalMusic(); });
        if (controller != null) {
            controller.close();
            Thread worker = (Thread) field(controller, "thread");
            worker.join(15_000);
            assertFalse("Owned native worker must stop before retiring its workspace", worker.isAlive());
        }
        if (activity != null) onMain(() -> activity.finish());
        instrumentation.waitForIdleSync();
        for (String preference : preferences) target.deleteSharedPreferences(preference);
        if (cache != null && cache.exists()) deleteOwned(cache, cache.getCanonicalPath());
        // Root harvests the uniquely reported evidence directory; keep that receipt.
    }

    @Test public void typedSnapshotsUpdateOneThinkingLineWithoutLayoutOrMainThreadIo() throws Exception {
        enableObservation();
        try {
            JSONObject finite = retry(2, 5, 500, false);
            publish(10, finite, false);
            await("Finite typed progress is visible", () -> statusText().contains("重试") && statusText().contains("2/5"), 10_000);
            frames(); capture("finite"); record("finite", finite);
            assertUnchangedPresentation();

            JSONObject waiting = retry(3, 0, 1000, true);
            publish(11, waiting, false);
            await("Unbounded connection wait is visible", () -> statusText().contains("等待网络连接")
                && statusText().contains("3") && !statusText().contains("/0"), 10_000);
            frames(); capture("waiting"); record("waiting", waiting);
            assertUnchangedPresentation();

            publish(12, JSONObject.NULL, true);
            await("Unchanged response preserves the typed waiting state", () ->
                controller.state.modelRetry != null && controller.state.modelRetry.waitingForConnection, 10_000);
            frames(); record("unchanged", null);
            onMain(() -> assertTrue(statusText().contains("等待网络连接")));
            assertUnchangedPresentation();

            publish(13, JSONObject.NULL, false);
            await("Explicit null restores the original thinking line", () -> controller.state.modelRetry == null
                && statusText().startsWith("思考中") && !statusText().contains("重试"), 10_000);
            frames(); capture("cleared"); record("cleared", null);
            assertUnchangedPresentation();
            assertTrue(errors.toString(), errors.isEmpty());
            assertEquals("No mutable remote command/model request", 0, reads.commands.get());
            assertEquals("Only the initial bounded history read", 1, reads.historyReads.get());
            assertEquals("Only the existing read-only configuration receipt", 1, reads.configurationReads.get());
        } finally {
            stopObservation();
            report("typed-retry", new JSONObject().put("phases", phases)
                .put("historyReads", reads.historyReads.get()).put("readOnlyConfigurationReads", reads.configurationReads.get())
                .put("mutableCommands", reads.commands.get()).put("adapterNotifications", adapterNotifications.get())
                .put("mainDiskViolationCount", violations.size()).put("mainDiskViolations", new JSONArray(violations))
                .put("measurementArmed", measured).put("gestureWarmupUsed", false)
                .put("boundary", "Actual isolated Panel/Controller/native initialization and owned read-only snapshot display; no paid model, network reconnection, normal account or clipboard operation was exercised"));
        }
        assertTrue("Measured main-thread disk violations (unfiltered): " + violations, violations.isEmpty());
    }

    private void publish(long id, Object progress, boolean unchanged) throws Exception {
        onMain(this::assertOwnedWindow);
        JSONObject payload = new JSONObject().put("ok", true).put("messages", new JSONArray())
            .put("busy", true).put("turnId", TURN).put("modelRetry", progress);
        if (unchanged) payload.put("changed", false);
        JSONObject envelope = new JSONObject().put("session_id", SESSION).put("from_slot", "owned-desktop")
            .put("from_login_session_id", "owned-login").put("id", id);
        controller.acceptRemotePayload(envelope, payload);
        // Do not return before this actual worker receipt has been considered;
        // otherwise unchanged=true could pass by observing the preceding state.
        CountDownLatch accepted = new CountDownLatch(1);
        ((Handler) field(controller, "worker")).post(accepted::countDown);
        assertTrue("The ordinary snapshot worker must consume its receipt", accepted.await(5, TimeUnit.SECONDS));
    }

    private void assertUnchangedPresentation() {
        onMain(() -> {
            assertOwnedWindow();
            assertSame("No message row replacement", originalRow, activeRow());
            assertSame("No active tail replacement", originalStatus, tailRow());
            assertSame("No message/question reprojection", originalMessages, field(panel, "messages"));
            assertEquals(originalHash, controller.state.messageHash);
            assertEquals(originalLength, controller.state.messageLength);
            assertEquals("The row keeps its actual screen rectangle", originalRowBounds, bounds(originalRow));
            assertEquals("The metadata keeps its actual screen rectangle", originalStatusBounds, bounds(originalStatus));
            assertEquals("The reading viewport stays fixed", originalListBounds, bounds(list));
            assertEquals("One fixed-height activity row", MaiChatTheme.dp(activity, 48), originalStatus.getHeight());
            assertEquals("No adapter notifications", 0, adapterNotifications.get());
            assertEquals("Exactly one current thinking/retry tail", 1, tailCount());
            assertEquals(DRAFT, panel.composer.getText().toString());
            assertTrue(panel.composer.isEnabled()); assertTrue(panel.composer.isFocusable());
            View send = (View) field(panel, "send"); assertTrue(send.isEnabled());
            ImageButton stop = (ImageButton) field(panel, "attachmentOrStopButton");
            assertEquals(View.VISIBLE, stop.getVisibility()); assertTrue(stop.isEnabled());
            assertEquals("停止", stop.getContentDescription().toString());
            assertEquals("No outgoing payload may be queued by a display refresh", 0,
                controller.state.data.getJSONArray("outgoing").length());
        });
    }

    private void record(String phase, JSONObject progress) throws Exception {
        JSONObject observed = new JSONObject().put("phase", phase)
            .put("inputModelRetry", progress == null ? JSONObject.NULL : progress)
            .put("unchangedResponse", phase.equals("unchanged"));
        onMain(() -> {
            assertOwnedWindow();
            View row = activeRow(); View status = tailRow();
            AIAssistantController.ModelRetry current = controller.state.modelRetry;
            observed.put("observedModelRetry", current == null ? JSONObject.NULL : new JSONObject()
                .put("sessionId", current.sessionId).put("turnId", current.turnId)
                .put("attempt", current.attempt).put("limit", current.limit).put("delayMs", current.delayMs)
                .put("waitingForConnection", current.waitingForConnection));
            observed.put("rowIdentity", row == null ? 0 : System.identityHashCode(row))
                .put("statusIdentity", status == null ? 0 : System.identityHashCode(status))
                .put("sameRow", row == originalRow).put("sameStatus", status == originalStatus)
                .put("sameRowBounds", row != null && originalRowBounds.equals(bounds(row)))
                .put("sameStatusBounds", status != null && originalStatusBounds.equals(bounds(status)))
                .put("sameListBounds", originalListBounds.equals(bounds(list)))
                .put("rowBounds", rect(row == null ? new Rect() : bounds(row)))
                .put("statusBounds", rect(status == null ? new Rect() : bounds(status)))
                .put("listBounds", rect(bounds(list))).put("rowCount", list.getCount())
                .put("statusText", statusText()).put("tailHeightPixels", status == null ? 0 : status.getHeight())
                .put("tailWidthPixels", status == null ? 0 : status.getWidth()).put("tailCount", tailCount())
                .put("messageHash", controller.state.messageHash).put("messageLength", controller.state.messageLength)
                .put("adapterNotifications", adapterNotifications.get()).put("windowFocused", activity.hasWindowFocus())
                .put("mainDiskViolationCount", violations.size())
                .put("draftRetained", DRAFT.contentEquals(panel.composer.getText()))
                .put("composerEnabled", panel.composer.isEnabled())
                .put("stopEnabled", ((View) field(panel, "attachmentOrStopButton")).isEnabled());
        });
        phases.put(observed);
        report(phase, observed);
    }

    private View activeRow() {
        for(int index=0;index<list.getChildCount();index++) {
            Object item=list.getItemAtPosition(list.getFirstVisiblePosition()+index);
            if(item instanceof JSONObject && TURN.equals(((JSONObject)item).optString("id"))) return list.getChildAt(index);
        }
        return null;
    }
    private int tailCount() {
        int count=0;
        for(int index=0;index<list.getCount();index++) {
            Object item=list.getItemAtPosition(index);
            if(item!=null && !(item instanceof JSONObject))count++;
        }
        return count;
    }
    private View tailRow() {
        for(int index=0;index<list.getChildCount();index++) {
            View child=list.getChildAt(index); if(child instanceof ActivityBubbleView)return child;
        }
        return null;
    }
    private String statusText() {
        View view=tailRow();
        return view==null || view.getContentDescription()==null ? "" : view.getContentDescription().toString();
    }

    private void assertOwnedWindow() {
        assertEquals(target.getPackageName(), activity.getPackageName());
        assertTrue("Only the owned focused window may be measured", activity.hasWindowFocus());
        assertTrue(activity.getWindow().getDecorView().isAttachedToWindow());
        if (panel != null) assertSame(activity.getWindow().getDecorView(), panel.getRootView());
    }

    private void enableObservation() {
        onMain(() -> {
            assertOwnedWindow();
            previousPolicy = StrictMode.getThreadPolicy();
            StrictMode.setThreadPolicy(new StrictMode.ThreadPolicy.Builder(previousPolicy).detectDiskReads().detectDiskWrites()
                .penaltyListener(Runnable::run, violation -> {
                    StringBuilder stack = new StringBuilder(violation.getClass().getName());
                    for (StackTraceElement frame : violation.getStackTrace()) stack.append("\n\tat ").append(frame.toString());
                    violations.add(stack.toString());
                }).build());
            measured = true;
        });
    }

    private void stopObservation() {
        if (previousPolicy != null) onMain(() -> {
            StrictMode.setThreadPolicy(previousPolicy); previousPolicy = null;
        });
    }

    private void frames() throws Exception {
        CountDownLatch drawn = new CountDownLatch(1);
        onMain(() -> activity.getWindow().getDecorView().postOnAnimation(new Runnable() {
            int remaining = 2;
            @Override public void run() {
                if (--remaining == 0) drawn.countDown();
                else activity.getWindow().getDecorView().postOnAnimation(this);
            }
        }));
        assertTrue("The focused owned window must render two real frames", drawn.await(5, TimeUnit.SECONDS));
        instrumentation.waitForIdleSync();
    }

    private void capture(String phase) throws Exception {
        Bitmap[] pixels = new Bitmap[1]; AtomicInteger result = new AtomicInteger(-1);
        CountDownLatch copied = new CountDownLatch(1);
        onMain(() -> {
            assertOwnedWindow();
            View decor = activity.getWindow().getDecorView();
            pixels[0] = Bitmap.createBitmap(decor.getWidth(), decor.getHeight(), Bitmap.Config.ARGB_8888);
            PixelCopy.request(activity.getWindow(), pixels[0], value -> { result.set(value); copied.countDown(); },
                new Handler(Looper.getMainLooper()));
        });
        assertTrue(copied.await(5, TimeUnit.SECONDS)); assertEquals(PixelCopy.SUCCESS, result.get());
        try (FileOutputStream output = new FileOutputStream(new File(evidence, phase + ".png"))) {
            assertTrue(pixels[0].compress(Bitmap.CompressFormat.PNG, 100, output));
        } finally { pixels[0].recycle(); }
    }

    private void report(String name, JSONObject observed) throws Exception {
        observed.put("applicationId", BuildConfig.APPLICATION_ID).put("versionCode", BuildConfig.VERSION_CODE)
            .put("evidenceDirectory", evidence.getAbsolutePath()).put("ownedWindowPixelsOnly", true)
            .put("normalAccountAccessed", false).put("networkReconnectionExercised", false);
        File receipt = new File(evidence, name + ".json");
        try (FileOutputStream output = new FileOutputStream(receipt)) {
            output.write(observed.toString(2).getBytes(StandardCharsets.UTF_8));
        }
        Bundle status = new Bundle(); status.putString("modelRetryEvidence", evidence.getAbsolutePath());
        status.putString("modelRetryReport", receipt.getAbsolutePath()); instrumentation.sendStatus(0, status);
    }

    private static JSONObject retry(int attempt, int limit, long delay, boolean waiting) throws Exception {
        return new JSONObject().put("sessionId", SESSION).put("turnId", TURN).put("attempt", attempt)
            .put("limit", limit).put("delayMs", delay).put("waitingForConnection", waiting);
    }

    private static final class OwnedReads implements AIAssistantController.SessionReads {
        final JSONObject owner;
        final AtomicInteger historyReads = new AtomicInteger(), configurationReads = new AtomicInteger(), commands = new AtomicInteger();
        OwnedReads() throws Exception {
            owner = new JSONObject().put("id", SESSION).put("device_slot", "owned-desktop")
                .put("login_session_id", "owned-login").put("online", true).put("busy", true)
                .put("turnId", TURN).put("model", "deepseek-flash");
        }
        @Override public void history(JSONObject target, String before, int limit, BiConsumer<JSONObject, String> completed) {
            assertNotSame("Read-only snapshots must execute off main", Looper.getMainLooper(), Looper.myLooper());
            assertTrue("The fixture requests no older page", before.isEmpty()); historyReads.incrementAndGet();
            try {
                JSONObject message = new JSONObject().put("id", TURN).put("role", "assistant")
                    .put("created", System.currentTimeMillis()).put("completed", 0).put("active", true)
                    .put("parts", new JSONArray().put(new JSONObject().put("id", "owned-native-retry-text")
                        .put("kind", "text").put("text", "Owned live answer\n\nThis same message stays visible during retry metadata updates.")));
                completed.accept(new JSONObject().put("ok", true).put("messages", new JSONArray().put(message))
                    .put("busy", true).put("turnId", TURN).put("modelRetry", JSONObject.NULL)
                    .put("permissions", new JSONArray()).put("questions", new JSONArray())
                    .put("questionMessages", new JSONArray()).put("hasOlderMessages", false), "");
            } catch (Exception invalid) { throw new AssertionError(invalid); }
        }
        @Override public String command(JSONObject owner, JSONObject request, BiConsumer<String, String> sent,
                BiConsumer<JSONObject, JSONObject> received) {
            assertNotSame("Configuration reads must execute off main", Looper.getMainLooper(), Looper.myLooper());
            if (!request.optString("action").equals("get_session")) {
                commands.incrementAndGet(); throw new AssertionError("No mutable command/model request is allowed");
            }
            configurationReads.incrementAndGet();
            try {
                String id = request.getString("requestId");
                JSONObject envelope = new JSONObject().put("session_id", SESSION).put("from_slot", "owned-desktop")
                    .put("from_login_session_id", "owned-login");
                JSONObject result = new JSONObject().put("ok", true).put("session", SESSION).put("requestId", id)
                    .put("model", "deepseek-flash").put("reasoningEffort", "high").put("wire", "responses");
                JSONObject payload = new JSONObject().put("type", "command_result").put("command_id", id).put("result", result);
                sent.accept(id, ""); new Handler(Looper.getMainLooper()).post(() -> received.accept(envelope, payload));
                return id;
            } catch (Exception invalid) { throw new AssertionError(invalid); }
        }
    }

    private static Rect bounds(View view) {
        int[] point = new int[2]; view.getLocationOnScreen(point);
        return new Rect(point[0], point[1], point[0] + view.getWidth(), point[1] + view.getHeight());
    }
    private static JSONArray rect(Rect value) {
        return new JSONArray().put(value.left).put(value.top).put(value.right).put(value.bottom);
    }
    private interface Check { boolean ready() throws Exception; }
    private void await(String label, Check check, long timeout) {
        long until = SystemClock.uptimeMillis() + timeout; boolean[] ready = new boolean[1];
        do { onMain(() -> ready[0] = check.ready()); if (ready[0]) return; SystemClock.sleep(50); }
        while (SystemClock.uptimeMillis() < until);
        fail(label + "; errors=" + errors);
    }
    private interface Action { void run() throws Exception; }
    private void onMain(Action action) {
        instrumentation.runOnMainSync(() -> {
            try { action.run(); } catch (Exception failure) { throw new AssertionError(failure); }
        });
    }
    private static Object field(Object target, String name) {
        try { Field field = target.getClass().getDeclaredField(name); field.setAccessible(true); return field.get(target); }
        catch (Exception failure) { throw new AssertionError(failure); }
    }
    private static void deleteOwned(File file, String root) throws Exception {
        String actual = file.getCanonicalPath();
        assertTrue("Only this fixture's verified root may be retired", actual.equals(root) || actual.startsWith(root + File.separator));
        if (file.isDirectory()) {
            File[] children = file.listFiles();
            if (children != null) for (File child : children) deleteOwned(child, root);
        }
        assertTrue(file.delete());
    }
}

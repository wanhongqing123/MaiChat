// Real controller workers and the ordinary history transport seam; no model,
// JNI, SDK, credentials, user database or device operations.
package com.kongshang.maichat;

import static org.junit.Assert.*;
import android.os.Handler;
import android.os.Looper;
import android.os.Message;
import android.os.SystemClock;
import androidx.test.core.app.ApplicationProvider;
import java.lang.reflect.Field;
import java.util.List;
import java.util.concurrent.CopyOnWriteArrayList;
import java.util.concurrent.CompletableFuture;
import java.util.concurrent.CountDownLatch;
import java.util.concurrent.TimeUnit;
import java.util.concurrent.atomic.AtomicInteger;
import java.util.function.BiConsumer;
import org.json.JSONArray;
import org.json.JSONObject;
import org.junit.After;
import org.junit.Test;
import org.junit.runner.RunWith;
import org.robolectric.RobolectricTestRunner;
import org.robolectric.Shadows;
import org.robolectric.annotation.Config;
import org.robolectric.annotation.Implementation;
import org.robolectric.annotation.Implements;

@RunWith(RobolectricTestRunner.class)
@Config(sdk = 34, shadows = AIAssistantRemoteSessionSyncTest.OwnedNative.class)
public final class AIAssistantRemoteSessionSyncTest {
    private AIAssistantController controller;

    @After public void close() { if (controller != null) controller.close(); }

    @Test public void taskFingerprintIncludesEveryManagementField() throws Exception {
        JSONObject owner = owner("owned-login");
        JSONObject action = new JSONObject().put("action", "session_task_update").put("requestId", "task-one");
        String baseline = SessionTransport.fingerprint(owner, action);
        for (String field : new String[] {"task_id", "expected_revision", "title", "instruction",
            "execute_at_utc_ms", "repeat_interval_seconds", "offset", "limit",
            "instruction_offset_bytes", "instruction_limit_bytes"}) {
            JSONObject changed = new JSONObject(action.toString()).put(field, "changed");
            assertNotEquals(field, baseline, SessionTransport.fingerprint(owner, changed));
        }
    }

    @Test public void taskReadWaitsForBoundOwnerReceiptAndPreservesItsFields() throws Exception {
        Reads reads = new Reads();
        controller = new AIAssistantController(ApplicationProvider.getApplicationContext(), "http://owned.invalid", reads);
        controller.acceptRemoteCatalog(new JSONArray().put(owner("owned-login")), new JSONArray(), "android_phone");
        controller.selectRemote(owner("owned-login"), accepted -> {});
        assertTrue(reads.started.await(3, TimeUnit.SECONDS));
        reads.complete.accept(page(false, true), "");
        drainWorker(); drainWorker();
        CompletableFuture<JSONObject> completed = new CompletableFuture<>();
        JSONObject request = new JSONObject().put("action", "session_task_list");
        controller.manageSessionTasks(controller.state, request, completed::complete);
        drainWorker(); drainWorker();
        assertNotNull(reads.taskRequest);
        assertFalse("Transport forwarding is not a task result", completed.isDone());
        JSONObject result = new JSONObject().put("ok", true).put("session_id", "owned-session")
            .put("requestId", request.getString("requestId"))
            .put("tasks", new JSONArray().put(new JSONObject().put("task_id", "task-owned")
                .put("repeat_interval_seconds", 60))).put("has_more", false).put("next_offset", 0);
        JSONObject receipt = new JSONObject().put("type", "command_result")
            .put("command_id", request.getString("requestId")).put("result", result);
        reads.taskReceived.accept(envelope("old-login"), receipt);
        drainWorker();
        assertFalse(completed.isDone());
        JSONObject wrongResult = new JSONObject(result.toString()).put("requestId", "wrong-request");
        reads.taskReceived.accept(envelope("owned-login"), new JSONObject(receipt.toString()).put("result", wrongResult));
        drainWorker();
        assertFalse("A mismatched result must not consume the pending task read", completed.isDone());
        reads.taskReceived.accept(envelope("owned-login"), receipt);
        drainWorker(); drainWorker();
        assertTrue(completed.isDone());
        assertEquals(60, completed.get().getJSONArray("tasks").getJSONObject(0).getInt("repeat_interval_seconds"));
        assertEquals(0, completed.get().getInt("next_offset"));
    }

    @Test public void taskRetryIgnoresPriorAttemptTimeoutAndLateTransportFailure() throws Exception {
        Reads reads = new Reads();
        controller = new AIAssistantController(ApplicationProvider.getApplicationContext(), "http://owned.invalid", reads);
        controller.acceptRemoteCatalog(new JSONArray().put(owner("owned-login")), new JSONArray(), "android_phone");
        controller.selectRemote(owner("owned-login"), accepted -> {});
        assertTrue(reads.started.await(3, TimeUnit.SECONDS));
        reads.complete.accept(page(false, true), "");
        drainWorker(); drainWorker();

        Field workerField = AIAssistantController.class.getDeclaredField("worker");
        workerField.setAccessible(true);
        Handler originalWorker = (Handler) workerField.get(controller);
        List<Runnable> deadlines = new CopyOnWriteArrayList<>();
        // Keep actual worker-thread dispatch. Capture only its delayed callbacks
        // so the exact old timeout can be replayed without waiting thirty seconds.
        Handler recordingWorker = new Handler(originalWorker.getLooper()) {
            @Override public boolean sendMessageAtTime(Message message, long when) {
                if (message.getCallback() != null && when > SystemClock.uptimeMillis() + 1000) {
                    deadlines.add(message.getCallback());
                    return true;
                }
                return super.sendMessageAtTime(message, when);
            }
        };
        workerField.set(controller, recordingWorker);

        JSONObject request = new JSONObject().put("action", "session_task_list");
        CompletableFuture<JSONObject> first = new CompletableFuture<>();
        AtomicInteger firstCalls = new AtomicInteger();
        controller.manageSessionTasks(controller.state, request, result -> {
            firstCalls.incrementAndGet(); first.complete(result);
        });
        drainWorker(); drainWorker();
        assertEquals(1, deadlines.size());
        assertEquals(1, reads.taskSent.size());
        String command = request.getString("requestId");
        reads.taskSent.get(0).accept(command, "First attempt transport failure");
        drainWorker(); drainWorker();
        assertTrue(first.isDone());
        assertEquals("unavailable", first.get().getString("errorCode"));
        assertEquals(1, firstCalls.get());

        CompletableFuture<JSONObject> retry = new CompletableFuture<>();
        AtomicInteger retryCalls = new AtomicInteger();
        controller.manageSessionTasks(controller.state, request, result -> {
            retryCalls.incrementAndGet(); retry.complete(result);
        });
        drainWorker(); drainWorker();
        assertEquals(command, reads.taskRequest.getString("requestId"));
        assertEquals(2, reads.taskSent.size());
        assertEquals(2, deadlines.size());
        assertFalse(retry.isDone());
        recordingWorker.post(deadlines.get(0));
        reads.taskSent.get(0).accept(command, "Late failure from first attempt");
        drainWorker(); drainWorker();
        assertFalse("An old timeout/failure cannot consume the same-ID retry", retry.isDone());
        assertEquals(1, firstCalls.get());
        assertEquals(0, retryCalls.get());

        JSONObject result = new JSONObject().put("ok", true).put("requestId", command)
            .put("session_id", "owned-session").put("tasks", new JSONArray())
            .put("next_offset", 0).put("has_more", false);
        reads.taskReceived.accept(envelope("owned-login"), new JSONObject().put("type", "command_result")
            .put("command_id", command).put("result", result));
        drainWorker(); drainWorker();
        assertTrue(retry.isDone());
        assertTrue(retry.get().getBoolean("ok"));
        assertEquals(1, retryCalls.get());
        recordingWorker.post(deadlines.get(0));
        recordingWorker.post(deadlines.get(1));
        reads.taskSent.get(1).accept(command, "Late failure after final owner receipt");
        drainWorker(); drainWorker();
        assertEquals(1, retryCalls.get());
    }

    @Test public void completedBroadcastSurvivesDelayedInitialHistory() throws Exception {
        Reads reads = new Reads();
        controller = new AIAssistantController(ApplicationProvider.getApplicationContext(),
            "http://owned.invalid", reads);
        JSONObject owner = new JSONObject().put("id", "owned-session")
            .put("device_slot", "windows").put("login_session_id", "owned-login")
            .put("online", true).put("busy", true).put("turnId", "msg_002");
        controller.selectRemote(owner, accepted -> {});
        assertTrue(reads.started.await(3, TimeUnit.SECONDS));
        JSONObject envelope = new JSONObject().put("session_id", "owned-session")
            .put("from_slot", "windows").put("from_login_session_id", "owned-login");

        // The request captured an earlier running page, but the final live
        // publication arrives first through the ordinary receive path.
        JSONObject captured = page(true, false);
        controller.acceptRemotePayload(envelope, page(false, true));
        drainWorker();
        assertFalse(controller.state.busy());
        assertEquals("completed", visibleToolState());
        assertEquals("Owned completed final answer", visibleFinalText());

        reads.complete.accept(captured, "");
        drainWorker(); drainWorker();
        System.out.println("[delayed-initial-history] busy=" + controller.state.busy()
            + " tool=" + visibleToolState());
        assertFalse("An older initial read must not resurrect a completed owner's busy state",
            controller.state.busy());
        assertEquals("completed", visibleToolState());
        assertEquals("The late initial page cannot remove the final body", "Owned completed final answer",
            visibleFinalText());
        assertEquals(0, controller.state.data.getJSONArray("permissions").length());
        assertEquals(0, controller.state.data.getJSONArray("questions").length());
        assertEquals(0, controller.state.data.getJSONArray("questionMessages").length());
        JSONArray messages = controller.state.data.getJSONArray("messages");
        boolean olderPresent = false;
        for (int i = 0; i < messages.length(); i++)
            olderPresent |= "msg_001".equals(messages.getJSONObject(i).optString("id"));
        assertTrue("The read still contributes previously unseen historical rows", olderPresent);
    }

    @Test public void lateInitialReadKeepsNewerRunningTurnAndItsPermission() throws Exception {
        Reads reads = new Reads();
        controller = new AIAssistantController(ApplicationProvider.getApplicationContext(),
            "http://owned.invalid", reads);
        JSONObject owner = owner("owned-login");
        controller.selectRemote(owner, accepted -> {});
        assertTrue(reads.started.await(3, TimeUnit.SECONDS));
        JSONObject captured = page(true, false);
        controller.acceptRemotePayload(envelope("owned-login"), page(false, true));
        drainWorker();
        JSONObject next = page(true, true).put("turnId", "msg_003")
            .put("permissions", new JSONArray().put(new JSONObject().put("id", "newer-permission")));
        JSONObject newerMessage = next.getJSONArray("messages").getJSONObject(0).put("id", "msg_003");
        newerMessage.getJSONArray("parts").getJSONObject(0).put("id", "prt_newer_tool");
        newerMessage.getJSONArray("parts").getJSONObject(1).put("id", "prt_newer_text")
            .put("text", "Owned newer turn progress");
        controller.acceptRemotePayload(envelope("owned-login"), next);
        drainWorker();
        reads.complete.accept(captured, "");
        drainWorker(); drainWorker();
        assertTrue(controller.state.busy());
        assertEquals("msg_003", controller.state.remoteSession.optString("turnId"));
        assertEquals("newer-permission", controller.state.data.getJSONArray("permissions")
            .getJSONObject(0).getString("id"));
        assertEquals("completed", visibleToolState());
        assertEquals("Owned completed final answer", visibleFinalText());
    }

    @Test public void oldLoginInitialReadCannotAlterReselectedSameSession() throws Exception {
        Reads reads = new Reads();
        controller = new AIAssistantController(ApplicationProvider.getApplicationContext(),
            "http://owned.invalid", reads);
        controller.selectRemote(owner("old-login"), accepted -> {});
        assertTrue(reads.started.await(3, TimeUnit.SECONDS));
        BiConsumer<JSONObject, String> oldReply = reads.complete;
        controller.selectRemote(owner("new-login"), accepted -> {});
        drainWorker();
        controller.acceptRemotePayload(envelope("new-login"), page(false, true));
        drainWorker();
        oldReply.accept(page(true, false), "");
        drainWorker(); drainWorker();
        assertEquals("new-login", controller.state.remoteSession.optString("login_session_id"));
        assertFalse(controller.state.busy());
        assertEquals("completed", visibleToolState());
        assertEquals("Owned completed final answer", visibleFinalText());
    }

    @Test public void freshInitialHistoryCanCorrectEarlierQueuedProgress() throws Exception {
        Reads reads = new Reads();
        controller = new AIAssistantController(ApplicationProvider.getApplicationContext(),
            "http://owned.invalid", reads);
        controller.selectRemote(owner("owned-login"), accepted -> {});
        assertTrue(reads.started.await(3, TimeUnit.SECONDS));
        // The mailbox is durable: an earlier progress event can arrive while
        // opening a Session whose authoritative history has already completed.
        controller.acceptRemotePayload(envelope("owned-login").put("id", 1).put("created_at", 1000),
            page(true, false));
        drainWorker();
        assertTrue(controller.state.busy());
        reads.complete.accept(page(false, true), "");
        drainWorker(); drainWorker();
        assertFalse("A fresh history read must still supersede older queued progress", controller.state.busy());
        assertEquals("completed", visibleToolState());
        assertEquals("Owned completed final answer", visibleFinalText());
    }

    @Test public void completedFirstSegmentDoesNotEndItsContinuingTurn() throws Exception {
        Reads reads = new Reads();
        controller = new AIAssistantController(ApplicationProvider.getApplicationContext(),
            "http://owned.invalid", reads);
        controller.selectRemote(owner("owned-login"), accepted -> {});
        assertTrue(reads.started.await(3, TimeUnit.SECONDS));
        JSONObject firstSegment = page(false, true).getJSONArray("messages").getJSONObject(0);
        JSONObject continuation = new JSONObject().put("id", "msg_003").put("role", "assistant")
            .put("created", 3).put("completed", 0).put("active", true)
            .put("parts", new JSONArray().put(new JSONObject().put("id", "prt_continuation")
                .put("kind", "text").put("text", "Owned same-turn continuation")));
        JSONObject live = page(true, true).put("turnId", "msg_002")
            .put("messages", new JSONArray().put(continuation).put(firstSegment));
        controller.acceptRemotePayload(envelope("owned-login"), live);
        drainWorker();
        // The stable initial turn id remains msg_002 after a new assistant
        // segment. A completed earlier segment says nothing about turn idle.
        reads.complete.accept(page(false, true).put("busy", true).put("turnId", "msg_002"), "");
        drainWorker(); drainWorker();
        assertTrue(controller.state.busy());
        assertEquals("msg_002", controller.state.remoteSession.optString("turnId"));
        boolean foundContinuation = false;
        JSONArray messages = controller.state.data.getJSONArray("messages");
        for (int i = 0; i < messages.length(); i++)
            foundContinuation |= "msg_003".equals(messages.getJSONObject(i).optString("id"));
        assertTrue(foundContinuation);
    }

    @Test public void explicitIdleCanConfirmAnAlreadyCompletedLastSegment() throws Exception {
        Reads reads = new Reads();
        controller = new AIAssistantController(ApplicationProvider.getApplicationContext(),
            "http://owned.invalid", reads);
        controller.selectRemote(owner("owned-login"), accepted -> {});
        assertTrue(reads.started.await(3, TimeUnit.SECONDS));
        controller.acceptRemotePayload(envelope("owned-login"),
            page(false, true).put("busy", true).put("turnId", "msg_002"));
        drainWorker();
        assertTrue(controller.state.busy());
        reads.complete.accept(page(false, true), "");
        drainWorker(); drainWorker();
        assertFalse(controller.state.busy());
        assertEquals("completed", visibleToolState());
    }

    @Test public void stateOnlyIdleUsesOneReadOnlyConfirmationInsteadOfGuessing() throws Exception {
        Reads reads = new Reads();
        controller = new AIAssistantController(ApplicationProvider.getApplicationContext(),
            "http://owned.invalid", reads);
        controller.selectRemote(owner("owned-login"), accepted -> {});
        assertTrue(reads.started.await(3, TimeUnit.SECONDS));
        controller.acceptRemotePayload(envelope("owned-login"), page(false, true).put("messages", new JSONArray()));
        drainWorker();
        reads.complete.accept(page(true, false), "");
        drainWorker(); drainWorker();
        assertFalse(controller.state.busy());
        assertEquals("A race schedules one bounded existing read API call", 2, reads.requests.get());
        reads.complete.accept(page(false, true), "");
        drainWorker(); drainWorker();
        assertFalse(controller.state.busy());
        assertEquals("completed", visibleToolState());
        assertEquals("Owned completed final answer", visibleFinalText());
        assertEquals(2, reads.requests.get());
    }

    @Test public void confirmationReplyCannotOverwriteAnInterveningLiveTurn() throws Exception {
        Reads reads = new Reads();
        controller = new AIAssistantController(ApplicationProvider.getApplicationContext(),
            "http://owned.invalid", reads);
        controller.selectRemote(owner("owned-login"), accepted -> {});
        assertTrue(reads.started.await(3, TimeUnit.SECONDS));
        controller.acceptRemotePayload(envelope("owned-login"), page(false, true));
        drainWorker();
        reads.complete.accept(page(true, false), "");
        drainWorker(); drainWorker();
        assertEquals(2, reads.requests.get());
        BiConsumer<JSONObject, String> confirmation = reads.complete;
        JSONObject next = page(true, true).put("turnId", "msg_003");
        JSONObject newerMessage = next.getJSONArray("messages").getJSONObject(0).put("id", "msg_003");
        newerMessage.getJSONArray("parts").getJSONObject(0).put("id", "prt_latest_tool");
        newerMessage.getJSONArray("parts").getJSONObject(1).put("id", "prt_latest_text");
        controller.acceptRemotePayload(envelope("owned-login"), next);
        drainWorker();
        confirmation.accept(page(false, true), "");
        drainWorker(); drainWorker();
        assertTrue(controller.state.busy());
        assertEquals("msg_003", controller.state.remoteSession.optString("turnId"));
        assertEquals(2, reads.requests.get());
    }

    @Test public void confirmationReplyCannotOverwriteAnInterveningCatalogTurn() throws Exception {
        Reads reads = new Reads();
        controller = new AIAssistantController(ApplicationProvider.getApplicationContext(),
            "http://owned.invalid", reads);
        controller.selectRemote(owner("owned-login"), accepted -> {});
        assertTrue(reads.started.await(3, TimeUnit.SECONDS));
        controller.acceptRemotePayload(envelope("owned-login"), page(false, true));
        drainWorker();
        reads.complete.accept(page(true, false), "");
        drainWorker(); drainWorker();
        BiConsumer<JSONObject, String> confirmation = reads.complete;
        JSONObject next = owner("owned-login").put("turnId", "msg_003");
        controller.acceptRemoteCatalog(new JSONArray().put(next), new JSONArray(), "android_phone");
        drainWorker();
        confirmation.accept(page(false, true), "");
        drainWorker(); drainWorker();
        assertTrue(controller.state.busy());
        assertEquals("msg_003", controller.state.remoteSession.optString("turnId"));
    }

    @Test public void confirmationRechecksRevisionAtQueuedApplyBoundary() throws Exception {
        Reads reads = new Reads();
        controller = new AIAssistantController(ApplicationProvider.getApplicationContext(),
            "http://owned.invalid", reads);
        controller.selectRemote(owner("owned-login"), accepted -> {});
        assertTrue(reads.started.await(3, TimeUnit.SECONDS));
        controller.acceptRemotePayload(envelope("owned-login"), page(false, true));
        drainWorker();
        reads.complete.accept(page(true, false), "");
        drainWorker(); drainWorker();
        BiConsumer<JSONObject, String> confirmation = reads.complete;
        CountDownLatch entered = new CountDownLatch(1), release = new CountDownLatch(1);
        Field field = AIAssistantController.class.getDeclaredField("worker"); field.setAccessible(true);
        ((Handler) field.get(controller)).post(() -> {
            entered.countDown();
            try { release.await(3, TimeUnit.SECONDS); }
            catch (InterruptedException interrupted) { Thread.currentThread().interrupt(); }
        });
        assertTrue(entered.await(3, TimeUnit.SECONDS));
        confirmation.accept(page(false, true), "");
        JSONObject next = page(true, true).put("turnId", "msg_003");
        next.getJSONArray("messages").getJSONObject(0).put("id", "msg_003");
        controller.acceptRemotePayload(envelope("owned-login"), next);
        release.countDown();
        drainWorker(); drainWorker();
        assertTrue(controller.state.busy());
        assertEquals("msg_003", controller.state.remoteSession.optString("turnId"));
    }

    @Test public void queuedProgressCannotRollbackAlreadyAcceptedCompletedHistory() throws Exception {
        Reads reads = new Reads();
        controller = new AIAssistantController(ApplicationProvider.getApplicationContext(),
            "http://owned.invalid", reads);
        controller.selectRemote(owner("owned-login"), accepted -> {});
        assertTrue(reads.started.await(3, TimeUnit.SECONDS));
        JSONObject capturedProgress = page(true, false);
        capturedProgress.getJSONArray("messages").getJSONObject(0).put("created", 1000);
        JSONObject completed = page(false, true);
        completed.getJSONArray("messages").getJSONObject(0).put("created", 1000).put("completed", 2000);
        reads.complete.accept(completed, "");
        drainWorker(); drainWorker();
        assertFalse(controller.state.busy());
        assertEquals("completed", visibleToolState());
        controller.acceptRemotePayload(envelope("owned-login").put("id", 1).put("created_at", 1500),
            capturedProgress);
        drainWorker(); drainWorker();
        System.out.println("[queued-live-after-complete-history] busy=" + controller.state.busy()
            + " tool=" + visibleToolState());
        assertFalse("Queued older progress must not resurrect busy after accepted completed history",
            controller.state.busy());
        assertEquals("completed", visibleToolState());
        assertEquals("Owned completed final answer", visibleFinalText());
    }

    @Test public void genuinelyNewTurnAfterConfirmedIdleStillStarts() throws Exception {
        Reads reads = new Reads();
        controller = new AIAssistantController(ApplicationProvider.getApplicationContext(), "http://owned.invalid", reads);
        controller.selectRemote(owner("owned-login"), accepted -> {});
        assertTrue(reads.started.await(3, TimeUnit.SECONDS));
        reads.complete.accept(page(false, true), "");
        drainWorker(); drainWorker();
        controller.acceptRemotePayload(envelope("owned-login").put("id", 1), page(true, false));
        drainWorker();
        JSONObject newer = page(true, true).put("turnId", "msg_003");
        JSONObject row = newer.getJSONArray("messages").getJSONObject(0).put("id", "msg_003");
        row.getJSONArray("parts").getJSONObject(0).put("id", "prt_new_turn_tool");
        row.getJSONArray("parts").getJSONObject(1).put("id", "prt_new_turn_text");
        controller.acceptRemotePayload(envelope("owned-login").put("id", 2), newer);
        drainWorker();
        assertTrue(controller.state.busy());
        assertEquals("msg_003", controller.state.remoteSession.optString("turnId"));
        assertEquals("completed", visibleToolState());
    }

    @Test public void mailboxOrderSurvivesFirstPendingSelectionCutover() throws Exception {
        Reads reads = new Reads();
        controller = new AIAssistantController(ApplicationProvider.getApplicationContext(), "http://owned.invalid", reads);
        controller.selectRemote(owner("owned-login"), accepted -> {});
        assertTrue(reads.started.await(3, TimeUnit.SECONDS));
        JSONObject latest = page(true, true);
        latest.getJSONArray("messages").getJSONObject(0).getJSONArray("parts").getJSONObject(1)
            .put("text", "Owned latest progress");
        controller.acceptRemotePayload(envelope("owned-login").put("id", 10), latest);
        drainWorker();
        JSONObject older = page(true, true);
        older.getJSONArray("messages").getJSONObject(0).getJSONArray("parts").getJSONObject(1)
            .put("text", "Owned ");
        controller.acceptRemotePayload(envelope("owned-login").put("id", 9), older);
        drainWorker();
        assertEquals("Owned latest progress", visibleFinalText());
    }

    @Test public void oldIdleCannotEndANewerKnownTurn() throws Exception {
        Reads reads = new Reads();
        controller = new AIAssistantController(ApplicationProvider.getApplicationContext(), "http://owned.invalid", reads);
        controller.selectRemote(owner("owned-login"), accepted -> {});
        assertTrue(reads.started.await(3, TimeUnit.SECONDS));
        reads.complete.accept(page(true, true), "");
        drainWorker(); drainWorker();
        JSONObject oldIdle = page(false, true);
        oldIdle.getJSONArray("messages").getJSONObject(0).put("id", "msg_001");
        controller.acceptRemotePayload(envelope("owned-login").put("id", 1), oldIdle);
        drainWorker();
        assertTrue(controller.state.busy());
        assertEquals("msg_002", controller.state.remoteSession.optString("turnId"));
        assertEquals(2, reads.requests.get());
    }

    @Test public void stateOnlyLiveIdleIsConfirmedWithoutGuessingFromASegment() throws Exception {
        Reads reads = new Reads();
        controller = new AIAssistantController(ApplicationProvider.getApplicationContext(), "http://owned.invalid", reads);
        controller.selectRemote(owner("owned-login"), accepted -> {});
        assertTrue(reads.started.await(3, TimeUnit.SECONDS));
        reads.complete.accept(page(true, true), "");
        drainWorker(); drainWorker();
        controller.acceptRemotePayload(envelope("owned-login").put("id", 1),
            page(false, true).put("messages", new JSONArray()));
        drainWorker();
        assertTrue(controller.state.busy());
        assertEquals(2, reads.requests.get());
        reads.complete.accept(page(false, true), "");
        drainWorker(); drainWorker();
        assertFalse(controller.state.busy());
        assertEquals("completed", visibleToolState());
    }

    @Test public void desktopNextApprovalSurvivesReopenedHistoryAndStaleCatalog() throws Exception {
        Reads reads = new Reads();
        controller = new AIAssistantController(ApplicationProvider.getApplicationContext(), "http://owned.invalid", reads);
        String first = "019a0000-0000-7000-8000-000000000000";
        String second = "019a0000-0000-7000-8000-000000000001";
        JSONObject idle = owner("owned-login").put("busy", false).put("turnId", "");
        controller.selectRemote(idle, accepted -> {});
        assertTrue(reads.started.await(3, TimeUnit.SECONDS));
        JSONObject history = page(false, true);
        history.getJSONArray("messages").getJSONObject(0)
            .put("id", "cx0001797173155000_1_" + "a".repeat(64)).put("turnId", first);
        reads.complete.accept(history, "");
        drainWorker(); drainWorker();
        assertFalse(controller.state.busy());

        JSONObject next = page(true, true).put("turnId", second)
            .put("permissions", new JSONArray().put(new JSONObject().put("id", "second-approval")));
        next.getJSONArray("messages").getJSONObject(0)
            .put("id", "cx0001797173156000_1_" + "b".repeat(64)).put("turnId", second);
        controller.acceptRemotePayload(envelope("owned-login").put("id", 20), next);
        drainWorker();
        assertTrue("The second turn must reach the approval and Stop controls", controller.state.busy());
        controller.acceptRemoteCatalog(new JSONArray().put(owner("owned-login").put("turnId", first)),
            new JSONArray(), "android_phone");
        drainWorker();
        assertEquals(second, controller.state.remoteSession.getString("turnId"));
        assertEquals("second-approval", controller.state.data.getJSONArray("permissions").getJSONObject(0).getString("id"));
    }

    @Test public void delayedCatalogCannotReopenConfirmedEndedTurn() throws Exception {
        Reads reads = new Reads();
        controller = new AIAssistantController(ApplicationProvider.getApplicationContext(), "http://owned.invalid", reads);
        controller.selectRemote(owner("owned-login"), accepted -> {});
        assertTrue(reads.started.await(3, TimeUnit.SECONDS));
        reads.complete.accept(page(false, true), "");
        drainWorker(); drainWorker();
        assertFalse(controller.state.busy());
        // A directory refresh can have captured this same turn while it was running.
        controller.acceptRemoteCatalog(new JSONArray().put(owner("owned-login")),
            new JSONArray(), "android_phone");
        drainWorker();
        assertFalse("A stale same-turn catalog must not reopen an explicitly confirmed ended turn",
            controller.state.busy());
        assertEquals("completed", visibleToolState());
        assertEquals("Owned completed final answer", visibleFinalText());
    }

    @Test public void catalogStillAdoptsMetadataAndGenuineNewTurn() throws Exception {
        Reads reads = new Reads();
        controller = new AIAssistantController(ApplicationProvider.getApplicationContext(), "http://owned.invalid", reads);
        controller.selectRemote(owner("owned-login"), accepted -> {});
        assertTrue(reads.started.await(3, TimeUnit.SECONDS));
        reads.complete.accept(page(false, true), "");
        drainWorker(); drainWorker();
        JSONObject stale = owner("owned-login").put("title", "Updated owned title")
            .put("device_name", "Updated owned device");
        controller.acceptRemoteCatalog(new JSONArray().put(stale), new JSONArray(), "android_phone");
        drainWorker();
        assertFalse(controller.state.busy());
        assertEquals("Updated owned title", controller.state.remoteSession.optString("title"));
        assertEquals("Updated owned device", controller.state.remoteSession.optString("device_name"));
        assertTrue("Do not mutate the transport's catalog object", stale.optBoolean("busy"));
        JSONObject newer = owner("owned-login").put("turnId", "msg_003").put("title", "New turn title");
        controller.acceptRemoteCatalog(new JSONArray().put(newer), new JSONArray(), "android_phone");
        drainWorker();
        assertTrue(controller.state.busy());
        assertEquals("msg_003", controller.state.remoteSession.optString("turnId"));
        controller.acceptRemoteCatalog(new JSONArray().put(owner("owned-login").put("title", "Latest metadata")),
            new JSONArray(), "android_phone");
        drainWorker();
        assertTrue(controller.state.busy());
        assertEquals("msg_003", controller.state.remoteSession.optString("turnId"));
        assertEquals("Latest metadata", controller.state.remoteSession.optString("title"));
    }

    @Test public void delayedIdleCatalogCannotEndNewerLiveTurn() throws Exception {
        Reads reads = new Reads();
        controller = new AIAssistantController(ApplicationProvider.getApplicationContext(), "http://owned.invalid", reads);
        controller.selectRemote(owner("owned-login"), accepted -> {});
        assertTrue(reads.started.await(3, TimeUnit.SECONDS));
        reads.complete.accept(page(false, true), "");
        drainWorker(); drainWorker();
        JSONObject next = page(true, true).put("turnId", "msg_003");
        JSONObject row = next.getJSONArray("messages").getJSONObject(0).put("id", "msg_003");
        row.getJSONArray("parts").getJSONObject(0).put("id", "prt_new_turn_tool");
        row.getJSONArray("parts").getJSONObject(1).put("id", "prt_new_turn_text");
        controller.acceptRemotePayload(envelope("owned-login").put("id", 10), next);
        drainWorker();
        assertTrue(controller.state.busy());
        JSONObject oldIdle = owner("owned-login").put("busy", false).put("turnId", "")
            .put("title", "Updated directory title");
        controller.acceptRemoteCatalog(new JSONArray().put(oldIdle), new JSONArray(), "android_phone");
        drainWorker();
        assertTrue("A delayed idle catalog cannot terminate a newer accepted live turn", controller.state.busy());
        assertEquals("msg_003", controller.state.remoteSession.optString("turnId"));
        assertEquals("Updated directory title", controller.state.remoteSession.optString("title"));
    }

    @Test public void staleNotificationOwnerCannotReplaceCatalogUnread() throws Exception {
        controller = new AIAssistantController(ApplicationProvider.getApplicationContext(), "http://owned.invalid", new Reads());
        JSONObject target = owner("owned-login").put("session_epoch", "epoch")
                .put("notification_route", "aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa").put("unread_count", 2);
        controller.acceptRemoteCatalog(new JSONArray().put(target), new JSONArray(), "android_phone");
        controller.acceptRemoteUnread(new JSONObject(target.toString()).put("notification_route", "bbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbb"), 9, true);
        drainWorker();
        assertEquals(2, target.getInt("unread_count"));
    }

    @Test public void notificationIntentOpensTheMatchedSessionAfterAccountRestore() throws Exception {
        android.app.Application app = ApplicationProvider.getApplicationContext();
        Shadows.shadowOf(app).grantPermissions(android.Manifest.permission.POST_NOTIFICATIONS);
        MaiChatPreferences.doNotDisturb(app, false);
        android.app.NotificationManager manager = app.getSystemService(android.app.NotificationManager.class);
        manager.createNotificationChannel(new android.app.NotificationChannel("owned", "owned", 3));
        JSONArray catalog = new JSONArray().put(SessionAlertsTest.room(SessionAlertsTest.A, "one", 1))
                .put(SessionAlertsTest.room(SessionAlertsTest.B, "two", 2));
        SessionAlerts.update(app, "owned", new SessionAlerts.Badge(catalog, true, SessionAlertsTest.B), true);
        android.content.Intent click = new android.content.Intent(Shadows.shadowOf(
                manager.getActiveNotifications()[0].getNotification().contentIntent).getSavedIntent());

        // Use the production click, restoration and render path without starting account services.
        MainActivity host = org.robolectric.Robolectric.buildActivity(MainActivity.class).get();
        LocalSettingsStore settings = new LocalSettingsStore(new java.io.File(app.getCacheDir(), "tap-settings"));
        settings.save(new RemoteIMSettings("owned"));
        RemoteIMSessionController session = new RemoteIMSessionController(settings,
                new LocalChatHistoryStore(new java.io.File(app.getCacheDir(), "tap-history")));
        Reads reads = new Reads();
        controller = new AIAssistantController(app, "http://owned.invalid", reads);
        AIAssistantController previous = AIAssistantController.initializedAccountToolOwner();
        org.robolectric.util.ReflectionHelpers.setStaticField(AIAssistantController.class, "shared", controller);
        try {
            org.robolectric.util.ReflectionHelpers.setField(host, "session", session);
            org.robolectric.util.ReflectionHelpers.setField(host, "activityInForeground", true);
            org.robolectric.util.ReflectionHelpers.setField(host, "displayedOwner", "owned");
            org.robolectric.util.ReflectionHelpers.setField(session, "restoringAccount", true);
            host.onNewIntent(click);
            drainWorker();
            assertEquals(0, reads.requests.get());
            org.robolectric.util.ReflectionHelpers.setField(session, "restoringAccount", false);
            host.onStateChanged();
            drainWorker();
            assertEquals(0, reads.requests.get());
            controller.acceptRemoteCatalog(catalog, new JSONArray(), "phone");
            drainWorker();
            assertEquals("two", reads.historyOwner.getString("id"));
            reads.complete.accept(page(false, true), "");
            drainWorker(); drainWorker();
            assertEquals(RemoteIMTab.ASSISTANT, org.robolectric.util.ReflectionHelpers.getField(host, "activeTab"));
            AIAssistantPanel panel = org.robolectric.util.ReflectionHelpers.getField(host, "aiAssistant");
            assertNotNull(panel);
            panel.setForeground(true);
            drainWorker();
            AIAssistantController.State shown = org.robolectric.util.ReflectionHelpers.getField(panel, "state");
            assertEquals("two", shown.remoteSession.getString("id"));
            panel.setForeground(false);
        } finally {
            org.robolectric.util.ReflectionHelpers.setStaticField(AIAssistantController.class, "shared", previous);
        }
    }

    @Test public void notificationAbortsIfLoginChangesWhileAccountIsRestoring() throws Exception {
        android.app.Application app = ApplicationProvider.getApplicationContext();
        MainActivity host = org.robolectric.Robolectric.buildActivity(MainActivity.class).get();
        LocalSettingsStore settings = new LocalSettingsStore(new java.io.File(app.getCacheDir(), "tap-login"));
        settings.save(new RemoteIMSettings("other"));
        RemoteIMSessionController session = new RemoteIMSessionController(settings,
                new LocalChatHistoryStore(new java.io.File(app.getCacheDir(), "tap-login-history")));
        org.robolectric.util.ReflectionHelpers.setField(host, "session", session);
        org.robolectric.util.ReflectionHelpers.setField(session, "restoringAccount", true);
        host.onNewIntent(new android.content.Intent(SessionAlerts.ACTION,
                android.net.Uri.fromParts("maichat-session", SessionAlertsTest.A, null)));
        SessionAlerts.Tap pending = org.robolectric.util.ReflectionHelpers.getField(host, "pendingSessionTap");
        assertNotNull(pending);
        org.robolectric.util.ReflectionHelpers.setField(session, "accountGeneration", pending.generation + 1);
        org.robolectric.util.ReflectionHelpers.setField(session, "restoringAccount", false);
        org.robolectric.util.ReflectionHelpers.callInstanceMethod(host, "openSessionTapIfReady");
        assertTrue(pending.canceled);
        assertNull(org.robolectric.util.ReflectionHelpers.getField(host, "pendingSessionTap"));
        assertEquals(RemoteIMTab.MESSAGES, org.robolectric.util.ReflectionHelpers.getField(host, "activeTab"));
    }

    @Test public void expiredDuplicateAndDeletedRoutesDoNotReadHistory() throws Exception {
        Reads reads = new Reads();
        controller = new AIAssistantController(ApplicationProvider.getApplicationContext(), "http://owned.invalid", reads);
        SessionAlerts.Tap expired = new SessionAlerts.Tap(SessionAlertsTest.A, 1);
        controller.openNotification(expired, () -> fail("expired"));
        drainWorker();
        org.robolectric.shadows.ShadowSystemClock.advanceBy(java.time.Duration.ofSeconds(21));
        JSONArray rows = new JSONArray().put(SessionAlertsTest.room(SessionAlertsTest.A, "one", 1));
        controller.acceptRemoteCatalog(rows, new JSONArray(), "phone");
        drainWorker();
        assertFalse(expired.live());
        controller.openNotification(new SessionAlerts.Tap(SessionAlertsTest.B, 1), () -> fail("deleted"));
        drainWorker();
        rows.put(SessionAlertsTest.room(SessionAlertsTest.A, "two", 2));
        controller.acceptRemoteCatalog(rows, new JSONArray(), "phone");
        controller.openNotification(new SessionAlerts.Tap(SessionAlertsTest.A, 1), () -> fail("ambiguous"));
        drainWorker();
        assertEquals(0, reads.requests.get());
    }

    @Test public void notificationWaitsForDirectoryThenOpensOnlyTheMatchedOwner() throws Exception {
        Reads reads = new Reads();
        controller = new AIAssistantController(ApplicationProvider.getApplicationContext(), "http://owned.invalid", reads);
        AtomicInteger opened = new AtomicInteger();
        controller.openNotification(new SessionAlerts.Tap(SessionAlertsTest.B, 1), opened::incrementAndGet);
        drainWorker();
        assertEquals(0, reads.requests.get());
        JSONArray rows = new JSONArray().put(SessionAlertsTest.room(SessionAlertsTest.A, "one", 1))
                .put(SessionAlertsTest.room(SessionAlertsTest.B, "two", 2));
        controller.acceptRemoteCatalog(rows, new JSONArray(), "phone");
        drainWorker();
        assertEquals("two", reads.historyOwner.getString("id"));
        assertEquals(0, opened.get());
        reads.complete.accept(page(false, true), "");
        drainWorker(); drainWorker();
        assertEquals(1, opened.get());
        assertEquals("two", controller.state.remoteSession.getString("id"));
        assertEquals(SessionAlertsTest.B, SessionAlerts.route(controller.state.remoteSession));
    }

    @Test public void manualSelectionWinsOverDelayedNotificationHistory() throws Exception {
        Reads reads = new Reads();
        controller = new AIAssistantController(ApplicationProvider.getApplicationContext(), "http://owned.invalid", reads);
        JSONObject first = SessionAlertsTest.room(SessionAlertsTest.A, "one", 3);
        JSONObject second = SessionAlertsTest.room(SessionAlertsTest.B, "two", 1);
        controller.acceptRemoteCatalog(new JSONArray().put(first).put(second), new JSONArray(), "phone");
        controller.openNotification(new SessionAlerts.Tap(SessionAlertsTest.A, 1), () -> fail("stale tap"));
        drainWorker();
        BiConsumer<JSONObject,String> delayed = reads.complete;
        controller.selectRemote(second, ok -> {});
        drainWorker();
        reads.complete.accept(page(false, true), "");
        drainWorker(); drainWorker();
        delayed.accept(page(false, true), "");
        drainWorker(); drainWorker();
        assertEquals("two", controller.state.remoteSession.getString("id"));
    }

    @Test public void replacedOwnerOrCanceledTapCannotSelectALateReply() throws Exception {
        Reads reads = new Reads();
        controller = new AIAssistantController(ApplicationProvider.getApplicationContext(), "http://owned.invalid", reads);
        JSONObject room = SessionAlertsTest.room(SessionAlertsTest.A, "one", 4);
        controller.acceptRemoteCatalog(new JSONArray().put(room), new JSONArray(), "phone");
        SessionAlerts.Tap tap = new SessionAlerts.Tap(SessionAlertsTest.A, 1);
        controller.openNotification(tap, () -> fail("canceled"));
        drainWorker();
        tap.canceled = true;
        reads.complete.accept(page(false, true), "");
        drainWorker(); drainWorker();
        assertNull(controller.state.remoteSession);
        controller.openNotification(new SessionAlerts.Tap(SessionAlertsTest.A, 1), () -> fail("old login"));
        drainWorker();
        assertEquals(2, reads.requests.get());
        JSONObject replaced = SessionAlertsTest.room(SessionAlertsTest.B, "one", 2).put("login_session_id", "other");
        controller.acceptRemoteCatalog(new JSONArray().put(replaced), new JSONArray(), "phone");
        reads.complete.accept(page(false, true), "");
        drainWorker(); drainWorker();
        assertNull(controller.state.remoteSession);
    }

    @Test public void unreadOwnerUpdatesOneRoomAndCatalogRefreshDoesNotNotifyAgain() throws Exception {
        controller = new AIAssistantController(ApplicationProvider.getApplicationContext(), "http://owned.invalid", new Reads());
        List<SessionAlerts.Badge> badges = new CopyOnWriteArrayList<>();
        controller.setSessionBadgeHandler(badges::add);
        JSONObject first = SessionAlertsTest.room(SessionAlertsTest.A, "one", 3);
        JSONObject second = SessionAlertsTest.room(SessionAlertsTest.B, "two", 1);
        controller.acceptRemoteCatalog(new JSONArray().put(first).put(second), new JSONArray(), "phone");
        controller.acceptRemoteUnread(first, 5, true);
        controller.acceptRemoteUnread(first, 5, true);
        controller.acceptRemoteUnread(second, 0, false);
        drainWorker();
        assertEquals(5, badges.size());
        assertFalse(badges.get(0).catalogReady);
        assertEquals(4, badges.get(1).total);
        assertEquals(6, badges.get(2).total);
        assertEquals(SessionAlertsTest.A, badges.get(2).notifyRoute);
        assertEquals("", badges.get(3).notifyRoute);
        assertEquals(5, badges.get(4).total);
        assertEquals(0, badges.get(4).rooms.get(SessionAlertsTest.B).intValue());
    }

    private static JSONObject owner(String login) throws Exception {
        return new JSONObject().put("id", "owned-session").put("device_slot", "windows")
            .put("login_session_id", login).put("online", true).put("busy", true).put("turnId", "msg_002");
    }

    @Test public void genuineIdleCatalogFinishesThroughOneReadOnlyConfirmation() throws Exception {
        Reads reads = new Reads();
        controller = new AIAssistantController(ApplicationProvider.getApplicationContext(), "http://owned.invalid", reads);
        controller.selectRemote(owner("owned-login"), accepted -> {});
        assertTrue(reads.started.await(3, TimeUnit.SECONDS));
        reads.complete.accept(page(false, true), "");
        drainWorker(); drainWorker();
        JSONObject running = page(true, true).put("turnId", "msg_003");
        JSONObject row = running.getJSONArray("messages").getJSONObject(0).put("id", "msg_003");
        row.getJSONArray("parts").getJSONObject(0).put("id", "prt_busy_tool");
        row.getJSONArray("parts").getJSONObject(1).put("id", "prt_busy_text");
        controller.acceptRemotePayload(envelope("owned-login").put("id", 10), running);
        drainWorker();
        JSONObject idle = owner("owned-login").put("busy", false).put("turnId", "")
            .put("title", "Authoritative idle catalog metadata");
        controller.acceptRemoteCatalog(new JSONArray().put(idle), new JSONArray(), "android_phone");
        drainWorker();
        assertTrue("A bare catalog cannot alone establish which turn ended", controller.state.busy());
        assertEquals("Authoritative idle catalog metadata", controller.state.remoteSession.optString("title"));
        assertEquals(2, reads.requests.get());
        // Metadata-only refreshes must coalesce and must not cancel a valid runtime confirmation.
        controller.acceptRemoteCatalog(new JSONArray().put(new JSONObject(idle.toString()).put("title", "Newer title")),
            new JSONArray(), "android_phone");
        drainWorker();
        assertEquals(2, reads.requests.get());
        JSONObject done = page(false, true);
        JSONObject finalRow = done.getJSONArray("messages").getJSONObject(0).put("id", "msg_003");
        finalRow.getJSONArray("parts").getJSONObject(0).put("id", "prt_busy_tool");
        finalRow.getJSONArray("parts").getJSONObject(1).put("id", "prt_busy_text");
        reads.complete.accept(done, "");
        drainWorker(); drainWorker();
        assertFalse("A genuinely idle owner still completes after the bounded read", controller.state.busy());
        assertEquals("Newer title", controller.state.remoteSession.optString("title"));
        assertEquals(2, reads.requests.get());
    }

    @Test public void knownLaterInitialTurnRejectsOldCatalogWithoutNeedingIdleGap() throws Exception {
        Reads reads = new Reads();
        controller = new AIAssistantController(ApplicationProvider.getApplicationContext(), "http://owned.invalid", reads);
        controller.selectRemote(owner("owned-login"), accepted -> {});
        assertTrue(reads.started.await(3, TimeUnit.SECONDS));
        reads.complete.accept(page(true, true), "");
        drainWorker(); drainWorker();
        JSONObject next = page(true, true).put("turnId", "msg_003");
        next.getJSONArray("messages").getJSONObject(0).put("id", "msg_003");
        controller.acceptRemotePayload(envelope("owned-login"), next);
        drainWorker();
        controller.acceptRemoteCatalog(new JSONArray().put(owner("owned-login").put("title", "Still adopt metadata")),
            new JSONArray(), "android_phone");
        drainWorker();
        assertTrue(controller.state.busy());
        assertEquals("msg_003", controller.state.remoteSession.optString("turnId"));
        assertEquals("Still adopt metadata", controller.state.remoteSession.optString("title"));
    }

    @Test public void knownLaterInitialTurnRejectsOldLiveRuntimeWithoutNeedingIdleGap() throws Exception {
        Reads reads = new Reads();
        controller = new AIAssistantController(ApplicationProvider.getApplicationContext(), "http://owned.invalid", reads);
        controller.selectRemote(owner("owned-login"), accepted -> {});
        assertTrue(reads.started.await(3, TimeUnit.SECONDS));
        reads.complete.accept(page(true, true), "");
        drainWorker(); drainWorker();
        JSONObject next = page(true, true).put("turnId", "msg_003")
            .put("permissions", new JSONArray().put(new JSONObject().put("id", "new-turn-permission")));
        next.getJSONArray("messages").getJSONObject(0).put("id", "msg_003");
        controller.acceptRemotePayload(envelope("owned-login"), next);
        drainWorker();
        controller.acceptRemotePayload(envelope("owned-login"), page(true, false));
        drainWorker();
        assertTrue(controller.state.busy());
        assertEquals("msg_003", controller.state.remoteSession.optString("turnId"));
        assertEquals("new-turn-permission", controller.state.data.getJSONArray("permissions")
            .getJSONObject(0).getString("id"));
    }

    private static JSONObject envelope(String login) throws Exception {
        return new JSONObject().put("session_id", "owned-session").put("from_slot", "windows")
            .put("from_login_session_id", login);
    }

    private static JSONObject page(boolean running, boolean live) throws Exception {
        JSONObject part = new JSONObject().put("id", "prt_owned_tool").put("kind", "tool")
            .put("tool", "owned_long_tool").put("state", running ? "running" : "completed");
        JSONObject message = new JSONObject().put("id", "msg_002").put("role", "assistant")
            .put("active", running).put("created", 2).put("completed", running ? 0 : 3)
            .put("parts", new JSONArray().put(part));
        if (live) message.getJSONArray("parts").put(new JSONObject().put("id", "prt_final")
            .put("kind", "text").put("text", "Owned completed final answer"));
        JSONArray messages = new JSONArray().put(message);
        if (!live) messages.put(new JSONObject().put("id", "msg_001").put("role", "user")
            .put("parts", new JSONArray().put(new JSONObject().put("id", "prt_older")
                .put("kind", "text").put("text", "Owned original request"))));
        JSONObject page = new JSONObject().put("ok", true).put("messages", messages)
            .put("busy", running).put("turnId", running ? "msg_002" : "")
            .put("permissions", new JSONArray()).put("questions", new JSONArray())
            .put("questionMessages", new JSONArray());
        if (!live) {
            page.put("permissions", new JSONArray().put(new JSONObject().put("id", "old-permission")));
            page.put("questions", new JSONArray().put(new JSONObject().put("id", "old-question")));
            page.put("questionMessages", new JSONArray().put(new JSONObject().put("id", "old-question-row")
                .put("role", "assistant").put("parts", new JSONArray())));
        }
        return page;
    }

    private String visibleToolState() throws Exception {
        JSONArray messages = controller.state.data.getJSONArray("messages");
        for (int i = 0; i < messages.length(); i++) {
            JSONObject message = messages.getJSONObject(i);
            if (message.optString("id").equals("msg_002"))
                return message.getJSONArray("parts").getJSONObject(0).getString("state");
        }
        throw new AssertionError("Owned assistant was not visible");
    }

    private String visibleFinalText() throws Exception {
        JSONArray messages = controller.state.data.getJSONArray("messages");
        for (int i = 0; i < messages.length(); i++) {
            JSONObject message = messages.getJSONObject(i);
            if (!message.optString("id").equals("msg_002")) continue;
            JSONArray parts = message.getJSONArray("parts");
            for (int j = 0; j < parts.length(); j++)
                if (parts.getJSONObject(j).optString("kind").equals("text"))
                    return parts.getJSONObject(j).optString("text");
        }
        return "";
    }

    private void drainWorker() throws Exception {
        Field worker = AIAssistantController.class.getDeclaredField("worker"); worker.setAccessible(true);
        CompletableFuture<Void> done = new CompletableFuture<>();
        ((Handler) worker.get(controller)).post(() -> done.complete(null));
        done.get(3, TimeUnit.SECONDS);
        Shadows.shadowOf(Looper.getMainLooper()).idle();
    }

    private static final class Reads implements AIAssistantController.SessionReads {
        final CountDownLatch started = new CountDownLatch(1);
        final AtomicInteger requests = new AtomicInteger();
        volatile BiConsumer<JSONObject, String> complete;
        volatile JSONObject historyOwner;
        volatile JSONObject taskRequest;
        volatile BiConsumer<JSONObject, JSONObject> taskReceived;
        final List<BiConsumer<String, String>> taskSent = new CopyOnWriteArrayList<>();
        @Override public void history(JSONObject owner, String before, int limit,
                BiConsumer<JSONObject, String> completion) {
            historyOwner = owner;
            complete = completion; requests.incrementAndGet(); started.countDown();
        }
        @Override public String command(JSONObject owner, JSONObject request,
                BiConsumer<String, String> sent, BiConsumer<JSONObject, JSONObject> received) {
            if (AIAssistantController.isSessionTaskOperation(request.optString("action"))) {
                taskRequest = request; taskReceived = received;
                taskSent.add(sent);
                sent.accept(request.optString("requestId"), "");
                return request.optString("requestId");
            }
            // A metadata read can be initiated after the initial history page.
            // Keep it pending; no task or mutable command is executed by this seam.
            sent.accept("owned-metadata-read", "");
            return "owned-metadata-read";
        }
    }

    @Implements(value = AIAssistantController.class, isInAndroidSdk = false)
    public static final class OwnedNative {
        @Implementation protected void initialize() { }
        @Implementation protected static void nativeDestroy(long handle) {
            fail("No native session was created by this read-only fixture");
        }
    }
}

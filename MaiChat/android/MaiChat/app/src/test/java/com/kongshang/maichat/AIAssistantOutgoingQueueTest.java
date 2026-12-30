// 文件作用：用确定性存储验证持久接收先于清稿、明确失败不堵塞后续输入、未知收据不重播和会话 FIFO。
package com.kongshang.maichat;

import static org.junit.Assert.*;
import java.io.IOException;
import org.json.JSONArray;
import org.json.JSONObject;
import org.junit.Test;

public final class AIAssistantOutgoingQueueTest {
    @Test public void incompleteAndAmbiguousReceiptsCannotTriggerAutomaticResend() throws Exception {
        assertTrue(AIAssistantSubmission.rejected(new JSONObject().put("ok", false)));
        for (JSONObject reply : new JSONObject[] {new JSONObject(), new JSONObject().put("ok", "false"),
                new JSONObject().put("ok", false).put("delivery_unknown", true),
                new JSONObject().put("ok", false).put("user_message_id", "accepted"),
                new JSONObject().put("ok", true)}) {
            assertFalse(AIAssistantSubmission.rejected(AIAssistantSubmission.receipt(reply, "enqueue", "")));
        }
    }

    @Test public void onlyDefiniteRejectionsSpendTwoPersistedRetries() throws Exception {
        MemoryStorage storage = new MemoryStorage();
        AIAssistantOutgoingQueue queue = new AIAssistantOutgoingQueue(storage);
        String id = queue.enqueue("owner", payload("hello"));
        for (int pass = 1; pass <= 3; pass++) {
            queue.transition(id, "dispatching", null);
            queue.reject(id, 10000);
            queue = new AIAssistantOutgoingQueue(storage);
            JSONObject row = queue.entry(id);
            assertEquals(id, row.getString("id"));
            assertEquals(pass == 3 ? "failed" : "queued", row.getString("state"));
            if (pass < 3) assertEquals(10000 + pass * 1000, row.getLong("retryAt"));
        }
        String other = queue.enqueue("owner", payload("unknown"));
        queue.transition(other, "dispatching", null);
        queue.transition(other, "unknown", null);
        queue.reject(other, 10000);
        assertEquals("unknown", queue.entry(other).getString("state"));
        assertFalse(queue.entry(other).has("retryAt"));
    }

    private static final class MemoryStorage implements AIAssistantOutgoingQueue.Storage {
        String saved = "";
        boolean writable = true;
        public String read() { return saved; }
        public boolean write(String value) { if (!writable) return false; saved = value; return true; }
    }
    @Test public void forwardedTextStaysInConversationUntilCanonicalRowArrives() throws Exception {
        AIAssistantOutgoingRows rows = new AIAssistantOutgoingRows();
        JSONObject item = new JSONObject().put("id", "one").put("owner", "remote-one")
            .put("payload", payload("Hello").put("operation", "enqueue"));
        JSONArray outbox = new JSONArray().put(item);
        for (String phase : new String[]{"queued", "preparing", "dispatching", "forwarded"}) {
            item.put("state", phase);
            JSONArray visible = rows.visible("remote-one", outbox, null, null);
            assertEquals(1, visible.length());
            JSONObject prompt = visible.getJSONObject(0);
            assertEquals("user", prompt.getString("role"));
            assertTrue(prompt.getJSONArray("parts").getJSONObject(0).getString("text").startsWith("Hello"));
            assertEquals(0, rows.visible("remote-two", outbox, null, null).length());
        }
        rows.acknowledge(item, "canonical");
        JSONArray second = new JSONArray().put(new JSONObject(item.toString()).put("id", "two"));
        assertEquals(2, rows.visible("remote-one", second, null, null).length());
        JSONArray canonical = new JSONArray().put(new JSONObject().put("role", "user").put("id", "canonical"));
        assertEquals(1, rows.visible("remote-one", second, canonical, null).length());
        assertEquals(0, rows.visible("remote-one", new JSONArray(), null, null).length());
        assertTrue(AIAssistantOutgoingRows.preview(item.put("state", "unknown")));
        assertTrue(AIAssistantOutgoingRows.preview(item.put("state", "failed")));
    }

    @Test public void failedAndUnknownStayBeforeLaterRepliesAndKeepCaptureOrder() throws Exception {
        AIAssistantOutgoingRows rows = new AIAssistantOutgoingRows();
        JSONArray outbox = new JSONArray();
        for (String id : new String[]{"voice-z", "voice-a"}) {
            outbox.put(new JSONObject().put("id", id).put("owner", "remote-one").put("created", 100)
                .put("state", id.equals("voice-z") ? "failed" : "unknown").put("payload", payload(id)));
        }
        JSONArray history = new JSONArray().put(new JSONObject().put("role", "assistant")
            .put("id", "later").put("created", 200).put("parts", new JSONArray()));
        JSONArray prompts = rows.visible("remote-one", outbox, history, null);
        JSONArray result = AIAssistantQuestionConversation.messages(history, null, null, null, null, prompts);
        assertEquals("voice-z", result.getJSONObject(0).getString("id"));
        assertEquals("voice-a", result.getJSONObject(1).getString("id"));
        assertEquals("later", result.getJSONObject(2).getString("id"));
        assertEquals(1, history.length());
    }

    private JSONObject payload(String text) throws Exception {
        return new JSONObject().put("session", "session-one").put("text", text)
            .put("quoteMessageId", "quote-one").put("turnId", "turn-one")
            .put("operation", "steer").put("files", new JSONArray().put(
                new JSONObject().put("path", "private/input.jpg").put("mimeType", "image/jpeg")));
    }
    @Test public void failedCommitDoesNotAcceptOrForgetTheDraft() throws Exception {
        MemoryStorage storage = new MemoryStorage();
        AIAssistantOutgoingQueue queue = new AIAssistantOutgoingQueue(storage);
        storage.writable = false;
        try { queue.enqueue("owner-one", payload("first")); fail("A failed write must reject intake"); }
        catch (IOException expected) { }
        assertEquals(0, queue.entries().length());
    }
    @Test public void reloadKeepsUnknownDeliveryAndBlocksOnlyItsOriginalOwner() throws Exception {
        MemoryStorage storage = new MemoryStorage();
        AIAssistantOutgoingQueue queue = new AIAssistantOutgoingQueue(storage);
        String first = queue.enqueue("owner-one", payload("first"));
        String second = queue.enqueue("owner-one", payload("second"));
        String other = queue.enqueue("owner-two", payload("other"));
        queue.transition(first, "dispatching", null);
        AIAssistantOutgoingQueue restored = new AIAssistantOutgoingQueue(storage);
        assertEquals("unknown", restored.head("owner-one").getString("state"));
        assertEquals(first, restored.head("owner-one").getString("id"));
        assertEquals(other, restored.head("owner-two").getString("id"));
        assertFalse(second.equals(restored.head("owner-one").getString("id")));
    }
    @Test public void acceptedReceiptAdvancesFifoAndCaptureCannotBeMutated() throws Exception {
        AIAssistantOutgoingQueue queue = new AIAssistantOutgoingQueue(new MemoryStorage());
        JSONObject original = payload("first");
        String first = queue.enqueue("owner-one", original);
        String second = queue.enqueue("owner-one", payload("second"));
        original.put("text", "changed").getJSONArray("files").getJSONObject(0).put("path", "changed.jpg");
        JSONObject entry = queue.head("owner-one");
        assertEquals("first", entry.getJSONObject("payload").getString("text"));
        assertEquals("private/input.jpg", entry.getJSONObject("payload").getJSONArray("files")
            .getJSONObject(0).getString("path"));
        assertEquals("quote-one", entry.getJSONObject("payload").getString("quoteMessageId"));
        assertNotEquals(first, second);
        queue.transition(first, "dispatching", null);
        queue.accept(first, "message-one", "turn-one");
        assertEquals(second, queue.head("owner-one").getString("id"));
    }
    @Test public void failedFirstSendRetainsItsCaptureAndLetsThreeLaterInputsAdvanceInOrder() throws Exception {
        AIAssistantOutgoingQueue queue = new AIAssistantOutgoingQueue(new MemoryStorage());
        JSONObject original = payload("first").put("operation", "").put("turnId", "");
        String first = queue.enqueue("owner-one", original);
        String second = queue.enqueue("owner-one", payload("second").put("operation", "").put("turnId", ""));
        String third = queue.enqueue("owner-one", payload("third"));
        String fourth = queue.enqueue("owner-one", payload("fourth").put("operation", "").put("turnId", ""));
        String other = queue.enqueue("owner-two", payload("other"));
        queue.transition(first, "dispatching", null);
        queue.transition(first, "failed", null);

        assertEquals(second, queue.head("owner-one").getString("id"));
        assertEquals("queued", queue.head("owner-one").getString("state"));
        queue.transition(second, "dispatching", null);
        queue.accept(second, "message-two", "turn-two");
        assertEquals(third, queue.head("owner-one").getString("id"));
        assertEquals("A captured steer must keep its original turn", "turn-one",
            queue.head("owner-one").getJSONObject("payload").getString("turnId"));
        queue.transition(third, "dispatching", null);
        queue.accept(third, "message-three", "turn-one");
        assertEquals(fourth, queue.head("owner-one").getString("id"));
        assertEquals("turn-two", queue.head("owner-one").getJSONObject("payload").getString("turnId"));
        queue.transition(fourth, "dispatching", null);
        queue.accept(fourth, "message-four", "turn-two");

        assertNull("A retained rejection must never become an automatic resend", queue.head("owner-one"));
        assertEquals("failed", queue.entry(first).getString("state"));
        assertEquals(original.toString(), queue.entry(first).getJSONObject("payload").toString());
        assertEquals(other, queue.head("owner-two").getString("id"));
        assertEquals("turn-one", queue.head("owner-two").getJSONObject("payload").getString("turnId"));
    }
    @Test public void restoredFailedFirstInputStillAllowsThreeLaterQueuedInputs() throws Exception {
        MemoryStorage storage = new MemoryStorage();
        AIAssistantOutgoingQueue queue = new AIAssistantOutgoingQueue(storage);
        String first = queue.enqueue("owner-one", payload("first"));
        String[] later = new String[] { queue.enqueue("owner-one", payload("second")),
            queue.enqueue("owner-one", payload("third")), queue.enqueue("owner-one", payload("fourth")) };
        queue.transition(first, "preparing", null);
        queue.transition(first, "failed", null);
        AIAssistantOutgoingQueue restored = new AIAssistantOutgoingQueue(storage);

        for (int i = 0; i < later.length; i++) {
            assertEquals(later[i], restored.head("owner-one").getString("id"));
            assertEquals("queued", restored.head("owner-one").getString("state"));
            restored.transition(later[i], "dispatching", null);
            restored.accept(later[i], "message-" + i, "turn-one");
        }
        assertNull(restored.head("owner-one"));
        assertEquals("failed", restored.entry(first).getString("state"));
        assertEquals("first", restored.entry(first).getJSONObject("payload").getString("text"));
        assertEquals(1, restored.entries().length());
    }
    @Test public void failedLocalInputRequiresExplicitRestoreAndFreshEnqueueBehindLaterInputs() throws Exception {
        AIAssistantOutgoingQueue queue = new AIAssistantOutgoingQueue(new MemoryStorage());
        JSONObject original = payload("rejected");
        String first = queue.enqueue("owner-one", original);
        String second = queue.enqueue("owner-one", payload("later"));
        queue.transition(first, "failed", null);
        assertEquals(second, queue.head("owner-one").getString("id"));
        try { queue.retryInput(first); fail("Local sends have no remote durable input deduplication"); }
        catch (IOException expected) { }

        JSONObject restored = queue.restore(first);
        assertEquals(original.toString(), restored.toString());
        assertNull(queue.entry(first));
        String retry = queue.enqueue("owner-one", restored);
        assertNotEquals(first, retry);
        assertEquals(second, queue.head("owner-one").getString("id"));
        queue.transition(second, "dispatching", null);
        queue.accept(second, "message-later", "turn-later");
        assertEquals(retry, queue.head("owner-one").getString("id"));
        assertEquals("turn-one", queue.head("owner-one").getJSONObject("payload").getString("turnId"));
    }
    @Test public void unknownLocalSendAndSteerStillBlockOnlyTheirOriginalOwnerAfterReload() throws Exception {
        for (String operation : new String[] { "", "steer" }) {
            MemoryStorage storage = new MemoryStorage();
            AIAssistantOutgoingQueue queue = new AIAssistantOutgoingQueue(storage);
            String first = queue.enqueue("owner-one", payload("first").put("operation", operation));
            queue.enqueue("owner-one", payload("later"));
            String other = queue.enqueue("owner-two", payload("other"));
            queue.transition(first, "dispatching", null);
            AIAssistantOutgoingQueue restored = new AIAssistantOutgoingQueue(storage);
            assertEquals(first, restored.head("owner-one").getString("id"));
            assertEquals("unknown", restored.head("owner-one").getString("state"));
            assertEquals(other, restored.head("owner-two").getString("id"));
            try { restored.restore(first); fail("Unknown delivery cannot be replayed as a fresh send"); }
            catch (IOException expected) { }
        }
    }
    @Test public void firstSessionCreationRetargetsAllUnsentClicksTogether() throws Exception {
        AIAssistantOutgoingQueue queue = new AIAssistantOutgoingQueue(new MemoryStorage());
        JSONObject first = payload("first").put("session", "");
        String firstId = queue.enqueue("local:", first);
        queue.enqueue("local:", payload("second").put("session", ""));
        queue.retarget("local:", "local:created", "created");
        assertNull(queue.head("local:"));
        assertEquals(firstId, queue.head("local:created").getString("id"));
        assertEquals("created", queue.entries().getJSONObject(1).getJSONObject("payload").getString("session"));
    }
    @Test public void failedEmptySessionInputStaysRecoverableWhileLaterClicksRetargetTogether() throws Exception {
        AIAssistantOutgoingQueue queue = new AIAssistantOutgoingQueue(new MemoryStorage());
        String failed = queue.enqueue("local:", payload("rejected").put("session", ""));
        String second = queue.enqueue("local:", payload("second").put("session", ""));
        String third = queue.enqueue("local:", payload("third").put("session", ""));
        queue.transition(failed, "failed", null);
        queue.retarget("local:", "local:created", "created");

        assertNull(queue.head("local:"));
        assertEquals(second, queue.head("local:created").getString("id"));
        assertEquals("created", queue.entry(third).getJSONObject("payload").getString("session"));
        assertEquals("local:", queue.entry(failed).getString("owner"));
        assertEquals("", queue.entry(failed).getJSONObject("payload").getString("session"));
        assertEquals("rejected", queue.restore(failed).getString("text"));
    }
    @Test public void failedStateWriteKeepsThePreviouslySavedCapture() throws Exception {
        MemoryStorage storage = new MemoryStorage();
        AIAssistantOutgoingQueue queue = new AIAssistantOutgoingQueue(storage);
        String id = queue.enqueue("owner-one", payload("first"));
        String saved = storage.saved;
        storage.writable = false;
        try { queue.transition(id, "dispatching", null); fail("Dispatch must not precede its durable binding"); }
        catch (IOException expected) { }
        assertEquals(saved, storage.saved);
        assertEquals("queued", queue.head("owner-one").getString("state"));
    }
    @Test public void unknownCannotBeRestoredAsANewSendButExplicitRejectionCan() throws Exception {
        AIAssistantOutgoingQueue queue = new AIAssistantOutgoingQueue(new MemoryStorage());
        String id = queue.enqueue("owner-one", payload("first"));
        queue.transition(id, "dispatching", null); queue.transition(id, "unknown", null);
        try { queue.restore(id); fail("Unknown delivery must never be copied into a new send"); }
        catch (IOException expected) { }
        assertEquals(id, queue.head("owner-one").getString("id"));
        String failed = queue.enqueue("owner-two", payload("rejected"));
        queue.transition(failed, "failed", null);
        assertEquals("rejected", queue.restore(failed).getString("text"));
        assertNull(queue.head("owner-two"));
    }
    @Test public void oversizedCaptureIsRejectedBeforeTheDraftCanBeDetached() throws Exception {
        AIAssistantOutgoingQueue queue = new AIAssistantOutgoingQueue(new MemoryStorage());
        try { queue.enqueue("owner-one", payload("x".repeat(128 * 1024))); fail("Bounded intake must reject oversized payload"); }
        catch (IOException expected) { }
        assertEquals(0, queue.entries().length());
    }
    @Test public void interruptedPreparationIsStillUndispatchedAndCanResumeWithItsOriginalBinding() throws Exception {
        MemoryStorage storage = new MemoryStorage();
        AIAssistantOutgoingQueue queue = new AIAssistantOutgoingQueue(storage);
        String id = queue.enqueue("owner-one", payload("first"));
        JSONArray saved = new JSONArray(storage.saved);
        saved.getJSONObject(0).put("state", "preparing"); storage.saved = saved.toString();
        AIAssistantOutgoingQueue restored = new AIAssistantOutgoingQueue(storage);
        assertEquals("queued", restored.head("owner-one").getString("state"));
        assertEquals(id, restored.head("owner-one").getString("id"));
        assertEquals("turn-one", restored.head("owner-one").getJSONObject("payload").getString("turnId"));
    }
    @Test public void onlyFirstRapidSendClaimsAPendingQuestionAndLaterTextKeepsItsTurn() throws Exception {
        AIAssistantOutgoingQueue queue = new AIAssistantOutgoingQueue(new MemoryStorage());
        JSONObject answer = payload("Use folder A").put("operation", "answer").put("questionId", "question-one");
        String first = queue.enqueue("owner-one", answer);
        String second = queue.enqueue("owner-one", answer);
        queue.enqueue("owner-two", answer);
        JSONArray items = queue.entries();
        assertEquals("answer", items.getJSONObject(0).getJSONObject("payload").getString("operation"));
        assertEquals("steer", items.getJSONObject(1).getJSONObject("payload").getString("operation"));
        assertEquals("", items.getJSONObject(1).getJSONObject("payload").optString("questionId"));
        assertEquals("turn-one", items.getJSONObject(1).getJSONObject("payload").getString("turnId"));
        assertEquals("answer", items.getJSONObject(2).getJSONObject("payload").getString("operation"));
        queue.transition(first, "dispatching", null);
        queue.acceptAnswer(first, "question-one");
        assertEquals(second, queue.head("owner-one").getString("id"));
        queue.enqueue("owner-one", answer);
        JSONObject lateClick = queue.entries().getJSONObject(queue.entries().length() - 1).getJSONObject("payload");
        assertEquals("An ACK processed before the UI snapshot must still reserve this question", "steer", lateClick.getString("operation"));
    }
    @Test public void answerAcknowledgmentMustMatchTheCapturedQuestionAndDurablyRemoveOnlyItsHead() throws Exception {
        MemoryStorage storage = new MemoryStorage();
        AIAssistantOutgoingQueue queue = new AIAssistantOutgoingQueue(storage);
        String id = queue.enqueue("owner-one", payload("answer").put("operation", "answer").put("questionId", "question-one"));
        queue.transition(id, "dispatching", null);
        try { queue.acceptAnswer(id, "question-two"); fail("A different question cannot acknowledge this text"); }
        catch (IOException expected) { }
        assertEquals(id, queue.head("owner-one").getString("id"));
        storage.writable = false;
        try { queue.acceptAnswer(id, "question-one"); fail("Failed durable removal must keep the original answer"); }
        catch (IOException expected) { }
        assertEquals(id, queue.head("owner-one").getString("id"));
    }

    @Test public void parallelQuestionsAreClaimedInOrderBeforeFurtherTextBecomesSteering() throws Exception {
        AIAssistantOutgoingQueue queue = new AIAssistantOutgoingQueue(new MemoryStorage());
        JSONObject answer = payload("answer").put("operation", "answer").put("questionId", "question-one")
            .put("questionCandidates", new JSONArray().put(new JSONObject().put("id", "question-one").put("partId", "part-one"))
                .put(new JSONObject().put("id", "question-two").put("partId", "part-two")));
        queue.enqueue("owner-one", answer); queue.enqueue("owner-one", answer); queue.enqueue("owner-one", answer);
        JSONArray rows = queue.entries();
        assertEquals("question-one", rows.getJSONObject(0).getJSONObject("payload").getString("questionId"));
        assertEquals("question-two", rows.getJSONObject(1).getJSONObject("payload").getString("questionId"));
        assertEquals("part-two", rows.getJSONObject(1).getJSONObject("payload").getJSONObject("question").getString("partId"));
        assertEquals("steer", rows.getJSONObject(2).getJSONObject("payload").getString("operation"));
    }

    @Test public void remoteInputsForwardBeforeOwnerReceiptsAndAcceptOutOfOrder() throws Exception {
        MemoryStorage storage = new MemoryStorage();
        AIAssistantOutgoingQueue queue = new AIAssistantOutgoingQueue(storage);
        JSONObject input = payload("same text").put("operation", "enqueue").put("turnId", "");
        String first = queue.enqueue("remote:one", input);
        String second = queue.enqueue("remote:one", input);
        String third = queue.enqueue("remote:one", input);
        queue.transition(first, "dispatching", null);
        queue.transition(first, "forwarded", null);
        assertEquals(second, queue.head("remote:one").getString("id"));
        queue.transition(second, "dispatching", null);
        queue.transition(second, "forwarded", null);
        queue.transition(third, "dispatching", null);
        queue.transition(third, "forwarded", null);
        assertNull(queue.head("remote:one"));
        queue.accept(second, "user-two", "");
        queue.accept(first, "user-one", "");
        assertEquals(third, queue.entries().getJSONObject(0).getString("id"));
        AIAssistantOutgoingQueue restored = new AIAssistantOutgoingQueue(storage);
        assertEquals("unknown", restored.entry(third).getString("state"));
        restored.retryInput(third);
        assertEquals(third, restored.head("remote:one").getString("id"));
        assertEquals("same text", restored.head("remote:one").getJSONObject("payload").getString("text"));
        restored.transition(third, "dispatching", null);
        restored.accept(third, "user-three", "");
        assertEquals(0, restored.entries().length());
    }
}

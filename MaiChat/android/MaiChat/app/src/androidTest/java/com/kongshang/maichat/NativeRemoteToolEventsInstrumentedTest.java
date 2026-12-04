package com.kongshang.maichat;

import static org.junit.Assert.assertEquals;
import static org.junit.Assert.assertFalse;
import static org.junit.Assert.assertNotNull;
import static org.junit.Assert.assertNull;
import static org.junit.Assert.assertTrue;

import androidx.test.ext.junit.runners.AndroidJUnit4;
import java.lang.reflect.Field;
import java.lang.reflect.Method;
import java.nio.charset.StandardCharsets;
import java.util.ArrayList;
import java.util.Base64;
import java.util.List;
import org.json.JSONObject;
import org.junit.Test;
import org.junit.runner.RunWith;

/** Exercises the packaged JNI library without contacting IM, Agent, or a model provider. */
@RunWith(AndroidJUnit4.class)
public final class NativeRemoteToolEventsInstrumentedTest {
    private static final String SCOPE = "[123,\"owner-\u4e2d\ud83d\ude00\"]";
    private static final String PEER = "peer-\u6587\ud83d\ude00";
    private static final String SOURCE = "session-\u4e2d\ud83d\ude00";
    private static final String OUTPUT = "prefix\n\u4e2d\u6587\ud83d\ude00\u0000suffix\n";

    @Test public void lifecyclePreservesUnicodeAndReturnsOnlyCanonicalUpdates() throws Exception {
        try (NativeRemoteToolEvents core = new NativeRemoteToolEvents()) {
            byte[] started = frames(event("tool_started", 0), "start", 5120).get(0);
            NativeRemoteToolEvents.Result first = core.processFrame(SCOPE, PEER, started, 1000);
            assertStatus("Updated", first);
            assertTrue(first.isNewCard);
            assertEquals(SCOPE, new JSONObject(first.cardJson).getString("scopeKey"));
            assertEquals(PEER, new JSONObject(first.cardJson).getString("peerId"));
            assertEquals(SOURCE, new JSONObject(first.cardJson).getString("sourceSessionId"));
            assertStatus("Duplicate", core.processFrame(SCOPE, PEER, started, 1001));

            JSONObject delta = event("tool_output_delta", 1).put("delta", OUTPUT);
            NativeRemoteToolEvents.Result update = deliver(core, delta, "delta");
            assertStatus("Updated", update);
            assertFalse(update.isNewCard);
            assertEquals(first.cardKey, update.cardKey);
            assertEquals(OUTPUT, new JSONObject(update.cardJson).getString("output"));

            JSONObject completed = event("tool_completed", 2);
            completed.getJSONObject("item").put("aggregatedOutput", OUTPUT).put("exitCode", 7)
                    .put("status", "failed");
            NativeRemoteToolEvents.Result terminal = deliver(core, completed, "complete");
            assertStatus("Updated", terminal);
            JSONObject card = new JSONObject(terminal.cardJson);
            assertEquals(OUTPUT, card.getString("output"));
            assertEquals("failed", card.getString("phase"));
            assertTrue(card.getBoolean("completed"));
            assertFalse(card.getBoolean("running"));
            assertStatus("Ignored", deliver(core, event("tool_output_delta", 3), "late"));
        }
    }

    @Test public void reassemblesOutOfOrderPartsWithoutCrossingPeers() throws Exception {
        StringBuilder text = new StringBuilder();
        for (int index = 0; index < 1800; ++index) text.append("\u4e2d\u6587\ud83d\ude00");
        JSONObject completed = event("tool_completed", 0);
        completed.getJSONObject("item").put("aggregatedOutput", text.toString());
        List<byte[]> frames = frames(completed, "multipart", 5120);
        assertTrue(frames.size() > 2);
        try (NativeRemoteToolEvents core = new NativeRemoteToolEvents()) {
            assertStatus("Partial", core.processFrame(SCOPE, "other-peer", frames.get(0), 1000));
            for (int index = frames.size() - 1; index >= 0; --index) {
                NativeRemoteToolEvents.Result result = core.processFrame(SCOPE, PEER, frames.get(index), 1000);
                if (index > 0) {
                    assertStatus("Partial", result);
                    assertStatus("Duplicate", core.processFrame(SCOPE, PEER, frames.get(index), 1001));
                } else {
                    assertStatus("Updated", result);
                    assertEquals(text.toString(), new JSONObject(result.cardJson).getString("output"));
                }
            }
        }
    }

    @Test public void restoreClearAndInstancesRetainIndependentState() throws Exception {
        try (NativeRemoteToolEvents first = new NativeRemoteToolEvents();
             NativeRemoteToolEvents second = new NativeRemoteToolEvents()) {
            NativeRemoteToolEvents.Result created = deliver(first, event("tool_started", 0), "same");
            assertStatus("Updated", created);
            assertStatus("Updated", deliver(second, event("tool_started", 0), "same"));
            second.clear();
            assertStatus("Invalid", second.restoreCard("other-owner", PEER, created.cardJson));
            assertStatus("Invalid", second.restoreCard(SCOPE, "other-peer", created.cardJson));
            NativeRemoteToolEvents.Result restored = second.restoreCard(SCOPE, PEER, created.cardJson);
            assertStatus("Updated", restored);
            assertTrue(restored.isNewCard);
            assertEquals(created.cardKey, restored.cardKey);
            assertStatus("Duplicate", second.restoreCard(SCOPE, PEER, created.cardJson));
            first.clear();
            assertStatus("Updated", deliver(first, event("tool_started", 0), "same"));
            assertStatus("Duplicate", second.restoreCard(SCOPE, PEER, created.cardJson));
        }
    }

    @Test public void exposesCoreRejectionStatusesWithoutCreatingCards() throws Exception {
        try (NativeRemoteToolEvents core = new NativeRemoteToolEvents()) {
            assertStatus("NotTool", core.processFrame(SCOPE, PEER, utf8("{\"namespace\":\"other\"}"), 1));
            assertStatus("Invalid", core.processFrame(SCOPE, PEER, utf8("{"), 1));
            assertStatus("Invalid", core.processFrame(null, PEER, new byte[0], 1));
            assertStatus("Invalid", core.processFrame(SCOPE, null, null, 1));
            assertStatus("Invalid", core.restoreCard(SCOPE, PEER, null));
            List<byte[]> split = frames(event("tool_started", 0), "limit", 256);
            for (int index = 0; index < 65; ++index) {
                JSONObject pending = new JSONObject(new String(split.get(0), StandardCharsets.UTF_8));
                pending.put("transferId", "limit-" + index);
                assertStatus(index < 64 ? "Partial" : "LimitExceeded",
                        core.processFrame(SCOPE, PEER, utf8(pending.toString()), 1));
            }
        }
    }

    @Test public void closedAndStaleHandlesCannotAccessReleasedOrNewInstances() throws Exception {
        NativeRemoteToolEvents closed = new NativeRemoteToolEvents();
        Field field = NativeRemoteToolEvents.class.getDeclaredField("handle");
        field.setAccessible(true);
        long staleHandle = field.getLong(closed);
        closed.close();
        closed.close();
        closed.clear();
        byte[] frame = frames(event("tool_started", 0), "closed", 5120).get(0);
        assertStatus("Invalid", closed.processFrame(SCOPE, PEER, frame, 1));
        assertStatus("Invalid", closed.restoreCard(SCOPE, PEER, "{}"));
        Method process = NativeRemoteToolEvents.class.getDeclaredMethod("nativeProcessFrame",
                long.class, byte[].class, byte[].class, byte[].class, long.class);
        process.setAccessible(true);
        try (NativeRemoteToolEvents current = new NativeRemoteToolEvents()) {
            for (long invalidHandle : new long[] {0, staleHandle, Long.MAX_VALUE}) {
                byte[] response = (byte[]) process.invoke(null, invalidHandle, utf8(SCOPE), utf8(PEER), frame, 1L);
                JSONObject result = new JSONObject(new String(response, StandardCharsets.UTF_8));
                assertEquals("Invalid", result.getString("status"));
                assertTrue(result.isNull("cardJson"));
            }
            assertStatus("Updated", current.processFrame(SCOPE, PEER, frame, 1));
        }
    }

    private static void assertStatus(String expected, NativeRemoteToolEvents.Result result) {
        assertNotNull(result);
        assertEquals(expected, result.status);
        assertEquals("Updated".equals(expected), result.updated());
        if (result.updated()) {
            assertNotNull(result.cardJson);
            assertFalse(result.cardKey.isEmpty());
        } else {
            assertNull(result.cardJson);
            assertFalse(result.isNewCard);
        }
    }

    private static NativeRemoteToolEvents.Result deliver(NativeRemoteToolEvents core,
            JSONObject event, String transfer) throws Exception {
        NativeRemoteToolEvents.Result result = null;
        for (byte[] frame : frames(event, transfer, 5120)) result = core.processFrame(SCOPE, PEER, frame, 1000);
        return result;
    }

    // Field names and snapshots match SessionIM/tests/MaiRemoteToolEventsTest.cpp fixtures.
    private static JSONObject event(String kind, long sequence) throws Exception {
        JSONObject value = new JSONObject().put("protocolVersion", 1).put("provider", "codex")
                .put("sessionId", SOURCE).put("kind", kind).put("messageId", "message-" + sequence)
                .put("threadId", "thread").put("turnId", "turn").put("itemId", "call")
                .put("toolType", "commandExecution").put("sequence", sequence);
        if ("tool_output_delta".equals(kind)) {
            value.put("delta", "delta").put("outputKind", "output");
        } else {
            value.put("truncated", false).put("originalBytes", 128).put("item",
                    new JSONObject().put("id", "call").put("type", "commandExecution")
                            .put("command", "printf fixture").put("status",
                                    "tool_started".equals(kind) ? "inProgress" : "completed"));
        }
        return value;
    }

    private static List<byte[]> frames(JSONObject event, String transfer, int chunk) throws Exception {
        byte[] raw = utf8(event.toString());
        int count = (raw.length + chunk - 1) / chunk;
        List<byte[]> frames = new ArrayList<>();
        for (int index = 0; index < count; ++index) {
            byte[] part = java.util.Arrays.copyOfRange(raw, index * chunk, Math.min(raw.length, (index + 1) * chunk));
            frames.add(utf8(new JSONObject().put("namespace", "multi-ai-code-tool").put("version", 1)
                    .put("transferId", transfer).put("sourceSessionId", SOURCE).put("partIndex", index)
                    .put("partCount", count).put("data", Base64.getEncoder().encodeToString(part)).toString()));
        }
        return frames;
    }

    private static byte[] utf8(String value) { return value.getBytes(StandardCharsets.UTF_8); }
}

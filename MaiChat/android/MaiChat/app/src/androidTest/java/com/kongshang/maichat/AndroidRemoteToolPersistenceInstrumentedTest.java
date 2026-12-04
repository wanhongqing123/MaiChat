// 文件作用：隔离 APK 中串起生产 JNI、协调器和真实 SQLite；只创建本测试唯一数据库，不登录 SDK。
package com.kongshang.maichat;

import static org.junit.Assert.*;
import android.content.Context;
import androidx.test.ext.junit.runners.AndroidJUnit4;
import androidx.test.platform.app.InstrumentationRegistry;
import java.nio.charset.StandardCharsets;
import java.util.ArrayList;
import java.util.Arrays;
import java.util.Base64;
import java.util.List;
import java.util.UUID;
import org.json.JSONObject;
import org.junit.Test;
import org.junit.runner.RunWith;

@RunWith(AndroidJUnit4.class)
public final class AndroidRemoteToolPersistenceInstrumentedTest {
    private static final String OWNER = "fixture-owner", PEER = "fixture-peer", SOURCE = "fixture-source";
    private static final String SCOPE = "[\"123\",\"fixture-owner\"]";

    @Test public void realCoreReopensPartialTransferThenKeepsOneCardAndTerminalSnapshot() throws Exception {
        try (Fixture fixture = new Fixture()) {
            StringBuilder command = new StringBuilder("fixture ");
            for (int index = 0; index < 2200; index++) command.append('\u4e2d');
            JSONObject started = event("tool_started", 0);
            started.getJSONObject("item").put("command", command.toString());
            List<byte[]> parts = frames(started, "start");
            assertTrue(parts.size() > 1);
            assertTrue(fixture.ingest(parts.get(0), 1000, 1000).isEmpty());
            assertTrue(fixture.messages().isEmpty());
            assertEquals(1, fixture.store.loadToolFrames(OWNER, SCOPE, 1000).size());

            fixture.reopen();
            List<AndroidRemoteToolEvents.Publication> first = null;
            for (int index = 1; index < parts.size(); index++) first = fixture.ingest(parts.get(index), 1000, 1001);
            assertNotNull(first); assertEquals(1, first.size()); assertTrue(first.get(0).inserted);
            String key = first.get(0).message.id();
            assertEquals(1, fixture.messages().size());
            assertTrue(fixture.store.loadToolFrames(OWNER, SCOPE, 1001).isEmpty());

            JSONObject delta = event("tool_output_delta", 1).put("delta", "before reopen\n");
            assertEquals(1, fixture.deliver(delta, "delta1", 9000, 1002).size());
            fixture.reopen();
            JSONObject delta2 = event("tool_output_delta", 2).put("delta", "after reopen\n");
            List<AndroidRemoteToolEvents.Publication> resumed = fixture.deliver(delta2, "delta2", 10000, 1003);
            assertEquals(1, resumed.size()); assertFalse(resumed.get(0).inserted);
            assertEquals(key, resumed.get(0).message.id());
            assertEquals("before reopen\nafter reopen\n", new JSONObject(resumed.get(0).message.toolCardJson()).getString("output"));

            JSONObject complete = event("tool_completed", 3);
            complete.getJSONObject("item").put("aggregatedOutput", "terminal\n").put("exitCode", 7).put("status", "failed");
            fixture.deliver(complete, "complete", 20000, 1004);
            fixture.reopen();
            assertTrue(fixture.deliver(event("tool_output_delta", 4), "late", 30000, 1005).isEmpty());
            assertEquals(1, fixture.messages().size());
            RemoteIMMessage saved = fixture.messages().get(0);
            JSONObject canonical = new JSONObject(saved.toolCardJson());
            assertEquals(key, saved.id()); assertEquals(1000, saved.createdAtMillis());
            assertEquals(3, canonical.getInt("sequence")); assertTrue(canonical.getBoolean("completed"));
            assertEquals("failed", canonical.getString("phase")); assertEquals("terminal\n", canonical.getString("output"));
        }
    }

    @Test public void clearedHistoryAndExpiredGuardCannotReviveCardsOrTransportRows() throws Exception {
        try (Fixture fixture = new Fixture()) {
            List<byte[]> frames = frames(event("tool_started", 0), "first");
            fixture.ingest(frames.get(0), 1000, 1000);
            assertEquals(1, fixture.messages().size());
            fixture.store.setToolScope("[\"456\",\"fixture-owner\"]");
            assertTrue(fixture.messages().isEmpty());
            fixture.store.setToolScope(SCOPE);
            fixture.events.reset(); fixture.store.deleteConversation(OWNER, PEER);
            assertTrue(fixture.events.ingest(OWNER, SCOPE, PEER, frames.get(0), "late-sdk", 1000, 1001, () -> false).isEmpty());
            assertTrue(fixture.messages().isEmpty());
            assertTrue(fixture.store.loadToolFrames(OWNER, SCOPE, 1001).isEmpty());
            assertTrue(fixture.events.ingest(OWNER, SCOPE, PEER, "{".getBytes(StandardCharsets.UTF_8),
                "invalid", 1000, 1002, () -> true).isEmpty());
            assertTrue(fixture.messages().isEmpty());
        }
    }

    @Test public void restoredPartialCannotLiveBeyondItsOriginalTwoMinuteBudget() throws Exception {
        try (Fixture fixture = new Fixture()) {
            JSONObject started = event("tool_started", 0);
            started.getJSONObject("item").put("command", "x".repeat(6000));
            List<byte[]> parts = frames(started, "expiry");
            assertEquals(2, parts.size());
            assertTrue(fixture.ingest(parts.get(0), 1000, 1000).isEmpty());
            fixture.reopen();
            fixture.events.restore(OWNER, SCOPE, 120999, () -> true);
            assertTrue(fixture.ingest(parts.get(1), 1000, 121001).isEmpty());
            assertTrue(fixture.messages().isEmpty());
        }
    }

    private static final class Fixture implements AutoCloseable {
        final Context context = InstrumentationRegistry.getInstrumentation().getTargetContext();
        final String name = "t-" + UUID.randomUUID().toString().substring(0, 8) + ".db";
        AndroidChatHistoryStore store;
        AndroidRemoteToolEvents events;
        Fixture() {
            assertTrue("Run only the owned isolated APK", context.getPackageName().endsWith(".isolated"));
            open();
        }
        void open() { store = new AndroidChatHistoryStore(context, name); store.setToolScope(SCOPE); events = new AndroidRemoteToolEvents(store); }
        void reopen() { events.close(); store.close(); open(); }
        List<RemoteIMMessage> messages() { return store.loadConversationPage(OWNER, PEER, null, null, 20).messages(); }
        List<AndroidRemoteToolEvents.Publication> ingest(byte[] frame, long createdAt, long now) throws Exception {
            return events.ingest(OWNER, SCOPE, PEER, frame, "fixture-sdk", createdAt, now, () -> true);
        }
        List<AndroidRemoteToolEvents.Publication> deliver(JSONObject event, String transfer, long createdAt, long now) throws Exception {
            List<AndroidRemoteToolEvents.Publication> publications = new ArrayList<>();
            for (byte[] frame : frames(event, transfer)) publications.addAll(ingest(frame, createdAt, now));
            return publications;
        }
        @Override public void close() { events.close(); store.close(); context.deleteDatabase(name); }
    }

    private static JSONObject event(String kind, int sequence) throws Exception {
        JSONObject event = new JSONObject().put("protocolVersion", 1).put("provider", "codex").put("sessionId", SOURCE)
            .put("kind", kind).put("messageId", "message-" + sequence).put("threadId", "thread").put("turnId", "turn")
            .put("itemId", "call").put("toolType", "commandExecution").put("sequence", sequence);
        if ("tool_output_delta".equals(kind)) event.put("delta", "late").put("outputKind", "output");
        else event.put("truncated", false).put("originalBytes", 128).put("item", new JSONObject().put("id", "call")
            .put("type", "commandExecution").put("command", "fixture").put("status", "tool_started".equals(kind) ? "inProgress" : "completed"));
        return event;
    }
    private static List<byte[]> frames(JSONObject event, String transfer) throws Exception {
        byte[] raw = event.toString().getBytes(StandardCharsets.UTF_8);
        List<byte[]> frames = new ArrayList<>();
        int count = (raw.length + 5119) / 5120;
        for (int index = 0; index < count; index++) frames.add(new JSONObject().put("namespace", "multi-ai-code-tool")
            .put("version", 1).put("sourceSessionId", SOURCE).put("transferId", transfer).put("partIndex", index).put("partCount", count)
            .put("data", Base64.getEncoder().encodeToString(Arrays.copyOfRange(raw, index * 5120, Math.min(raw.length, (index + 1) * 5120))))
            .toString().getBytes(StandardCharsets.UTF_8));
        return frames;
    }
}

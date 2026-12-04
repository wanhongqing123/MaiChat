// 文件作用：注入共享核心回执替身，只验证 Android 先保存后发布和失效身份拦截；不声称验证 wire 归并。
package com.kongshang.maichat;

import static org.junit.Assert.*;
import android.content.Context;
import androidx.test.core.app.ApplicationProvider;
import java.lang.reflect.*;
import java.nio.charset.StandardCharsets;
import java.util.*;
import java.util.concurrent.atomic.*;
import java.util.function.*;
import org.json.*;
import org.junit.Test;
import org.junit.runner.RunWith;
import org.robolectric.RobolectricTestRunner;
import org.robolectric.annotation.Config;

@RunWith(RobolectricTestRunner.class)
@Config(sdk = 34)
public class AndroidRemoteToolCoordinatorTest {
    private static final String SCOPE = "[\"123\",\"owner\"]";

    @Test public void partialAndDuplicateNeverPublishAndUpdatedIsPersistedBeforePublication() throws Exception {
        try (Fixture f = new Fixture()) {
            f.replies.add(new NativeRemoteToolEvents.Result("Partial", "", null, false));
            assertTrue(f.ingest(0, () -> true).isEmpty());
            assertTrue(f.store.loadConversationPage("owner", "peer", null, null, 20).messages().isEmpty());
            f.replies.add(updated(0, false));
            List<?> published = f.ingest(1, () -> true);
            assertEquals(1, published.size());
            assertEquals(1, f.store.loadConversationPage("owner", "peer", null, null, 20).messages().size());
            f.replies.add(new NativeRemoteToolEvents.Result("Duplicate", "", null, false));
            assertTrue(f.ingest(1, () -> true).isEmpty());
            assertEquals(1, f.store.loadConversationSummaries("owner").size());
        }
    }

    @Test public void expiredLoginOrClearGuardCannotSaveOrPublishLateUpdatedCard() throws Exception {
        try (Fixture f = new Fixture()) {
            assertTrue(f.ingest(0, () -> false).isEmpty());
            assertEquals(0, f.calls.get());
            AtomicBoolean current = new AtomicBoolean(true);
            f.afterProcess = () -> current.set(false);
            f.replies.add(updated(0, false));
            assertTrue(f.ingest(0, current::get).isEmpty());
            assertTrue(f.store.loadConversationPage("owner", "peer", null, null, 20).messages().isEmpty());
        }
    }

    @Test public void restoreDoesNotRenewPartialTransferLifetime() throws Exception {
        try (Fixture f = new Fixture()) {
            JSONObject frame = new JSONObject().put("namespace", "multi-ai-code-tool").put("version", 1)
                .put("sourceSessionId", "source").put("transferId", "old").put("partIndex", 0).put("partCount", 2).put("data", "e30=");
            f.store.persistToolFrame("owner", SCOPE, "peer", frame.toString().getBytes(StandardCharsets.UTF_8), "sdk-old", 50, 1000);
            f.replies.add(new NativeRemoteToolEvents.Result("Partial", "", null, false));
            Method restore = f.type.getDeclaredMethod("restore", String.class, String.class, long.class, BooleanSupplier.class);
            restore.setAccessible(true); restore.invoke(f.coordinator, "owner", SCOPE, 120999L, (BooleanSupplier) () -> true);
            assertEquals("Restore must preserve original receive time", Long.valueOf(1000), f.times.get(0));
        }
    }

    @Test public void unavailablePersistentBaselineCannotBeOverwrittenByNewCandidates() throws Exception {
        try (Fixture f = new Fixture()) {
            NativeRemoteToolEvents.Result baseline = updated(0, false);
            JSONObject old = new JSONObject(baseline.cardJson).put("output", "baseline A");
            RemoteIMMessage persisted = new RemoteIMMessage(baseline.cardKey, "", "peer", "owner", "tool",
                RemoteIMMessage.Direction.INCOMING, RemoteIMMessage.Status.RECEIVED, 100, null, null, null, null, RemoteIMOrigin.MACHINE);
            persisted.setToolCard(SCOPE, old.toString());
            f.store.upsertToolCard("owner", SCOPE, "peer", "", persisted);
            f.restoreStatus = "LimitExceeded";
            for (int sequence = 1; sequence <= 2; sequence++) {
                NativeRemoteToolEvents.Result next = updated(sequence, false);
                f.replies.add(new NativeRemoteToolEvents.Result("Updated", next.cardKey,
                    new JSONObject(next.cardJson).put("output", "B").toString(), sequence == 1));
                try { f.ingest(0, () -> true); fail("An unrestored running baseline must be retained"); }
                catch (InvocationTargetException failure) { assertTrue(failure.getCause() instanceof IllegalStateException); }
                RemoteIMMessage saved = f.store.loadConversationPage("owner", "peer", null, null, 20).messages().get(0);
                assertEquals("baseline A", new JSONObject(saved.toolCardJson()).getString("output"));
                assertEquals(0, new JSONObject(saved.toolCardJson()).getInt("sequence"));
            }
        }
    }

    private static NativeRemoteToolEvents.Result updated(int sequence, boolean complete) throws Exception {
        String key = "tool-card:" + new JSONArray().put(SCOPE).put("peer").put("source").put("thread").put("turn").put("item");
        JSONObject card = new JSONObject().put("schema", "multi-ai-code-tool-card").put("version", 1)
            .put("scopeKey", SCOPE).put("peerId", "peer").put("sourceSessionId", "source").put("threadId", "thread")
            .put("turnId", "turn").put("itemId", "item").put("cardKey", key).put("sequence", sequence)
            .put("completed", complete).put("title", "shell").put("output", "output");
        return new NativeRemoteToolEvents.Result("Updated", key, card.toString(), sequence == 0);
    }

    private static final class Fixture implements AutoCloseable {
        final Context context = ApplicationProvider.getApplicationContext();
        final String name = "t-" + UUID.randomUUID().toString().substring(0, 8) + ".db";
        final AndroidChatHistoryStore store = new AndroidChatHistoryStore(context, name);
        final Deque<NativeRemoteToolEvents.Result> replies = new ArrayDeque<>();
        final AtomicInteger calls = new AtomicInteger();
        final List<Long> times = new ArrayList<>();
        Runnable afterProcess = () -> {};
        String restoreStatus = "Updated";
        final Class<?> type;
        final Object coordinator;
        Fixture() throws Exception {
            try { type = Class.forName("com.kongshang.maichat.AndroidRemoteToolEvents"); }
            catch (ClassNotFoundException missing) { throw new AssertionError("Android tool coordinator is missing"); }
            Class<?> engine = Class.forName(type.getName() + "$Engine");
            Supplier<Object> factory = () -> Proxy.newProxyInstance(engine.getClassLoader(), new Class<?>[]{engine}, (p,m,args) -> {
                if (m.getName().equals("processFrame")) { calls.incrementAndGet(); times.add((Long) args[3]); afterProcess.run(); return replies.removeFirst(); }
                if (m.getName().equals("restoreCard")) return new NativeRemoteToolEvents.Result(restoreStatus, "restored", "{}", false);
                return null;
            });
            Constructor<?> constructor = type.getDeclaredConstructor(AndroidChatHistoryStore.class, Supplier.class);
            constructor.setAccessible(true); coordinator = constructor.newInstance(store, factory);
            store.setToolScope(SCOPE);
        }
        List<?> ingest(int part, BooleanSupplier current) throws Exception {
            JSONObject frame = new JSONObject().put("namespace", "multi-ai-code-tool").put("version", 1)
                .put("sourceSessionId", "source").put("transferId", "transfer").put("partIndex", part).put("partCount", 2).put("data", "e30=");
            Method method = type.getDeclaredMethod("ingest", String.class, String.class, String.class, byte[].class,
                String.class, long.class, long.class, BooleanSupplier.class);
            method.setAccessible(true);
            return (List<?>) method.invoke(coordinator, "owner", SCOPE, "peer", frame.toString().getBytes(StandardCharsets.UTF_8),
                "sdk-" + part, 100L, 1000L, current);
        }
        @Override public void close() throws Exception {
            Method close = type.getDeclaredMethod("close"); close.setAccessible(true); close.invoke(coordinator);
            store.close(); context.deleteDatabase(name);
        }
    }
}

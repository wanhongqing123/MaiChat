package com.kongshang.maichat;

import static org.junit.Assert.*;

import android.os.Handler;
import android.os.Looper;
import androidx.test.core.app.ApplicationProvider;
import java.util.List;
import java.util.Map;
import java.util.UUID;
import java.util.concurrent.CompletableFuture;
import java.util.concurrent.CopyOnWriteArrayList;
import java.util.concurrent.CountDownLatch;
import java.util.concurrent.ExecutorService;
import java.util.concurrent.TimeUnit;
import java.util.concurrent.atomic.AtomicBoolean;
import java.util.function.BooleanSupplier;
import org.json.JSONArray;
import org.json.JSONObject;
import org.junit.After;
import org.junit.Before;
import org.junit.Rule;
import org.junit.Test;
import org.junit.rules.TemporaryFolder;
import org.junit.runner.RunWith;
import org.robolectric.RobolectricTestRunner;
import org.robolectric.Shadows;
import org.robolectric.annotation.Config;
import org.robolectric.util.ReflectionHelpers;

// Real SQLite, controller and ordinary route. Only the mailbox is synthetic.
@RunWith(RobolectricTestRunner.class)
@Config(sdk = 34)
public class MaiIMVisibleReadTest {
    @Rule public final TemporaryFolder root = new TemporaryFolder();
    private final List<JSONObject> reads = new CopyOnWriteArrayList<>();
    private final AtomicBoolean valid = new AtomicBoolean(true);
    private final CountDownLatch ack = new CountDownLatch(1);
    private final CountDownLatch release = new CountDownLatch(1);
    private final Handler main = new Handler(Looper.getMainLooper());
    private RemoteIMSessionController session;
    private ChatTransport.Receiver events;
    private AndroidChatHistoryStore db;
    private MaiIMChat route;
    private ExecutorService io;

    @Before public void start() throws Exception {
        LocalSettingsStore settings = new LocalSettingsStore(root.newFile("settings"));
        settings.save(new RemoteIMSettings("owner"));
        session = new RemoteIMSessionController(settings, new LocalChatHistoryStore(root.newFolder("history")));
        session.addContact("peer");
        db = new AndroidChatHistoryStore(ApplicationProvider.getApplicationContext(), "read-" + UUID.randomUUID() + ".db");
        ReflectionHelpers.setField(session, "historyStore", db);
        ReflectionHelpers.setField(session, "productionMode", true);
        ReflectionHelpers.setField(session, "mainHandler", main);
        ReflectionHelpers.setField(session, "listener", new RemoteIMSessionController.Listener() {
            public void onStateChanged() {}
            public void onError(String error) { fail(error); }
        });
        Map<String, RemoteIMGroup> groups = ReflectionHelpers.getField(session, "groupsById");
        groups.put("peer", new RemoteIMGroup("peer", "Group", 2));
        events = ReflectionHelpers.getField(session, "events");
        io = ReflectionHelpers.getField(session, "ioExecutor");
        AtomicBoolean first = new AtomicBoolean(true);
        route = new MaiIMChat("owner", (op, body) -> {
            JSONObject reply = new JSONObject().put("ok", true);
            switch (op) {
                case "connect": reply.put("user_id", "owner"); break;
                case "preferences": reply.put("rooms", new JSONArray()); break;
                case "history": reply.put("messages", new JSONArray()); break;
                case "groups": reply.put("groups", new JSONArray()); break;
                case "poll":
                    JSONArray rows = new JSONArray();
                    if (first.getAndSet(false)) rows.put(new JSONObject().put("id", "mi_first")
                            .put("delivery_id", "delivery").put("sender", "peer").put("receiver", "owner")
                            .put("group_id", "").put("created", 1L).put("kind", "text").put("content", "test"));
                    reply.put("messages", rows); break;
                case "ack": if ("delivery".equals(body.getJSONArray("ids").getString(0))) ack.countDown(); break;
                case "mark-read": reads.add(body); break;
                case "disconnect": break;
                default: throw new AssertionError(op);
            }
            return new StudioPhone.Reply(200, reply);
        }, new ChatTransport.Receiver() {
            public void onIncomingMessage(RemoteIMMessage message) { fail(); }
            public CompletableFuture<Boolean> persist(RemoteIMMessage message, BooleanSupplier current) {
                return events.persist(message, current);
            }
        }, valid::get, request -> { throw new AssertionError(); });
        ReflectionHelpers.setField(session, "chat", route);
        route.start();
        assertTrue(ack.await(5, TimeUnit.SECONDS));
        drain();
        assertTrue("delivery ACK must not imply a read", reads.isEmpty());
    }

    @After public void close() throws Exception {
        release.countDown();
        valid.set(false);
        route.stop();
        main.removeCallbacksAndMessages(null);
        io.shutdownNow();
        assertTrue(io.awaitTermination(5, TimeUnit.SECONDS));
        db.close();
    }

    private void foreground(boolean visible) {
        session.setAppForeground(visible);
        // No account service exists in this owned test.
        main.removeCallbacks(ReflectionHelpers.getField(session, "sessionValidation"));
    }

    private void drain() throws Exception {
        io.submit(() -> {}).get(5, TimeUnit.SECONDS);
        Shadows.shadowOf(Looper.getMainLooper()).idle();
        route.groups().get(5, TimeUnit.SECONDS); // serial mailbox barrier
    }

    private RemoteIMMessage incoming(String id, long at) {
        return new RemoteIMMessage("local-" + id, id, "peer", "owner", "text",
                RemoteIMMessage.Direction.INCOMING, RemoteIMMessage.Status.RECEIVED,
                at, null, null, null, null, RemoteIMOrigin.HUMAN);
    }

    private RemoteIMGroupMessage group(String id, long at) {
        return new RemoteIMGroupMessage(null, id, "peer", "member", "group text", at,
                RemoteIMGroupMessage.Status.RECEIVED);
    }

    private void expect(int count, String key, String id) throws Exception {
        drain();
        assertEquals(count, reads.size());
        JSONObject body = reads.get(count - 1);
        assertEquals(2, body.length());
        assertEquals("peer", body.getString(key));
        assertEquals(id, body.getString("through"));
    }

    @Test public void directOpenAndCommittedArrivalUseServerIdsOnly() throws Exception {
        foreground(true);
        session.selectContact("peer");
        drain();
        assertTrue(reads.isEmpty());
        session.setConversationVisible("peer", true);
        expect(1, "receiver", "mi_first");
        session.loadInitialMessages("peer");
        events.persist(incoming("sdk-foreign", 2), valid::get).get(5, TimeUnit.SECONDS);
        expect(1, "receiver", "mi_first");
        events.persist(incoming("mi_second", 3), valid::get).get(5, TimeUnit.SECONDS);
        events.persist(incoming("mi_second", 3), valid::get).get(5, TimeUnit.SECONDS);
        expect(2, "receiver", "mi_second");
    }

    @Test public void groupPageAndLiveInsertNeverReadTheSameNamedPeer() throws Exception {
        db.insertIncomingGroup("owner", group("mi_history", 2));
        foreground(true);
        session.setGroupConversationVisible("peer", true);
        session.loadGroupMessages("peer", true);
        // History -> SQL write -> main -> SQL read -> main. Drain the two
        // serial executors separately to avoid timing sleeps in this test.
        route.groups().get(5, TimeUnit.SECONDS);
        drain();
        expect(1, "group_id", "mi_history");
        events.persist(incoming("mi_elsewhere", 3), valid::get).get(5, TimeUnit.SECONDS);
        events.persist("owner", group("mi_new", 4), valid::get).get(5, TimeUnit.SECONDS);
        expect(2, "group_id", "mi_new");
    }

    @Test public void backgroundAndClosedRoomsStayUnreadUntilVisible() throws Exception {
        foreground(true);
        session.setConversationVisible("peer", true);
        expect(1, "receiver", "mi_first");
        foreground(false);
        events.persist(incoming("mi_later", 2), valid::get).get(5, TimeUnit.SECONDS);
        expect(1, "receiver", "mi_first");
        assertEquals(1, session.unreadCount("peer"));
        foreground(true);
        expect(2, "receiver", "mi_later");
        assertEquals(0, session.unreadCount("peer"));
        session.setConversationVisible("peer", false);
        events.persist(incoming("mi_closed", 3), valid::get).get(5, TimeUnit.SECONDS);
        expect(2, "receiver", "mi_later");
    }

    @Test public void noReadBeforeSqlCommitAndNoReadForCanceledPublication() throws Exception {
        foreground(true);
        session.setGroupConversationVisible("peer", true);
        io.execute(() -> {
            try { release.await(5, TimeUnit.SECONDS); }
            catch (InterruptedException interrupted) { Thread.currentThread().interrupt(); }
        });
        CompletableFuture<Boolean> saved = events.persist("owner", group("mi_sql", 4), valid::get);
        assertFalse(saved.isDone());
        route.groups().get(5, TimeUnit.SECONDS);
        assertTrue(reads.isEmpty());
        release.countDown();
        assertTrue(saved.get(5, TimeUnit.SECONDS));
        expect(1, "group_id", "mi_sql");
        assertFalse(events.persist("owner", group("mi_stale", 5), () -> false).get(5, TimeUnit.SECONDS));
        expect(1, "group_id", "mi_sql");
    }

    private void holdMailbox() throws Exception {
        CountDownLatch entered = new CountDownLatch(1);
        ExecutorService worker = ReflectionHelpers.getField(route, "worker");
        worker.execute(() -> {
            entered.countDown();
            try { release.await(5, TimeUnit.SECONDS); }
            catch (InterruptedException interrupted) { Thread.currentThread().interrupt(); }
        });
        assertTrue(entered.await(5, TimeUnit.SECONDS));
    }

    @Test public void queuedReadCannotOutliveWindowOrRoom() throws Exception {
        foreground(true);
        holdMailbox();
        session.setConversationVisible("peer", true);
        session.setConversationFocused(false);
        release.countDown();
        drain();
        assertTrue(reads.isEmpty());
        session.setConversationFocused(true);
        expect(1, "receiver", "mi_first");
        session.setGroupConversationVisible("peer", true);
        events.persist(incoming("mi_hidden", 5), valid::get).get(5, TimeUnit.SECONDS);
        expect(1, "receiver", "mi_first");
    }

    @Test public void retiredLoginDropsQueuedReadEvenForSameOwner() throws Exception {
        foreground(true);
        holdMailbox();
        session.setConversationVisible("peer", true);
        valid.set(false);
        release.countDown();
        ExecutorService worker = ReflectionHelpers.getField(route, "worker");
        worker.submit(() -> {}).get(5, TimeUnit.SECONDS);
        assertTrue(reads.isEmpty());
    }

    @Test public void tencentDoesNotReportEvenWithNativeHistory() throws Exception {
        TencentIMClient tencent = new TencentIMClient(ApplicationProvider.getApplicationContext(),
                (RemoteIMClient.Listener) events);
        try {
            ReflectionHelpers.setField(session, "chat", tencent);
            foreground(true);
            session.setConversationVisible("peer", true);
            session.setGroupConversationVisible("peer", true);
            drain();
            assertNull(tencent.rooms());
            assertTrue(reads.isEmpty());
            assertEquals(0, session.unreadCount("peer"));
        } finally { tencent.destroy(); }
    }

    @Test public void queuedReadCannotSurvivePauseOrReenterTheSameRoom() throws Exception {
        foreground(true);
        holdMailbox();
        session.setConversationVisible("peer", true);
        foreground(false);
        foreground(true);
        session.setConversationVisible("peer", false);
        session.setConversationVisible("peer", true);
        release.countDown();
        expect(1, "receiver", "mi_first");
    }

    @Test public void groupArrivalWhileBackgroundedWaitsForForeground() throws Exception {
        foreground(true);
        session.setGroupConversationVisible("peer", true);
        foreground(false);
        events.persist("owner", group("mi_resume", 3), valid::get).get(5, TimeUnit.SECONDS);
        drain();
        assertEquals(1, session.groupUnreadCount("peer"));
        assertTrue(reads.isEmpty());
        foreground(true);
        expect(1, "group_id", "mi_resume");
        assertEquals(0, session.groupUnreadCount("peer"));
    }
}

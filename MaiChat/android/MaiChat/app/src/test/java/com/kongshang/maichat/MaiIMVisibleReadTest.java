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
    private final List<JSONObject> queries = new CopyOnWriteArrayList<>();
    private final java.util.Queue<JSONObject> pages = new java.util.concurrent.ConcurrentLinkedQueue<>();
    private final CountDownLatch queryEntered = new CountDownLatch(1);
    private volatile boolean holdQuery;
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
                case "conversations":
                    queries.add(body);
                    queryEntered.countDown();
                    if (holdQuery && !release.await(8, TimeUnit.SECONDS)) throw new java.io.IOException();
                    return new StudioPhone.Reply(200, pages.remove());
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
            directory();
            finishRefresh();
            assertTrue(queries.isEmpty());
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

    private JSONObject entry(String room, String last, int count) throws Exception {
        return new JSONObject().put("room", room).put("last", new JSONObject().put("id", last)).put("unread", count);
    }

    private JSONObject page(JSONObject... rows) throws Exception {
        return new JSONObject().put("conversations", new JSONArray(java.util.Arrays.asList(rows))).put("more", false);
    }

    private void directory() {
        events.onDirectory(route, java.util.Collections.emptyMap(), java.util.Collections.emptyMap());
    }

    private void finishRefresh() throws Exception {
        ExecutorService observer = ReflectionHelpers.getField(route, "observer");
        observer.submit(() -> {}).get(5, TimeUnit.SECONDS);
        drain();
        assertTrue("remote counters must not send mark-read", reads.isEmpty());
    }

    @Test public void pagedReadCountsMatchOnlyTheExactRoomAndLastMessage() throws Exception {
        events.persist("owner", group("mi_group", 2), valid::get).get(5, TimeUnit.SECONDS);
        events.persist(incoming("mi_latest", 3), valid::get).get(5, TimeUnit.SECONDS);
        drain();
        assertEquals(2, session.unreadCount("peer"));
        pages.add(page(entry("direct:peer", "mi_latest", 1), entry("group:other", "mi_group", 0))
                .put("more", true).put("next_cursor", "mi_cursor"));
        pages.add(page(entry("group:peer", "mi_group", 0)));
        directory();
        finishRefresh();
        assertEquals(2, queries.size());
        assertTrue(queries.get(0).getInt("count") > 0 && queries.get(0).getInt("count") <= 100);
        assertFalse(queries.get(0).has("before"));
        assertEquals("mi_cursor", queries.get(1).getString("before"));
        assertEquals(1, session.unreadCount("peer"));
        assertEquals(0, session.groupUnreadCount("peer"));
        directory();
        finishRefresh();
        assertEquals("directory events are throttled", 2, queries.size());
    }

    @Test public void duplicateDeliveryMismatchAndLargerRemoteCountNeverClearOrIncrease() throws Exception {
        events.persist(incoming("mi_first", 1), valid::get).get(5, TimeUnit.SECONDS);
        events.persist("owner", group("mi_other", 2), valid::get).get(5, TimeUnit.SECONDS);
        drain();
        pages.add(page(entry("direct:peer", "mi_other", 0), entry("group:peer", "mi_other", 6)));
        directory();
        finishRefresh();
        assertEquals(1, queries.size());
        assertEquals(1, session.unreadCount("peer"));
        assertEquals(1, session.groupUnreadCount("peer"));
    }

    @Test public void lateReadDoesNotEraseNewArrivalOrBlockOrdinaryWorker() throws Exception {
        pages.add(page(entry("direct:peer", "mi_first", 0)));
        holdQuery = true;
        directory();
        assertTrue(queryEntered.await(3, TimeUnit.SECONDS));
        events.persist(incoming("mi_late", 2), valid::get).get(5, TimeUnit.SECONDS);
        drain();
        assertEquals(2, session.unreadCount("peer"));
        directory();
        release.countDown();
        finishRefresh();
        assertEquals(1, queries.size());
        assertEquals(2, session.unreadCount("peer"));
    }

    @Test public void oldOwnerCannotPublishACompletedReadSnapshot() throws Exception {
        pages.add(page(entry("direct:peer", "mi_first", 0)));
        directory();
        ExecutorService observer = ReflectionHelpers.getField(route, "observer");
        observer.submit(() -> {}).get(5, TimeUnit.SECONDS);
        assertEquals(1, queries.size());
        ReflectionHelpers.setField(session, "accountGeneration", session.accountGeneration() + 1);
        finishRefresh();
        assertEquals(1, session.unreadCount("peer"));
    }

    @Test public void disconnectDiscardsSnapshotAndReconnectCanFetchAgain() throws Exception {
        pages.add(page(entry("direct:peer", "mi_first", 0)));
        holdQuery = true;
        directory();
        assertTrue(queryEntered.await(3, TimeUnit.SECONDS));
        events.onChatConnection(route, false);
        release.countDown();
        finishRefresh();
        assertEquals(1, session.unreadCount("peer"));
        // Simulate the connection callback without any external account services.
        ReflectionHelpers.setField(session, "productionMode", false);
        pages.add(page(entry("direct:peer", "mi_first", 0)));
        events.onChatConnection(route, true);
        finishRefresh();
        assertEquals(2, queries.size());
        assertEquals(0, session.unreadCount("peer"));
        directory();
        finishRefresh();
        assertEquals(2, queries.size());
    }

    @Test public void noLocalUnreadSkipsNetworkEvenAfterCooldown() throws Exception {
        pages.add(page(entry("direct:peer", "mi_first", 0)));
        directory();
        finishRefresh();
        assertEquals(0, session.totalUnreadCount());
        org.robolectric.shadows.ShadowSystemClock.advanceBy(java.time.Duration.ofMinutes(1));
        directory();
        finishRefresh();
        assertEquals(1, queries.size());
    }

    @Test public void newerGroupHeadRejectsLateZeroEvenWhenUnreadCountDidNotChange() throws Exception {
        events.persist("owner", group("mi_seen", 2), valid::get).get(5, TimeUnit.SECONDS);
        drain();
        pages.add(page(entry("group:peer", "mi_seen", 0)));
        holdQuery = true;
        directory();
        assertTrue(queryEntered.await(3, TimeUnit.SECONDS));
        // The account's own newer message changes the head without creating unread.
        RemoteIMGroupMessage own = new RemoteIMGroupMessage(null, "mi_self", "peer", "owner", "copy", 3,
                RemoteIMGroupMessage.Status.SENT);
        events.persist("owner", own, valid::get).get(5, TimeUnit.SECONDS);
        drain();
        assertEquals("mi_self", session.latestGroupMessage("peer").remoteId());
        assertEquals(1, session.groupUnreadCount("peer"));
        release.countDown();
        finishRefresh();
        assertEquals(1, session.groupUnreadCount("peer"));
    }

    @Test public void repeatedMessageAndRepeatedSnapshotNeverRecreateClearedUnread() throws Exception {
        pages.add(page(entry("direct:peer", "mi_first", 0), entry("direct:peer", "mi_first", 5)));
        directory();
        finishRefresh();
        assertEquals(0, session.unreadCount("peer"));
        events.persist(incoming("mi_first", 1), valid::get).get(5, TimeUnit.SECONDS);
        events.persist("owner", group("mi_again", 3), valid::get).get(5, TimeUnit.SECONDS);
        drain();
        org.robolectric.shadows.ShadowSystemClock.advanceBy(java.time.Duration.ofSeconds(10));
        pages.add(page(entry("direct:peer", "mi_first", 1), entry("group:peer", "mi_again", 0)));
        directory();
        finishRefresh();
        assertEquals(2, queries.size());
        assertEquals(0, session.totalUnreadCount());
    }

    @Test public void malformedCountAndCyclicCursorDoNotClearUnreadOrSpin() throws Exception {
        pages.add(page(entry("direct:peer", "mi_first", 0).put("unread", "0")));
        directory();
        finishRefresh();
        assertEquals(1, session.unreadCount("peer"));
        org.robolectric.shadows.ShadowSystemClock.advanceBy(java.time.Duration.ofSeconds(10));
        JSONObject empty = page().put("more", true).put("next_cursor", "duplicate");
        pages.add(empty);
        pages.add(empty);
        directory();
        finishRefresh();
        assertEquals(3, queries.size());
        assertEquals(1, session.unreadCount("peer"));
    }
}

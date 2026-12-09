// Real application SQLite and controller/client/host routes; only the SDK boundary is owned.
// SDK history callbacks remain held so a local page cannot accidentally wait for a remote receipt.
package com.kongshang.maichat.tools;

import static org.junit.Assert.*;

import android.content.Context;
import android.content.ContextWrapper;
import android.database.DatabaseErrorHandler;
import android.database.sqlite.SQLiteDatabase;
import android.os.Handler;
import android.os.HandlerThread;
import android.os.Looper;
import androidx.test.core.app.ApplicationProvider;
import com.kongshang.maichat.AndroidChatHistoryStore;
import com.kongshang.maichat.LocalChatHistoryStore;
import com.kongshang.maichat.LocalSettingsStore;
import com.kongshang.maichat.RemoteIMGroup;
import com.kongshang.maichat.RemoteIMGroupMessage;
import com.kongshang.maichat.RemoteIMSessionController;
import com.kongshang.maichat.RemoteIMSettings;
import com.kongshang.maichat.TencentIMClient;
import com.tencent.imsdk.v2.V2TIMGroupInfo;
import com.tencent.imsdk.v2.V2TIMGroupManager;
import com.tencent.imsdk.v2.V2TIMGroupManagerImpl;
import com.tencent.imsdk.v2.V2TIMManager;
import com.tencent.imsdk.v2.V2TIMMessage;
import com.tencent.imsdk.v2.V2TIMMessageManager;
import com.tencent.imsdk.v2.V2TIMMessageManagerImpl;
import com.tencent.imsdk.v2.V2TIMValueCallback;
import java.io.File;
import java.lang.reflect.Constructor;
import java.lang.reflect.Field;
import java.util.Collections;
import java.util.List;
import java.util.Map;
import java.util.UUID;
import java.util.concurrent.ExecutorService;
import java.util.concurrent.Executors;
import java.util.concurrent.Future;
import java.util.concurrent.TimeUnit;
import java.util.concurrent.atomic.AtomicInteger;
import java.util.function.BooleanSupplier;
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
import org.robolectric.annotation.Implementation;
import org.robolectric.annotation.Implements;
import org.robolectric.shadow.api.Shadow;

@RunWith(RobolectricTestRunner.class)
@Config(sdk = 34, shadows = {LocalOnlyGroupHistoryTest.OwnedManagers.class,
    LocalOnlyGroupHistoryTest.HeldMessages.class, LocalOnlyGroupHistoryTest.OwnedGroups.class})
public final class LocalOnlyGroupHistoryTest {
    private static final String OWNER = "owned-local-history-owner", GROUP = "owned-local-history-group";
    @Rule public final TemporaryFolder files = new TemporaryFolder();
    private Context context;
    private String databaseName;
    private Context databaseContext;
    private AndroidChatHistoryStore history;
    private RemoteIMSessionController session;
    private TencentIMClient client;
    private final ExecutorService hostWorker = Executors.newSingleThreadExecutor();

    /** Map only this owned database onto a short on-disk path, preserving WAL flags. */
    private final class OwnedDatabaseContext extends ContextWrapper {
        private final File directory;
        OwnedDatabaseContext(Context base, File directory) { super(base); this.directory = directory; }
        @Override public Context getApplicationContext() { return this; }
        @Override public File getDatabasePath(String name) {
            assertEquals("This context maps only its owned database", databaseName, name);
            return new File(directory, name);
        }
        @Override public SQLiteDatabase openOrCreateDatabase(String name, int mode, SQLiteDatabase.CursorFactory factory) {
            return openOrCreateDatabase(name, mode, factory, null);
        }
        @Override public SQLiteDatabase openOrCreateDatabase(String name, int mode, SQLiteDatabase.CursorFactory factory,
                DatabaseErrorHandler errorHandler) {
            int flags = SQLiteDatabase.CREATE_IF_NECESSARY;
            if ((mode & Context.MODE_ENABLE_WRITE_AHEAD_LOGGING) != 0) flags |= SQLiteDatabase.ENABLE_WRITE_AHEAD_LOGGING;
            if ((mode & Context.MODE_NO_LOCALIZED_COLLATORS) != 0) flags |= SQLiteDatabase.NO_LOCALIZED_COLLATORS;
            return SQLiteDatabase.openDatabase(getDatabasePath(name).getAbsolutePath(), factory, flags, errorHandler);
        }
        @Override public boolean deleteDatabase(String name) { return SQLiteDatabase.deleteDatabase(getDatabasePath(name)); }
    }

    @Implements(value = V2TIMManager.class, isInAndroidSdk = false)
    public static final class OwnedManagers {
        @Implementation protected static V2TIMMessageManager getMessageManager() {
            return Shadow.newInstanceOf(V2TIMMessageManagerImpl.class);
        }
        @Implementation protected static V2TIMGroupManager getGroupManager() {
            return Shadow.newInstanceOf(V2TIMGroupManagerImpl.class);
        }
    }

    @Implements(value = V2TIMMessageManagerImpl.class, isInAndroidSdk = false)
    public static final class HeldMessages {
        static final AtomicInteger groupReads = new AtomicInteger(), c2cReads = new AtomicInteger(), cursorReads = new AtomicInteger();
        @Implementation protected void __constructor__() { }
        @Implementation protected void getGroupHistoryMessageList(String group, int count, V2TIMMessage cursor,
                V2TIMValueCallback<List<V2TIMMessage>> completion) {
            assertEquals(GROUP, group); groupReads.incrementAndGet();
            // Deliberately no success/error: the application must finish from its own SQLite receipt.
        }
        @Implementation protected void getC2CHistoryMessageList(String peer, int count, V2TIMMessage cursor,
                V2TIMValueCallback<List<V2TIMMessage>> completion) { c2cReads.incrementAndGet(); }
        @Implementation protected void findMessages(List<String> ids,
                V2TIMValueCallback<List<V2TIMMessage>> completion) { cursorReads.incrementAndGet(); }
    }

    @Implements(value = V2TIMGroupManagerImpl.class, isInAndroidSdk = false)
    public static final class OwnedGroups {
        static final AtomicInteger directoryReads = new AtomicInteger();
        @Implementation protected void __constructor__() { }
        @Implementation protected void getJoinedGroupList(V2TIMValueCallback<List<V2TIMGroupInfo>> completion) {
            directoryReads.incrementAndGet();
            V2TIMGroupInfo group = new V2TIMGroupInfo();
            group.setGroupID(GROUP); group.setGroupName("Owned refreshed group"); group.setGroupType("Work");
            completion.onSuccess(Collections.singletonList(group));
        }
    }

    @Before public void setup() throws Exception {
        context = ApplicationProvider.getApplicationContext();
        File root = files.newFolder("owned-local-history");
        LocalSettingsStore settings = new LocalSettingsStore(new File(root, "settings"));
        settings.save(new RemoteIMSettings(OWNER));
        session = new RemoteIMSessionController(settings, new LocalChatHistoryStore(new File(root, "legacy")));
        session.addContact("owned-peer");
        databaseName = "owned-local-only-" + UUID.randomUUID() + ".db";
        File frameworkPath = context.getDatabasePath(databaseName);
        databaseContext = new OwnedDatabaseContext(context, files.newFolder("db"));
        File ownedPath = databaseContext.getDatabasePath(databaseName);
        System.out.println("Owned history framework DB path=" + frameworkPath.getAbsolutePath()
            + " length=" + frameworkPath.getAbsolutePath().length());
        System.out.println("Owned history mapped DB path=" + ownedPath.getAbsolutePath()
            + " length=" + ownedPath.getAbsolutePath().length() + " walLength=" + (ownedPath.getAbsolutePath().length() + 4));
        assertTrue("The owned WAL sidecar must fit the legacy Windows SQLite path boundary",
            ownedPath.getAbsolutePath().length() + 4 < 260);
        // Keep the production constructor package-private; this host-package fixture
        // opens only its uniquely named owned SQLite database through reflection.
        Constructor<AndroidChatHistoryStore> databaseConstructor = AndroidChatHistoryStore.class
            .getDeclaredConstructor(Context.class, String.class);
        databaseConstructor.setAccessible(true);
        history = databaseConstructor.newInstance(databaseContext, databaseName);
        // All rows share a timestamp: the production reader must use its (time,id) keyset.
        for (int index = 0; index < 120; index++) history.upsertGroupMessage(OWNER,
            new RemoteIMGroupMessage(rowId(index), "owned-sdk-" + index, GROUP, "owned-peer",
                "Owned local group row " + index, 1_000, RemoteIMGroupMessage.Status.RECEIVED));
        history.upsertGroupMessage("owned-other-account", new RemoteIMGroupMessage("foreign-row", "foreign-sdk",
            GROUP, "foreign-peer", "Foreign owned fixture row", 9_999, RemoteIMGroupMessage.Status.RECEIVED));
        set(session, "historyStore", history); set(session, "productionMode", true);
        set(session, "mainHandler", new Handler(Looper.getMainLooper()));
        client = new TencentIMClient(context, null);
        set(client, "currentUserId", OWNER); set(client, "loginAcknowledged", true);
        set(session, "client", client);
        set(session, "connectionState", TencentIMClient.ConnectionState.CONNECTED);
        groups().put(GROUP, new RemoteIMGroup(GROUP, "Owned local group", 2));
        HeldMessages.groupReads.set(0); HeldMessages.c2cReads.set(0); HeldMessages.cursorReads.set(0);
        OwnedGroups.directoryReads.set(0);
        assertTrue("The real online branch must be reachable", session.groupTransportReady());
        assertTrue("A page must come from SQLite, never seeded page memory", session.groupMessages(GROUP).isEmpty());
    }

    @After public void cleanup() throws Exception {
        hostWorker.shutdownNow();
        if (session != null) {
            set(session, "destroyed", true);
            Handler main = (Handler) field(session, "mainHandler");
            if (main != null) main.removeCallbacksAndMessages(null);
            for (String executor : new String[]{"ioExecutor", "messageHistoryExecutor"}) {
                ExecutorService io = (ExecutorService) field(session, executor);
                io.shutdownNow(); assertTrue(io.awaitTermination(5, TimeUnit.SECONDS));
            }
        }
        if (client != null) {
            // No SDK login/initialization happened, so stop only this fixture's SDK queue.
            set(client, "closed", true);
            ((Handler) field(client, "sdkHandler")).removeCallbacksAndMessages(null);
            HandlerThread thread = (HandlerThread) field(client, "sdkThread");
            thread.quitSafely(); thread.join(3_000);
        }
        if (history != null) history.close();
        if (databaseContext != null && databaseContext.getDatabasePath(databaseName).exists())
            assertTrue(databaseContext.deleteDatabase(databaseName));
    }

    @Test public void onlineFirstEntryCompletesItsWaiterFromSqlWhileSdkHistoryIsHeld() throws Exception {
        AtomicInteger completions = new AtomicInteger();
        session.setGroupConversationVisible(GROUP, true);
        session.loadGroupMessages(GROUP, true, error -> { assertNull(error); completions.incrementAndGet(); });
        await("The local first page arrives", () -> session.groupMessages(GROUP).size() == 20);
        assertWindow(100, 119);
        assertFalse("Local first entry must release loading without an SDK receipt", session.isLoadingGroupMessages(GROUP));
        assertEquals("The local receipt must finish the host/UI waiter exactly once", 1, completions.get());
        assertTrue(session.hasEarlierGroupMessages(GROUP));
        assertNoHistoryRequests();
    }

    @Test public void onlineReentryCompletesFromSqlWithoutStartingSdkHistory() throws Exception {
        openOffline();
        session.setGroupConversationVisible(GROUP, false);
        set(session, "connectionState", TencentIMClient.ConnectionState.CONNECTED);
        session.setGroupConversationVisible(GROUP, true);
        AtomicInteger completions = new AtomicInteger();
        session.loadGroupMessages(GROUP, true, error -> { assertNull(error); completions.incrementAndGet(); });
        drainIoAndSdk();
        assertFalse("Re-entry must finish from the current local page", session.isLoadingGroupMessages(GROUP));
        assertEquals(1, completions.get()); assertWindow(100, 119); assertNoHistoryRequests();
    }

    @Test public void onlineEarlierPageUsesTheLocalEqualTimestampKeysetToExhaustion() throws Exception {
        openOffline();
        set(session, "connectionState", TencentIMClient.ConnectionState.CONNECTED);
        for (int expected = 40; expected <= 120; expected += 20) {
            session.loadGroupMessages(GROUP, false);
            drainIoAndSdk();
            assertEquals("An online earlier demand must read the next SQLite keyset", expected, session.groupMessages(GROUP).size());
            assertWindow(120 - expected, 119);
        }
        session.loadGroupMessages(GROUP, false); drainIoAndSdk();
        assertFalse("Only local exhaustion determines has-earlier", session.hasEarlierGroupMessages(GROUP));
        assertFalse(session.isLoadingGroupMessages(GROUP)); assertNoHistoryRequests();
    }

    @Test public void hostGroupHistoryCompletesWithSqlRowsWhileSdkHistoryIsHeld() throws Exception {
        Future<Object> request = hostWorker.submit(() -> new MaiChatIMTools(null, session).execute(
            "maichat_get_group_messages", new JSONObject().put("group_id", GROUP).put("limit", 20)));
        await("The actual host tool must complete from local history while SDK callbacks remain held", request::isDone);
        JSONObject result = (JSONObject) request.get(1, TimeUnit.SECONDS);
        assertEquals(20, result.getInt("count"));
        assertEquals(rowId(100), result.getJSONArray("messages").getJSONObject(0).getString("id"));
        assertTrue(result.getBoolean("has_earlier")); assertNoHistoryRequests();
    }

    @Test public void joinedGroupRefreshKeepsDirectoryMetadataWithoutPullingMessageHistory() throws Exception {
        session.refreshJoinedGroups();
        await("The real directory callback updates the group", () -> "Owned refreshed group".equals(session.group(GROUP).name()));
        drainIoAndSdk();
        assertEquals("Group membership metadata still refreshes", 1, OwnedGroups.directoryReads.get());
        assertNoHistoryRequests();
    }

    private void openOffline() throws Exception {
        set(session, "connectionState", TencentIMClient.ConnectionState.DISCONNECTED);
        session.setGroupConversationVisible(GROUP, true); session.loadGroupMessages(GROUP, true);
        await("The ordinary offline route reads real SQLite", () -> session.groupMessages(GROUP).size() == 20
            && !session.isLoadingGroupMessages(GROUP));
        assertWindow(100, 119); assertNoHistoryRequests();
    }

    private void assertWindow(int first, int last) {
        List<RemoteIMGroupMessage> rows = session.groupMessages(GROUP);
        assertEquals(last - first + 1, rows.size());
        for (int index = first; index <= last; index++) assertEquals(rowId(index), rows.get(index - first).id());
    }

    private void assertNoHistoryRequests() throws Exception {
        drainSdk();
        assertEquals("Normal group history must not reach the SDK", 0, HeldMessages.groupReads.get());
        assertEquals("No C2C SDK history fallback is allowed", 0, HeldMessages.c2cReads.get());
        assertEquals("No remote pagination cursor lookup is allowed", 0, HeldMessages.cursorReads.get());
    }

    private void drainIoAndSdk() throws Exception {
        ((ExecutorService) field(session, "ioExecutor")).submit(() -> { }).get(3, TimeUnit.SECONDS);
        drainSdk(); Shadows.shadowOf(Looper.getMainLooper()).idle();
    }

    private void drainSdk() throws Exception {
        HandlerThread thread = (HandlerThread) field(client, "sdkThread");
        Shadows.shadowOf(thread.getLooper()).idle();
    }

    private void await(String reason, BooleanSupplier ready) throws Exception {
        long deadline = System.nanoTime() + TimeUnit.SECONDS.toNanos(3);
        do {
            drainSdk(); Shadows.shadowOf(Looper.getMainLooper()).idle();
            if (ready.getAsBoolean()) return;
            Thread.sleep(5);
        } while (System.nanoTime() < deadline);
        assertTrue(reason, ready.getAsBoolean());
    }

    @SuppressWarnings("unchecked") private Map<String, RemoteIMGroup> groups() throws Exception {
        return (Map<String, RemoteIMGroup>) field(session, "groupsById");
    }
    private static String rowId(int index) { return String.format(java.util.Locale.ROOT, "owned-row-%04d", index); }
    private static Object field(Object owner, String name) throws Exception {
        Field member = owner.getClass().getDeclaredField(name); member.setAccessible(true); return member.get(owner);
    }
    private static void set(Object owner, String name, Object value) throws Exception {
        Field member = owner.getClass().getDeclaredField(name); member.setAccessible(true); member.set(owner, value);
    }
}

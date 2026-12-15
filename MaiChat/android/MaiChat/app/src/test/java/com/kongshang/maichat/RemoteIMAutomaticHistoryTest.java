// Owned paging requests only; the controller never starts auth, an SDK session or a real database.
package com.kongshang.maichat;

import static org.junit.Assert.*;

import android.content.Context;
import android.os.Handler;
import android.os.Looper;
import androidx.test.core.app.ApplicationProvider;
import java.io.File;
import java.util.ArrayList;
import java.util.Collections;
import java.util.List;
import java.util.Map;
import java.util.concurrent.AbstractExecutorService;
import java.util.concurrent.TimeUnit;
import java.util.concurrent.atomic.AtomicReference;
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
import org.robolectric.util.ReflectionHelpers;

@RunWith(RobolectricTestRunner.class)
@Config(sdk = 34, shadows = {RemoteIMAutomaticHistoryTest.OwnedHistory.class,
    RemoteIMAutomaticHistoryTest.OwnedClient.class})
public final class RemoteIMAutomaticHistoryTest {
    @Rule public final TemporaryFolder files = new TemporaryFolder();
    private RemoteIMSessionController session;
    private ControlledExecutor io;

    @Implements(value = AndroidChatHistoryStore.class, isInAndroidSdk = false)
    public static final class OwnedHistory {
        static int reads;
        static int groupReads;
        static boolean readOnMain;
        static boolean failGroupRead;
        @Implementation protected AndroidChatHistoryStore.Page loadConversationPage(
                String owner, String peer, Long beforeTime, String beforeId, int limit) {
            reads++;
            readOnMain |= Looper.myLooper() == Looper.getMainLooper();
            assertEquals("Every automatic request remains a bounded conversation page", 20, limit);
            RemoteIMMessage message = new RemoteIMMessage("owned-old-row", "owned-sdk-row", peer, owner,
                "Owned earlier text", RemoteIMMessage.Direction.INCOMING, RemoteIMMessage.Status.RECEIVED,
                10, null, null, null, null, RemoteIMOrigin.HUMAN);
            return new AndroidChatHistoryStore.Page(Collections.singletonList(message), false);
        }
        @Implementation protected List<RemoteIMGroupMessage> loadGroupPage(String owner, String group,
                Long beforeTime, String beforeId, int limit) {
            groupReads++;
            assertNotEquals("Group SQL must also stay off the main Looper", Looper.getMainLooper(), Looper.myLooper());
            assertEquals(20, limit);
            if (failGroupRead) throw new IllegalStateException("Owned group read failed");
            return Collections.singletonList(new RemoteIMGroupMessage("owned-group-old", "owned-group-sdk",
                group, "owned-group-peer", "Owned earlier group row", 10, RemoteIMGroupMessage.Status.RECEIVED));
        }
    }

    @Implements(value = TencentIMClient.class, isInAndroidSdk = false)
    public static final class OwnedClient {
        @Implementation protected void __constructor__(Context context, TencentIMClient.Listener listener,
                MaiChatAttachmentDownload.Transport downloads, TencentIMClient.SelfProfileSdk profiles,
                TencentIMClient.ActivitySdk messages) { }
        @Implementation protected void clearHistory(String peer, TencentIMClient.OperationCompletion completion) {
            completion.onSuccess();
        }
    }

    @Before public void setup() throws Exception {
        File root = files.newFolder("owned-history");
        LocalSettingsStore settings = new LocalSettingsStore(new File(root, "settings"));
        settings.save(new RemoteIMSettings("owned-history-owner"));
        session = new RemoteIMSessionController(settings, new LocalChatHistoryStore(new File(root, "legacy")));
        Context context = ApplicationProvider.getApplicationContext();
        // Reuse the real production paging method without running the production
        // constructor's account restoration, auth or SDK initialization.
        ReflectionHelpers.setField(session, "productionMode", true);
        ReflectionHelpers.setField(session, "historyStore", new AndroidChatHistoryStore(context, "unused-owned-history.db"));
        ReflectionHelpers.setField(session, "mainHandler", new Handler(Looper.getMainLooper()));
        io = new ControlledExecutor();
        ReflectionHelpers.setField(session, "ioExecutor", io);
        session.chatState().selectPeer("owned-peer");
        session.setConversationVisible("owned-peer", true);
        OwnedHistory.reads = 0;
        OwnedHistory.groupReads = 0;
        OwnedHistory.readOnMain = false;
        OwnedHistory.failGroupRead = false;
    }

    @After public void cleanup() {
        if (session != null) ReflectionHelpers.setField(session, "destroyed", true);
        if (io != null) io.shutdownNow();
    }

    @Test public void repeatedInitialDemandSharesOneOutstandingPage() {
        session.loadInitialMessages("owned-peer");
        session.loadInitialMessages("owned-peer");
        assertEquals("Layout/near-top callbacks must not queue duplicate reads for one conversation", 1, io.queued());
        assertTrue(session.isLoadingMessages("owned-peer"));
        assertEquals("Demand must return without reading the database on the UI thread", 0, OwnedHistory.reads);
    }

    @Test public void leavingTheConversationRevokesItsQueuedPage() throws Exception {
        session.loadInitialMessages("owned-peer");
        session.setConversationVisible("owned-peer", false);
        session.selectContact("owned-other-peer");
        session.setConversationVisible("owned-other-peer", true);
        io.runOneOffMain();
        Shadows.shadowOf(Looper.getMainLooper()).idle();
        assertTrue("A completion from the previous conversation must not repopulate its page",
            session.chatState().messagesWith("owned-peer").isEmpty());
        assertFalse("Leaving must release the previous conversation's single-flight state",
            session.isLoadingMessages("owned-peer"));
        assertEquals("owned-other-peer", session.chatState().selectedPeerId());
    }

    @Test public void currentPageReadsOffMainAndPublishesOnlyAfterTheMainCompletion() throws Exception {
        session.loadInitialMessages("owned-peer");
        assertEquals(0, OwnedHistory.reads);
        assertTrue(session.chatState().messagesWith("owned-peer").isEmpty());
        io.runOneOffMain();
        assertFalse("History SQL must stay off the main Looper", OwnedHistory.readOnMain);
        assertTrue("Worker results must wait for main-thread identity validation",
            session.chatState().messagesWith("owned-peer").isEmpty());
        Shadows.shadowOf(Looper.getMainLooper()).idle();
        assertEquals(1, session.chatState().messagesWith("owned-peer").size());
        assertFalse(session.isLoadingMessages("owned-peer"));
    }

    @Test public void acceptedClearRevokesAReadBeforeItCanPublishOrOpenTheDatabase() throws Exception {
        ReflectionHelpers.setField(session, "client", new TencentIMClient(
            ApplicationProvider.getApplicationContext(), null, null, null, null));
        session.loadInitialMessages("owned-peer");
        session.clearHistory("owned-peer");
        io.runOneOffMain();
        Shadows.shadowOf(Looper.getMainLooper()).idle();
        assertEquals("The canceled queued read must not open SQL after clear was accepted", 0, OwnedHistory.reads);
        assertTrue(session.chatState().messagesWith("owned-peer").isEmpty());
        assertFalse(session.isLoadingMessages("owned-peer"));
        assertFalse(session.hasEarlierMessages("owned-peer"));
        // The separate deletion task remains on IO; this fixture observes only
        // page revocation and discards that owned cleanup task in @After.
    }

    @Test public void aCompletedReadCannotPublishAcrossAnAccountGenerationBoundary() throws Exception {
        session.loadInitialMessages("owned-peer");
        io.runOneOffMain();
        assertEquals(1, OwnedHistory.reads);
        // Account restoration/SDK auth is outside this owned fixture. Change
        // the same generation fence before delivering the queued main callback.
        ReflectionHelpers.setField(session, "accountGeneration", session.accountGeneration() + 1);
        ReflectionHelpers.setField(session, "chatState", new ChatState("owned-new-account"));
        Shadows.shadowOf(Looper.getMainLooper()).idle();
        assertTrue("Old owner rows must not reach the new account's in-memory state", session.chatState().messages().isEmpty());
        assertNull(session.oldestLoadedMessageId("owned-peer"));
        assertFalse(session.hasEarlierMessages("owned-peer"));
    }

    @Test public void leavingAGroupRevokesItsOutstandingCachedRead() throws Exception {
        Map<String, RemoteIMGroup> groups = ReflectionHelpers.getField(session, "groupsById");
        groups.put("owned-group", new RemoteIMGroup("owned-group", "Owned group", 2));
        session.setGroupConversationVisible("owned-group", true);
        session.loadGroupMessages("owned-group", true);
        session.setGroupConversationVisible("owned-group", false);
        io.runOneOffMain();
        Shadows.shadowOf(Looper.getMainLooper()).idle();
        assertEquals(0, OwnedHistory.groupReads);
        assertTrue(session.groupMessages("owned-group").isEmpty());
        assertFalse(session.isLoadingGroupMessages("owned-group"));
    }

    @Test public void aFailedGroupReadReleasesTheGateForASeparateLaterAttempt() throws Exception {
        Map<String, RemoteIMGroup> groups = ReflectionHelpers.getField(session, "groupsById");
        groups.put("owned-group", new RemoteIMGroup("owned-group", "Owned group", 2));
        session.setGroupConversationVisible("owned-group", true);
        OwnedHistory.failGroupRead = true;
        session.loadGroupMessages("owned-group", true);
        io.runOneOffMain();
        Shadows.shadowOf(Looper.getMainLooper()).idle();
        assertFalse("A failed background read cannot leave automatic paging permanently busy",
            session.isLoadingGroupMessages("owned-group"));
        OwnedHistory.failGroupRead = false;
        session.loadGroupMessages("owned-group", true);
        assertEquals(1, io.queued());
        io.runOneOffMain();
        Shadows.shadowOf(Looper.getMainLooper()).idle();
        assertEquals(1, session.groupMessages("owned-group").size());
        assertFalse(session.isLoadingGroupMessages("owned-group"));
    }

    private static final class ControlledExecutor extends AbstractExecutorService {
        private final List<Runnable> pending = new ArrayList<>();
        private boolean closed;
        @Override public void execute(Runnable task) { assertFalse(closed); pending.add(task); }
        int queued() { return pending.size(); }
        void runOneOffMain() throws Exception {
            assertFalse("A production request must queue background work", pending.isEmpty());
            Runnable task = pending.remove(0);
            AtomicReference<Throwable> failure = new AtomicReference<>();
            Thread worker = new Thread(() -> {
                try { task.run(); } catch (Throwable error) { failure.set(error); }
            }, "Owned-AutomaticHistory-Test");
            worker.start();
            worker.join(3_000);
            assertFalse("The owned page must not block its worker", worker.isAlive());
            if (failure.get() != null) throw new AssertionError("Owned paging worker failed", failure.get());
        }
        @Override public void shutdown() { closed = true; }
        @Override public List<Runnable> shutdownNow() {
            closed = true; List<Runnable> discarded = new ArrayList<>(pending); pending.clear(); return discarded;
        }
        @Override public boolean isShutdown() { return closed; }
        @Override public boolean isTerminated() { return closed && pending.isEmpty(); }
        @Override public boolean awaitTermination(long timeout, TimeUnit unit) { return isTerminated(); }
    }
}

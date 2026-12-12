package com.kongshang.maichat;

import static org.junit.Assert.*;
import android.content.Context;
import androidx.test.core.app.ApplicationProvider;
import java.io.File;
import java.nio.charset.StandardCharsets;
import java.nio.file.Files;
import java.util.concurrent.*;
import java.util.concurrent.atomic.*;
import org.json.JSONObject;
import org.junit.*;
import org.junit.runner.RunWith;
import org.robolectric.RobolectricTestRunner;
import org.robolectric.annotation.*;
import org.robolectric.util.ReflectionHelpers;

@RunWith(RobolectricTestRunner.class)
@Config(sdk = 34, shadows = MaiAndroidAccountToolsTest.OwnedAuth.class)
public final class MaiAndroidAccountToolsTest {
    private final ExecutorService worker = Executors.newSingleThreadExecutor();
    private final AtomicBoolean ticket = new AtomicBoolean(true);
    private final AtomicReference<Runnable> queued = new AtomicReference<>();
    private final CountDownLatch dispatched = new CountDownLatch(1);
    private RemoteIMSessionController session;
    private MaiAndroidAccountTools tools;
    private File root;
    private static byte[] bytes(String value) { return value.getBytes(StandardCharsets.UTF_8); }
    @Before public void setUp() throws Exception {
        Context context = ApplicationProvider.getApplicationContext();
        root = Files.createTempDirectory(context.getCacheDir().toPath(), "owned-account-tools").toFile();
        session = new RemoteIMSessionController(new LocalSettingsStore(new File(root, "settings")),
            new LocalChatHistoryStore(new File(root, "history")));
        session.login("owned-im"); session.addContact("owned-peer");
        MaiChatAuthClient auth = new MaiChatAuthClient(context);
        ReflectionHelpers.setField(auth, "accountSessionGeneration", 7L);
        tools = new MaiAndroidAccountTools(context, auth, session, id -> ticket.get(),
            action -> { queued.set(action); dispatched.countDown(); });
        tools.allowWorkspace(root);
    }
    @After public void tearDown() throws Exception {
        tools.revoke(); worker.shutdownNow(); worker.awaitTermination(3, TimeUnit.SECONDS);
        for (String field : new String[]{"ioExecutor", "messageHistoryExecutor"}) {
            ExecutorService io = ReflectionHelpers.getField(session, field); if (io != null) io.shutdownNow();
        }
        try (java.util.stream.Stream<java.nio.file.Path> files = Files.walk(root.toPath())) {
            for (java.nio.file.Path path : (Iterable<java.nio.file.Path>) files.sorted(java.util.Comparator.reverseOrder())::iterator)
                Files.deleteIfExists(path);
        }
    }
    private Future<JSONObject> send() {
        return worker.submit(() -> new JSONObject(new String(tools.call(bytes("maichat_send_text"),
            bytes(new JSONObject().put("peer_id", "owned-peer").put("text", "owned-message").toString()),
            bytes(new JSONObject().put("id", "owned-original-ticket").put("sessionId", "owned-session")
                .put("turnId", "owned-turn")
                .put("workspace", root.getCanonicalPath()).toString())), StandardCharsets.UTF_8)));
    }
    @Test public void originalLiveTicketCanUseTheOrdinarySenderWithoutAnAgent() throws Exception {
        Future<JSONObject> result = send(); assertTrue(dispatched.await(2, TimeUnit.SECONDS));
        queued.get().run(); assertTrue(result.get(3, TimeUnit.SECONDS).getBoolean("ok"));
        assertEquals(1, session.chatState().messagesWith("owned-peer").size());
        assertNull(AIAssistantController.initializedAccountToolOwner());
    }
    @Test public void stoppedOriginalCallCannotSendFromAnAlreadyQueuedUiCallback() throws Exception {
        Future<JSONObject> result = send(); assertTrue(dispatched.await(2, TimeUnit.SECONDS));
        ticket.set(false); queued.get().run();
        assertFalse(result.get(3, TimeUnit.SECONDS).getBoolean("ok"));
        assertTrue(session.chatState().messagesWith("owned-peer").isEmpty());
    }
    @Test public void accountRevocationCannotSendFromAnAlreadyQueuedUiCallback() throws Exception {
        Future<JSONObject> result = send(); assertTrue(dispatched.await(2, TimeUnit.SECONDS));
        tools.revoke(); queued.get().run();
        assertFalse(result.get(3, TimeUnit.SECONDS).getBoolean("ok"));
        assertTrue(session.chatState().messagesWith("owned-peer").isEmpty());
    }
    @Test public void uiStopFencesTheOriginalTurnBeforeNativeInterruptIsProcessed() throws Exception {
        Future<JSONObject> result = send(); assertTrue(dispatched.await(2, TimeUnit.SECONDS));
        tools.cancelTurn("owned-session", "owned-turn"); queued.get().run();
        assertFalse(result.get(3, TimeUnit.SECONDS).getBoolean("ok"));
        assertTrue(session.chatState().messagesWith("owned-peer").isEmpty());
    }
    @Test public void onlyTheApprovedFourteenToolsAreAvailable() {
        assertEquals(14, MaiAndroidAccountTools.approvedTools().size());
        assertFalse(MaiAndroidAccountTools.approvedTools().contains("maichat_set_avatar"));
        assertFalse(MaiAndroidAccountTools.approvedTools().contains("maichat_cloud_drive_delete_media"));
    }
    @Test public void conversationListReadsTheBoundSessionWithoutAnActivity() throws Exception {
        RemoteIMMessage original = session.sendTextMessageTo("owned-peer", "owned latest message", null);
        Future<JSONObject> result = worker.submit(() -> new JSONObject(new String(tools.call(
            bytes("maichat_list_conversations"), bytes("{}"),
            bytes(new JSONObject().put("id", "owned-original-ticket").put("sessionId", "owned-session")
                .put("workspace", root.getCanonicalPath()).toString())), StandardCharsets.UTF_8)));
        assertTrue(dispatched.await(2, TimeUnit.SECONDS)); queued.get().run();
        JSONObject reply = result.get(3, TimeUnit.SECONDS); assertTrue(reply.toString(), reply.getBoolean("ok"));
        assertEquals(1, reply.getJSONObject("output").getJSONArray("conversations").length());
        assertEquals(original.id(), reply.getJSONObject("output").getJSONArray("conversations")
            .getJSONObject(0).getJSONObject("latest").getString("id"));
    }
    @Test public void preparedMediaMustRecheckTheOriginalTicketOnTheUiBeforeSending() throws Exception {
        Files.write(new File(root, "owned.txt").toPath(), new byte[]{1, 2, 3});
        Future<JSONObject> result = worker.submit(() -> new JSONObject(new String(tools.call(
            bytes("maichat_send_media"), bytes(new JSONObject().put("peer_id", "owned-peer")
                .put("type", "file").put("file_path", "owned.txt").toString()),
            bytes(new JSONObject().put("id", "owned-original-ticket").put("sessionId", "owned-session")
                .put("workspace", root.getCanonicalPath()).toString())), StandardCharsets.UTF_8)));
        assertTrue("Media must not mutate ChatState from its file-copy worker", dispatched.await(2, TimeUnit.SECONDS));
        assertTrue(session.chatState().messagesWith("owned-peer").isEmpty());
        ticket.set(false); queued.get().run();
        assertFalse(result.get(3, TimeUnit.SECONDS).getBoolean("ok"));
        assertTrue(session.chatState().messagesWith("owned-peer").isEmpty());
    }
    @Implements(value = MaiChatAuthClient.class, isInAndroidSdk = false)
    public static final class OwnedAuth {
        @Implementation protected String accountId() { return "owned-account"; }
    }
}

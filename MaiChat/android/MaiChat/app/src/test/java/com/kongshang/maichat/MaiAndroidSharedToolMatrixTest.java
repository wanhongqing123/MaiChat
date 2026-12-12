// The fourteen approved names enter the real ordinary account dispatcher and
// real IM/cloud Java executors. Only auth, private media-root I/O, native library
// loading and cloud JNI boundaries are owned fixtures. No Core, MaiAgent,
// Tencent connection, model request, real account or external service is used.
// Cloud JNI classification/HTTP/multipart/checkpoints remain outside this JVM
// test's acceptance: it verifies Java request ownership and task settlement.
package com.kongshang.maichat;

import static org.junit.Assert.*;

import android.content.Context;
import android.os.Handler;
import android.os.Looper;
import androidx.test.core.app.ApplicationProvider;
import java.io.File;
import java.lang.reflect.Constructor;
import java.lang.reflect.Field;
import java.nio.charset.StandardCharsets;
import java.nio.file.Files;
import java.nio.file.Path;
import java.util.ArrayList;
import java.util.Arrays;
import java.util.Collections;
import java.util.Comparator;
import java.util.List;
import java.util.Map;
import java.util.Set;
import java.util.UUID;
import java.util.concurrent.ConcurrentHashMap;
import java.util.concurrent.CountDownLatch;
import java.util.concurrent.ExecutorService;
import java.util.concurrent.Executors;
import java.util.concurrent.Future;
import java.util.concurrent.TimeUnit;
import java.util.concurrent.atomic.AtomicInteger;
import java.util.concurrent.atomic.AtomicLong;
import java.util.concurrent.atomic.AtomicReference;
import java.util.stream.Stream;
import org.json.JSONArray;
import org.json.JSONObject;
import org.junit.After;
import org.junit.Before;
import org.junit.Test;
import org.junit.runner.RunWith;
import org.robolectric.RobolectricTestRunner;
import org.robolectric.Shadows;
import org.robolectric.annotation.Config;
import org.robolectric.annotation.Implementation;
import org.robolectric.annotation.Implements;
import org.robolectric.util.ReflectionHelpers;

@RunWith(RobolectricTestRunner.class)
@Config(sdk = 34, shadows = {MaiAndroidSharedToolMatrixTest.OwnedAuth.class,
    MaiAndroidSharedToolMatrixTest.OwnedMediaRoot.class,
    MaiAndroidSharedToolMatrixTest.OwnedNativeLibrary.class,
    MaiAndroidSharedToolMatrixTest.OwnedCloudNative.class})
public final class MaiAndroidSharedToolMatrixTest {
    private static final String ACCOUNT = "owned-matrix-account", OWNER = "owned-matrix-im";
    private static final String PEER = "owned-matrix-peer", OTHER = "owned-matrix-other";
    private static final String THREAD = "owned-matrix-session", TURN = "owned-matrix-turn";
    private static final String MEDIA = "415102b6-fab2-4e90-b759-bb8fbe3bf551";
    private static final byte[] CONTENT = "Owned matrix bytes\n".getBytes(StandardCharsets.UTF_8);
    private final ExecutorService worker = Executors.newSingleThreadExecutor();
    private final Set<String> tickets = ConcurrentHashMap.newKeySet();
    private final AtomicInteger ticketChecks = new AtomicInteger();
    private Context context;
    private Path root;
    private File workspace, cloudDirectory;
    private RemoteIMSessionController session;
    private MaiAndroidAccountTools environment;
    private AndroidChatHistoryStore database;
    private Object priorMaiAgent;

    @Before public void setUp() throws Exception {
        context = ApplicationProvider.getApplicationContext();
        root = Files.createTempDirectory(context.getCacheDir().toPath(), "owned-shared-matrix-");
        workspace = Files.createDirectory(root.resolve("workspace")).toFile();
        OwnedMediaRoot.directory = root.resolve("media").toFile();
        OwnedCloudNative.reset();
        priorMaiAgent = AIAssistantController.initializedAccountToolOwner();
        session = new RemoteIMSessionController(new LocalSettingsStore(root.resolve("settings").toFile()),
            new LocalChatHistoryStore(root.resolve("history").toFile()));
        session.login(OWNER);
        session.addContact(PEER); session.addContact(OTHER);
        environment = new MaiAndroidAccountTools(context, MaiChatAuthClient.shared(context), session,
            id -> { ticketChecks.incrementAndGet(); return tickets.contains(id); },
            action -> new Handler(Looper.getMainLooper()).post(action));
        environment.allowWorkspace(workspace);
        cloudDirectory = new MaiCloudDrive(context).accountDirectory();
    }

    @After public void tearDown() throws Exception {
        OwnedCloudNative.releaseUpload.countDown();
        try {
            if (environment != null) environment.revoke();
            worker.shutdownNow(); worker.awaitTermination(5, TimeUnit.SECONDS);
            if (session != null) for (String name : new String[]{"ioExecutor", "messageHistoryExecutor"}) {
                ExecutorService executor = (ExecutorService) field(name);
                executor.shutdownNow(); executor.awaitTermination(5, TimeUnit.SECONDS);
            }
            if (database != null) {
                database.close(); context.deleteDatabase("maichat-history.db");
            }
            await(() -> OwnedCloudNative.handles.isEmpty());
            assertSame("Shared tools must not construct a MaiAgent", priorMaiAgent,
                AIAssistantController.initializedAccountToolOwner());
            assertNull("Owned native boundary failed", OwnedCloudNative.failure.get());
        } finally {
            OwnedMediaRoot.directory = null;
            try { deleteTree(cloudDirectory == null ? null : cloudDirectory.toPath()); }
            finally { deleteTree(root); }
        }
    }

    @Test public void currentAccountUsesOriginalCachedProfileAndTrustedIdentity() throws Exception {
        enableProductionReads();
        JSONObject output = call("maichat_get_current_account", new JSONObject()
            .put("_account_im_user_id", "forged-owner").put("_account_auth_generation", -1)
            .put("session_id", "forged-session").put("workspace_path", root.toString()));
        assertEquals(6, output.length());
        assertTrue(output.getBoolean("logged_in"));
        assertEquals(ACCOUNT, output.getString("account_id"));
        assertEquals(OWNER, output.getString("im_user_id"));
        assertEquals("Owned matrix", output.getString("nickname"));
        assertEquals("138****0000", output.getString("phone_masked"));
        assertTrue(output.isNull("avatar_url"));
    }

    @Test public void contactsFiltersAndCapsOriginalSessionContacts() throws Exception {
        JSONObject output = call("maichat_list_contacts", new JSONObject().put("query", "MATRIX-PEER").put("limit", 1));
        assertEquals(1, output.getInt("count"));
        assertEquals(PEER, output.getJSONArray("contacts").getJSONObject(0).getString("user_id"));
    }

    @Test public void conversationsReadOriginalLatestItemsAndApplyLimit() throws Exception {
        session.sendTextMessageTo(PEER, "owned first conversation", null);
        RemoteIMMessage latest = session.sendTextMessageTo(OTHER, "owned second conversation", null);
        JSONObject output = call("maichat_list_conversations", new JSONObject().put("limit", 1));
        assertEquals(1, output.getInt("count"));
        JSONObject row = output.getJSONArray("conversations").getJSONObject(0);
        // Millisecond ties need not reorder peers; either original latest item
        // is valid, but the one returned must actually belong to that peer.
        String peer = row.getString("peer_id");
        assertEquals(session.latestMessageWith(peer).id(), row.getJSONObject("latest").getString("id"));
        assertEquals(2, session.chatState().messages().size());
        assertNotNull(latest);
    }

    @Test public void unreadSummaryAggregatesSeededOrdinarySessionState() throws Exception {
        @SuppressWarnings("unchecked") Map<String, Integer> unread = (Map<String, Integer>) field("unreadByUserId");
        // Seed only the ordinary session's state; its getters/aggregation and
        // the tool's contact filtering/serialization are the production code.
        unread.put(PEER, 3); unread.put(OTHER, 2);
        JSONObject output = call("maichat_get_unread_summary", new JSONObject());
        assertEquals(5, output.getInt("total_unread"));
        assertEquals(2, output.getJSONArray("conversations").length());
        assertEquals(5, session.totalUnreadCount());
    }

    @Test public void getMessagesQueriesActualSQLiteAndKeepsOriginalCursor() throws Exception {
        enableHistory();
        for (String id : new String[]{"a", "b", "c"}) database.upsertMessage(OWNER, stored(id, PEER, "owned stored", 100));
        database.upsertMessage("owned-other-account", stored("private", PEER, "must remain private", 900));
        JSONObject first = call("maichat_get_messages", new JSONObject().put("peer_id", PEER).put("limit", 2));
        assertEquals(2, first.getInt("count"));
        assertEquals("c", first.getJSONArray("messages").getJSONObject(0).getString("id"));
        assertTrue(first.getBoolean("has_more"));
        JSONObject next = call("maichat_get_messages", new JSONObject().put("peer_id", PEER).put("limit", 2)
            .put("cursor", first.getString("next_cursor")));
        assertEquals(1, next.getInt("count"));
        assertEquals("a", next.getJSONArray("messages").getJSONObject(0).getString("id"));
        assertFalse(next.getBoolean("has_more"));
        assertEquals("local_persisted", next.getString("coverage"));
        assertFalse(next.getBoolean("cloud_history_complete"));
        assertTrue(session.chatState().messagesWith(PEER).isEmpty());
    }

    @Test public void searchMessagesFiltersSQLiteBeforeLimitAndPreservesLiteralText() throws Exception {
        enableHistory();
        database.upsertMessage(OWNER, stored("owned-target", PEER, "literal%_needle", 10));
        for (int i = 0; i < 240; ++i)
            database.upsertMessage(OWNER, stored("noise-" + i, OTHER, "literal%_needle", 100 + i));
        JSONObject output = call("maichat_search_messages", new JSONObject().put("peer_id", PEER)
            .put("query", "literal%_needle").put("limit", 1).put("direction", "incoming").put("kind", "text"));
        assertEquals(1, output.getInt("count"));
        JSONObject row = output.getJSONArray("matches").getJSONObject(0);
        assertEquals("owned-target", row.getString("id"));
        assertEquals("10", row.getString("created_at_ms"));
        assertEquals("local_persisted", output.getString("coverage"));
        assertFalse(output.getBoolean("snapshot"));
    }

    @Test public void sendTextUsesOriginalLocalQueueAndReturnsItsMessageId() throws Exception {
        JSONObject output = call("maichat_send_text", new JSONObject().put("peer_id", PEER).put("text", "  owned queued text  "));
        RemoteIMMessage queued = onlyMessage(PEER);
        assertEquals(output.getString("message_id"), queued.id());
        assertEquals("owned queued text", queued.text());
        assertEquals(OWNER, queued.fromUserId()); assertEquals(PEER, queued.toUserId());
        assertTrue(output.getBoolean("sent")); // Existing local-session tool contract; no real delivery claim.
        ChatState restored = new LocalChatHistoryStore(root.resolve("history").toFile()).load(OWNER);
        assertEquals(queued.id(), restored.messagesWith(PEER).get(0).id());
        assertEquals(queued.text(), restored.messagesWith(PEER).get(0).text());
    }

    @Test public void replyUsesOriginalMessageQuoteAndQueue() throws Exception {
        RemoteIMMessage source = session.chatState().receiveText("owned original quote", PEER);
        JSONObject output = call("maichat_reply_message", new JSONObject().put("peer_id", PEER)
            .put("message_id", source.id()).put("text", "owned reply"));
        List<RemoteIMMessage> messages = session.chatState().messagesWith(PEER);
        assertEquals(2, messages.size());
        RemoteIMMessage reply = messages.get(1);
        assertEquals(output.getString("message_id"), reply.id());
        assertNotNull(reply.quote());
        assertEquals(MessageQuote.from(source), reply.quote());
        assertEquals("owned reply", reply.text());
    }

    @Test public void sendMediaCopiesOwnedBytesAndQueuesOriginalFileAttachment() throws Exception {
        File source = new File(workspace, "owned.bin"); Files.write(source.toPath(), CONTENT);
        JSONObject output = call("maichat_send_media", new JSONObject().put("peer_id", PEER).put("type", "file")
            .put("file_path", source.getName()).put("caption", ""));
        RemoteIMMessage queued = onlyMessage(PEER);
        assertTrue(output.getBoolean("queued"));
        assertEquals("file", output.getString("message_kind"));
        assertEquals(output.getString("message_id"), queued.id());
        assertEquals("owned.bin", queued.fileAttachment().fileName());
        assertEquals(CONTENT.length, queued.fileAttachment().sizeBytes());
        assertEquals("application/octet-stream", queued.fileAttachment().mimeType());
        File copy = new File(queued.fileAttachment().localPath());
        assertTrue(copy.getCanonicalPath().startsWith(OwnedMediaRoot.directory.getCanonicalPath() + File.separator));
        assertArrayEquals(CONTENT, Files.readAllBytes(copy.toPath()));
        assertArrayEquals(CONTENT, Files.readAllBytes(source.toPath()));
    }

    @Test public void cloudListUsesOriginalClientThenProjectsOnlyVisibleMetadata() throws Exception {
        JSONObject output = call("maichat_cloud_drive_list_media", new JSONObject().put("limit", 1));
        assertEquals(Arrays.asList(MaiCloudDrive.LIST), OwnedCloudNative.actions);
        JSONObject media = output.getJSONArray("media").getJSONObject(0);
        assertEquals(MEDIA, media.getString("media_id"));
        assertEquals("video", media.getString("media_type"));
        assertEquals(CONTENT.length, media.getLong("size_bytes"));
        assertFalse(media.has("read_url"));
        assertEquals(1000, output.getJSONObject("quota").getLong("limit_bytes"));
        assertEquals(1, OwnedCloudNative.payloads.get(0).getInt("limit"));
    }

    @Test public void cloudSearchUsesOriginalSerialClientWithUntouchedSchemaArguments() throws Exception {
        JSONObject output = call("maichat_cloud_drive_search_media", new JSONObject().put("query", "owned needle").put("limit", 1));
        assertEquals(Arrays.asList(MaiCloudDrive.SEARCH_MEDIA), OwnedCloudNative.actions);
        assertEquals(MEDIA, output.getJSONArray("media").getJSONObject(0).getString("media_id"));
        assertEquals("owned needle", OwnedCloudNative.payloads.get(0).getString("query"));
        assertEquals(2, OwnedCloudNative.payloads.get(0).length());
    }

    @Test public void cloudFoldersUsesOriginalClientAndFolderProjection() throws Exception {
        JSONObject output = call("maichat_cloud_drive_list_folders", new JSONObject());
        assertEquals(Arrays.asList(MaiCloudDrive.LIST_FOLDERS), OwnedCloudNative.actions);
        JSONObject folder = output.getJSONArray("folders").getJSONObject(0);
        assertEquals("owned-folder", folder.getString("id"));
        assertEquals("Owned folder", folder.getString("name"));
        assertTrue(folder.isNull("parent_id"));
        assertEquals(5, folder.length());
    }

    @Test public void cloudDownloadChecksGateAndCapturesWorkspaceBeforeNativeBytes() throws Exception {
        JSONObject output = call("maichat_cloud_drive_download_media", new JSONObject().put("media_id", MEDIA)
            .put("output_path", "downloads/owned.bin"));
        assertEquals(Arrays.asList(MaiCloudDrive.LIST, MaiCloudDrive.DOWNLOAD_MEDIA), OwnedCloudNative.actions);
        File target = new File(workspace, "downloads/owned.bin").getCanonicalFile();
        assertEquals(target.getPath(), output.getString("output_path"));
        assertArrayEquals(CONTENT, Files.readAllBytes(target.toPath()));
        JSONObject captured = OwnedCloudNative.payloads.get(1);
        assertEquals(MEDIA, captured.getString("media_id"));
        assertEquals(target.getPath(), captured.getString("output_path"));
        assertEquals(2, captured.length());
    }

    @Test public void cloudUploadUsesOriginalAcceptedTaskUntilNativeWorkerSettles() throws Exception {
        File source = new File(workspace, "owned.mp4"); Files.write(source.toPath(), CONTENT);
        JSONObject output = call("maichat_cloud_drive_upload_media", new JSONObject().put("file_path", source.getName()));
        assertTrue(output.getBoolean("accepted")); assertEquals("uploading", output.getString("state"));
        String id = output.getString("task_id"); assertEquals(id, UUID.fromString(id).toString());
        await(() -> OwnedCloudNative.uploadEntered.getCount() == 0);
        assertEquals(source.getCanonicalPath(), OwnedCloudNative.uploadSource.get());
        assertEquals(new File(cloudDirectory, id + ".maicloud.json").getCanonicalPath(), OwnedCloudNative.uploadCheckpoint.get());
        assertArrayEquals(CONTENT, OwnedCloudNative.uploadBytes.get());
        assertTrue(activeUploads().containsKey(ACCOUNT + ":" + id));
        assertEquals(1, OwnedCloudNative.uploads.get());
        OwnedCloudNative.releaseUpload.countDown();
        await(() -> !activeUploads().containsKey(ACCOUNT + ":" + id) && OwnedCloudNative.handles.isEmpty());
        assertArrayEquals("Original source survives transfer settlement", CONTENT, Files.readAllBytes(source.toPath()));
        assertEquals(Arrays.asList(MaiCloudDrive.LIST), OwnedCloudNative.actions);
    }

    private JSONObject call(String name, JSONObject arguments) throws Exception {
        assertTrue("Test must exercise an approved ordinary entry", MaiAndroidAccountTools.approvedTools().contains(name));
        assertEquals(14, MaiAndroidAccountTools.approvedTools().size());
        String id = "owned-invocation-" + UUID.randomUUID();
        JSONObject metadata = new JSONObject().put("id", id).put("sessionId", THREAD).put("turnId", TURN)
            .put("workspace", workspace.getCanonicalPath());
        tickets.add(id);
        int previousChecks = ticketChecks.get();
        try {
            Future<byte[]> pending = worker.submit(() -> environment.call(bytes(name), bytes(arguments.toString()), bytes(metadata.toString())));
            await(pending::isDone);
            JSONObject envelope = new JSONObject(new String(pending.get(1, TimeUnit.SECONDS), StandardCharsets.UTF_8));
            assertTrue("Ordinary dispatcher rejected " + name + ": " + envelope.optString("errorCode"), envelope.getBoolean("ok"));
            assertTrue("Original invocation ticket must be rechecked", ticketChecks.get() > previousChecks);
            JSONObject output = envelope.getJSONObject("output");
            // The predicate is the external native-ticket boundary only. The
            // dispatcher/scope admission checks remain production code; once
            // its original ticket ends, the same bytes cannot reenter a tool.
            tickets.remove(id);
            Future<byte[]> expired = worker.submit(() -> environment.call(bytes(name), bytes(arguments.toString()), bytes(metadata.toString())));
            await(expired::isDone);
            JSONObject rejected = new JSONObject(new String(expired.get(1, TimeUnit.SECONDS), StandardCharsets.UTF_8));
            assertFalse("Retired invocation must not reenter " + name, rejected.getBoolean("ok"));
            assertEquals("canceled", rejected.getString("errorCode"));
            return output;
        } finally { tickets.remove(id); }
    }

    private void enableProductionReads() throws Exception {
        setField("authClient", MaiChatAuthClient.shared(context));
        setField("mainHandler", new Handler(Looper.getMainLooper()));
        setField("productionMode", true);
    }
    private void enableHistory() throws Exception {
        assertFalse("Robolectric database must be fresh", context.getDatabasePath("maichat-history.db").exists());
        database = new AndroidChatHistoryStore(context);
        setField("historyStore", database); enableProductionReads();
    }
    private RemoteIMMessage onlyMessage(String peer) {
        List<RemoteIMMessage> messages = session.chatState().messagesWith(peer);
        assertEquals(1, messages.size()); return messages.get(0);
    }
    private interface Condition { boolean ready() throws Exception; }
    private void await(Condition condition) throws Exception {
        long deadline = System.nanoTime() + TimeUnit.SECONDS.toNanos(8);
        while (!condition.ready() && System.nanoTime() < deadline) { drainMain(); Thread.sleep(2); }
        drainMain(); assertTrue("Owned operation deadline", condition.ready());
    }
    private static void drainMain() { Shadows.shadowOf(Looper.getMainLooper()).idle(); }
    private static byte[] bytes(String value) { return value.getBytes(StandardCharsets.UTF_8); }
    private Object field(String name) throws Exception {
        Field field = RemoteIMSessionController.class.getDeclaredField(name); field.setAccessible(true); return field.get(session);
    }
    private void setField(String name, Object value) throws Exception {
        Field field = RemoteIMSessionController.class.getDeclaredField(name); field.setAccessible(true); field.set(session, value);
    }
    private static Map<?, ?> activeUploads() { return ReflectionHelpers.getStaticField(MaiCloudDriveAgentTools.class, "active"); }
    private static void deleteTree(Path root) throws Exception {
        if (root == null || !Files.exists(root)) return;
        try (Stream<Path> files = Files.walk(root)) {
            for (Path file : (Iterable<Path>) files.sorted(Comparator.reverseOrder())::iterator) Files.deleteIfExists(file);
        }
    }
    private static RemoteIMMessage stored(String id, String peer, String text, long created) throws Exception {
        Constructor<RemoteIMMessage> constructor = RemoteIMMessage.class.getDeclaredConstructor(String.class, String.class,
            String.class, String.class, String.class, RemoteIMMessage.Direction.class, RemoteIMMessage.Status.class,
            long.class, RemoteIMImageAttachment.class, RemoteIMVoiceAttachment.class, RemoteIMFileAttachment.class,
            RemoteIMVideoAttachment.class, RemoteIMOrigin.class);
        constructor.setAccessible(true);
        return constructor.newInstance(id, "remote-" + id, peer, OWNER, text,
            RemoteIMMessage.Direction.INCOMING, RemoteIMMessage.Status.RECEIVED, created, null, null, null, null, RemoteIMOrigin.HUMAN);
    }

    @Implements(value = MaiChatAuthClient.class, isInAndroidSdk = false)
    public static class OwnedAuth {
        @Implementation protected String accountId() { return ACCOUNT; }
        @Implementation protected long accountSessionGeneration() { return 41; }
        @Implementation protected MaiChatAuthClient.AccountProfile currentAccountProfile(String account, long generation) throws Exception {
            assertEquals(ACCOUNT, account); assertEquals(41, generation);
            return new MaiChatAuthClient.AccountProfile(new JSONObject().put("id", ACCOUNT).put("im_user_id", OWNER)
                .put("nickname", "Owned matrix").put("phone_masked", "138****0000"));
        }
        @Implementation protected MaiChatAuthClient.CloudDriveAccess cloudDriveAccess() {
            return new MaiChatAuthClient.CloudDriveAccess("https://owned-matrix.invalid", "owned-matrix-token");
        }
    }
    @Implements(value = RemoteIMMediaPaths.class, isInAndroidSdk = false)
    public static class OwnedMediaRoot {
        static File directory;
        @Implementation public static RemoteIMMediaPaths forApp(Context context) {
            return ReflectionHelpers.callConstructor(RemoteIMMediaPaths.class,
                ReflectionHelpers.ClassParameter.from(File.class, directory));
        }
    }
    @Implements(className = "com.kongshang.maichat.MaiCloudDrive$NativeLibrary", isInAndroidSdk = false)
    public static class OwnedNativeLibrary {
        @Implementation protected static void __staticInitializer__() { }
        @Implementation protected static void ensureLoaded() { }
    }
    @Implements(value = MaiCloudDrive.class, isInAndroidSdk = false, looseSignatures = true)
    public static class OwnedCloudNative {
        static final List<Integer> actions = Collections.synchronizedList(new ArrayList<>());
        static final List<JSONObject> payloads = Collections.synchronizedList(new ArrayList<>());
        static final Set<Long> handles = ConcurrentHashMap.newKeySet();
        static final AtomicLong nextHandle = new AtomicLong();
        static final AtomicInteger uploads = new AtomicInteger();
        static final AtomicReference<Throwable> failure = new AtomicReference<>();
        static final AtomicReference<String> uploadSource = new AtomicReference<>(), uploadCheckpoint = new AtomicReference<>();
        static final AtomicReference<byte[]> uploadBytes = new AtomicReference<>();
        static CountDownLatch uploadEntered, releaseUpload;
        static void reset() {
            actions.clear(); payloads.clear(); handles.clear(); uploads.set(0); failure.set(null);
            uploadSource.set(null); uploadCheckpoint.set(null); uploadBytes.set(null);
            uploadEntered = new CountDownLatch(1); releaseUpload = new CountDownLatch(1);
        }
        @Implementation protected byte[] trustPem() { return new byte[0]; }
        @Implementation protected static long nativeCreateCancel() {
            long handle = nextHandle.incrementAndGet(); handles.add(handle); return handle;
        }
        @Implementation protected static void nativeDestroyCancel(long handle) { assertTrue(handles.remove(handle)); }
        @Implementation protected static void nativeRequestCancel(long handle) { assertTrue(handles.contains(handle)); }
        @Implementation protected static MaiCloudDrive.MediaInfo nativeMediaInfo(String name) {
            // Native classification is a boundary fixture, not a policy test.
            // Values match MaiCloudDriveClient.cpp's MP4 table (20 decimal GB).
            return name.endsWith(".mp4") ? new MaiCloudDrive.MediaInfo("video/mp4", "video", 20_000_000_000L) : null;
        }
        @Implementation protected static MaiCloudDrive.Result nativeRequest(String base, String token, byte[] pem,
                int action, String input, String suffix, long cancel) {
            try {
                assertEquals("https://owned-matrix.invalid", base); assertTrue("owned-matrix-token".equals(token));
                assertTrue(handles.contains(cancel)); assertNull(suffix);
                JSONObject payload = new JSONObject(input); actions.add(action); payloads.add(payload);
                JSONObject media = new JSONObject().put("id", MEDIA).put("name", "owned.mp4")
                    .put("size_bytes", CONTENT.length).put("content_type", "video/mp4").put("created_at", 100)
                    .put("folder_id", JSONObject.NULL).put("read_url", "https://owned-matrix.invalid/private-only");
                switch (action) {
                case MaiCloudDrive.LIST:
                    return ok(new JSONObject().put("videos", new JSONArray().put(media)).put("next_cursor", JSONObject.NULL)
                        .put("quota", new JSONObject().put("used_bytes", CONTENT.length).put("reserved_bytes", 0).put("limit_bytes", 1000)));
                case MaiCloudDrive.SEARCH_MEDIA:
                    return ok(new JSONObject().put("media", new JSONArray().put(new JSONObject().put("media_id", MEDIA)))
                        .put("next_cursor", JSONObject.NULL));
                case MaiCloudDrive.LIST_FOLDERS:
                    return ok(new JSONObject().put("folders", new JSONArray().put(new JSONObject().put("id", "owned-folder")
                        .put("name", "Owned folder").put("parent_id", JSONObject.NULL).put("created_at", 1).put("updated_at", 2))));
                case MaiCloudDrive.DOWNLOAD_MEDIA:
                    assertEquals(MEDIA, payload.getString("media_id"));
                    File output = new File(payload.getString("output_path"));
                    assertFalse(output.exists()); Files.write(output.toPath(), CONTENT);
                    return ok(new JSONObject().put("media_id", MEDIA).put("output_path", output.getCanonicalPath()).put("size_bytes", CONTENT.length));
                default: throw new AssertionError("Unexpected cloud native action");
                }
            } catch (Throwable error) { failure.compareAndSet(null, error); return new MaiCloudDrive.Result(5, 0, 0, null); }
        }
        @Implementation protected static MaiCloudDrive.Result nativeUploadFile(Object base, Object token, Object pem,
                Object suffix, Object source, Object checkpoint, Object name, Object type, Object thumbnail,
                Object cancel, Object progress) {
            try {
                assertEquals("https://owned-matrix.invalid", base); assertTrue("owned-matrix-token".equals(token));
                assertNull(suffix); assertNull(thumbnail); assertEquals("video/mp4", type); assertEquals("owned.mp4", name);
                assertTrue(handles.contains((Long) cancel)); uploads.incrementAndGet();
                uploadSource.set(new File((String) source).getCanonicalPath());
                uploadCheckpoint.set(new File((String) checkpoint).getCanonicalPath());
                uploadBytes.set(Files.readAllBytes(new File((String) source).toPath())); uploadEntered.countDown();
                assertTrue(releaseUpload.await(20, TimeUnit.SECONDS));
                // Exercise ordinary Java settled/finally behavior with a native
                // cancellation outcome. No durable upload or success is faked.
                return new MaiCloudDrive.Result(MaiCloudDrive.CANCELED, 0, 0, null);
            } catch (Throwable error) {
                failure.compareAndSet(null, error); uploadEntered.countDown(); return new MaiCloudDrive.Result(5, 0, 0, null);
            }
        }
        private static MaiCloudDrive.Result ok(JSONObject body) { return new MaiCloudDrive.Result(0, 200, 0, bytes(body.toString())); }
    }
}

// Cache-only native candidate. Production projection/menu/read/export stay real.
// The observer queries only this test's exact UUID names and isolated package.
package com.kongshang.maichat;

import static org.junit.Assert.*;

import android.app.Dialog;
import android.app.Instrumentation;
import android.content.ContentResolver;
import android.content.ContentUris;
import android.content.Context;
import android.content.ContextWrapper;
import android.content.Intent;
import android.content.SharedPreferences;
import android.database.ContentObserver;
import android.database.Cursor;
import android.graphics.Bitmap;
import android.graphics.Color;
import android.net.Uri;
import android.os.Build;
import android.os.Bundle;
import android.os.Handler;
import android.os.Looper;
import android.os.SystemClock;
import android.provider.MediaStore;
import android.view.View;
import android.view.ViewGroup;
import android.widget.ListView;
import android.widget.TextView;
import androidx.test.ext.junit.runners.AndroidJUnit4;
import androidx.test.platform.app.InstrumentationRegistry;
import java.io.ByteArrayOutputStream;
import java.io.File;
import java.io.FileOutputStream;
import java.io.InputStream;
import java.lang.reflect.Field;
import java.lang.reflect.Method;
import java.nio.charset.StandardCharsets;
import java.nio.file.Files;
import java.security.MessageDigest;
import java.util.Collections;
import java.util.HashSet;
import java.util.LinkedHashSet;
import java.util.Set;
import java.util.UUID;
import java.util.concurrent.CompletableFuture;
import java.util.concurrent.Semaphore;
import java.util.concurrent.TimeUnit;
import org.json.JSONArray;
import org.json.JSONObject;
import org.junit.After;
import org.junit.Before;
import org.junit.Test;
import org.junit.runner.RunWith;

@RunWith(AndroidJUnit4.class)
public final class SharedMediaSaveInstrumentedTest {
    private Instrumentation instrumentation;
    private Context target;
    private MarkdownPresentationTestActivity activity;
    private AIAssistantController controller;
    private AIAssistantPanel panel;
    private ListView list;
    private File ownedRoot, files, cache, noBackup, evidence;
    private String prefix;
    private OwnedEntry entry;
    private boolean ownedGuardPassed;
    private final Set<String> preferences = Collections.synchronizedSet(new LinkedHashSet<>());
    private final Set<Thread> priorSaveWorkers = new HashSet<>();
    private final JSONObject result = new JSONObject();

    @Before public void setup() throws Exception {
        instrumentation = InstrumentationRegistry.getInstrumentation();
        target = instrumentation.getTargetContext();
        assertEquals("MediaStore writes require explicit owned-test opt-in", "true",
            InstrumentationRegistry.getArguments().getString("ownedMediaStoreSave"));
        assertTrue("Only the isolated debug target is authorized", BuildConfig.DEBUG
            && "com.kongshang.maichat.isolated".equals(target.getPackageName()));
        assertTrue("Scoped MediaStore ownership/pending queries require Android 11+", Build.VERSION.SDK_INT >= 30);
        assertNull("No live account Agent may be borrowed", AIAssistantController.initializedAccountToolOwner());
        assertTrue("No authenticated isolated account may be borrowed", MaiChatAuthClient.shared(target).accountId().isEmpty());
        ownedGuardPassed = true;
        priorSaveWorkers.addAll(Thread.getAllStackTraces().keySet());
        prefix = "owned-media-save-" + UUID.randomUUID() + "-";
        ownedRoot = new File(target.getCacheDir(), prefix);
        files = new File(ownedRoot, "files"); cache = new File(ownedRoot, "cache");
        noBackup = new File(ownedRoot, "no-backup");
        assertTrue(files.mkdirs()); assertTrue(cache.mkdirs()); assertTrue(noBackup.mkdirs());
        File external = target.getExternalFilesDir(null); assertNotNull(external);
        evidence = new File(external, prefix + "receipt.json");
        activity = (MarkdownPresentationTestActivity) instrumentation.startActivitySync(new Intent(target,
            MarkdownPresentationTestActivity.class).putExtra("markdown_fixture", "Owned MediaStore save")
            .addFlags(Intent.FLAG_ACTIVITY_NEW_TASK));
        await("Owned host focus", () -> activity.hasWindowFocus(), 15_000);
        onMain(() -> {
            assertOwnedWindow();
            controller = new AIAssistantController(new OwnedContext(activity), "http://127.0.0.1:9");
            panel = new AIAssistantPanel(activity, controller);
            activity.setContentView(panel); list = (ListView) field(panel, "list");
        });
        await("Real native controller initialization", () -> controller.state.ready, 60_000);
        assertTrue("Use real native initialization", (Long) field(controller, "handle") != 0);
        File root = (File) field(controller, "root");
        assertTrue(root.getCanonicalPath().startsWith(noBackup.getCanonicalPath() + File.separator));
        onMain(() -> controller.create()); // Ordinary local session creation, never send/run.
        await("Owned ordinary local session", () -> !controller.state.selected.isEmpty(), 15_000);
        onMain(() -> controller.clearListener(panel)); // Freeze the owned source instead of polling over it.
        barrier();
        result.put("target", target.getPackageName()).put("ownedPrefix", prefix)
            .put("normalPackageReadOrChanged", false).put("normalAccountChatClipboardRead", false)
            .put("modelRequest", false).put("platformEndpoint", "real ContentResolver/MediaStore");
    }

    @Test public void generatedPngWithExtensionCopiesAndPublishesTheActualOwnedMediaStoreUri() throws Exception {
        save(false, "png", "image", "image/png");
    }
    @Test public void generatedPngWithoutExtensionPreservesDeclaredMimeInTheActualMediaStore() throws Exception {
        save(true, "png", "image", "image/png");
    }
    @Test public void generatedVideoWithoutExtensionPublishesDeclaredVideoMimeAndExactOriginalBytes() throws Exception {
        save(true, "mp4", "video", "video/mp4");
    }

    private void save(boolean opaque, String extension, String kind, String mime) throws Exception {
        String filename = prefix + (opaque ? "opaque" : "control." + extension);
        File workspace = new File((File) field(controller, "root"), "Workspace");
        assertTrue(workspace.isDirectory() || workspace.mkdirs());
        File source = new File(workspace, filename);
        if (kind.equals("image")) {
            Bitmap bitmap = Bitmap.createBitmap(3, 2, Bitmap.Config.ARGB_8888); bitmap.eraseColor(Color.BLUE);
            try (FileOutputStream output = new FileOutputStream(source)) {
                assertTrue(bitmap.compress(Bitmap.CompressFormat.PNG, 100, output));
            } finally { bitmap.recycle(); }
        } else {
            // Existing owned test asset, no generated model media or network download.
            try (InputStream input = instrumentation.getContext().getAssets().open("video-circle-source.mp4");
                 FileOutputStream output = new FileOutputStream(source)) {
                byte[] buffer = new byte[4096]; int count;
                while ((count = input.read(buffer)) != -1) output.write(buffer, 0, count);
            }
        }
        byte[] original = Files.readAllBytes(source.toPath()); assertTrue(original.length > 0);
        entry = new OwnedEntry(filename, extension, kind);
        assertNull("Unique exact owned name must not exist before the click", entry.query());
        result.put("sourceName", filename).put("sourceBytes", original.length).put("sourceSHA256", sha256(original))
            .put("declaredMime", mime).put("collection", entry.collection.toString());
        JSONObject artifact = new JSONObject().put("delivery", "current_ai_session").put("type", kind)
            .put("path", filename).put("name", filename).put("mime_type", mime).put("caption", "");
        JSONObject part = new JSONObject().put("id", prefix + "part").put("kind", "tool")
            .put("tool", "agent_send_media").put("state", "completed").put("output", artifact.toString());
        JSONObject message = new JSONObject().put("id", prefix + "message").put("role", "assistant")
            .put("created", 1000).put("completed", 2000).put("active", false)
            .put("parts", new JSONArray().put(part));
        publish(message);
        try {
            await("Actual attached Creator row for this exact source", () ->
                sourceRow() != null && sourceRow().isAttachedToWindow() && sourceRow().isShown(), 15_000);
        } finally { onMain(() -> recordRowDiagnostics("after-source-await")); }
        final MessageRowView[] authorizedRow = new MessageRowView[1];
        final MessagePresentation[] authorizedValue = new MessagePresentation[1];
        final MessagePresentation.Media[] authorizedMedia = new MessagePresentation.Media[1];
        onMain(() -> {
            assertOwnedWindow(); MessageRowView row = sourceRow();
            MessagePresentation value = (MessagePresentation) field(row, "value");
            // The source advertises SAVE on its Media block. Production showMenu
            // adds SAVE_MEDIA to a temporary selected DTO for that clicked block.
            assertEquals(prefix + "message", value.source.messageId);
            assertEquals(MessagePresentation.Channel.LOCAL_AGENT, value.source.scope.channel);
            MessagePresentation.Media media = null;
            for (MessagePresentation.Block block : value.blocks)
                if (block instanceof MessagePresentation.Media) media = (MessagePresentation.Media) block;
            assertNotNull(media); assertNotNull(media.local); assertTrue(media.local.regular);
            assertEquals(mime, media.mimeType);
            assertEquals(prefix + "message", media.source.messageId); assertEquals(prefix + "part", media.source.partId);
            assertTrue("Actual source media block advertises Save", media.actions.contains(MessagePresentation.MediaAction.SAVE));
            authorizedRow[0] = row; authorizedValue[0] = value; authorizedMedia[0] = media;
        });
        // Android's /data/user/0 and /data/data can name the same owned inode.
        // Resolve both authorities on the instrumentation thread; no UI stat or
        // broad path substitution is permitted before entering the real menu.
        assertNotEquals(Looper.getMainLooper(), Looper.myLooper());
        File canonicalSource = source.getCanonicalFile();
        File canonicalResolved = new File(authorizedMedia[0].local.resolvedPath).getCanonicalFile();
        File canonicalWorkspace = workspace.getCanonicalFile(), canonicalOwnedRoot = ownedRoot.getCanonicalFile();
        assertTrue("Workspace must remain inside this UUID fixture's owned root",
            canonicalWorkspace.getPath().startsWith(canonicalOwnedRoot.getPath() + File.separator));
        assertEquals("Original source belongs directly to the owned workspace", canonicalWorkspace, canonicalSource.getParentFile());
        assertEquals("The resolved display file belongs directly to that same owned workspace", canonicalWorkspace, canonicalResolved.getParentFile());
        assertEquals("Both path spellings must resolve to this exact owned source", canonicalSource, canonicalResolved);
        assertTrue("Both spellings must identify the same physical file", Files.isSameFile(source.toPath(), canonicalResolved.toPath()));
        assertEquals("Worker metadata retains exact owned bytes", original.length, authorizedMedia[0].local.bytes);
        assertArrayEquals("Resolved source retains its original bytes before the menu", original, Files.readAllBytes(canonicalResolved.toPath()));
        JSONObject identity = new JSONObject().put("sourcePath", source.getPath()).put("resolvedPath", authorizedMedia[0].local.resolvedPath)
            .put("canonicalSource", canonicalSource.getPath()).put("canonicalResolved", canonicalResolved.getPath())
            .put("canonicalWorkspace", canonicalWorkspace.getPath()).put("canonicalOwnedRoot", canonicalOwnedRoot.getPath())
            .put("samePhysicalFile", true).put("sourceBytesUnchangedBeforeMenu", true).put("checkedOnMainThread", false);
        result.put("sourceFileIdentity", identity);
        Bundle identityStatus = new Bundle(); identityStatus.putString("ownedMediaSaveFileIdentity", identity.toString());
        instrumentation.sendStatus(0, identityStatus);
        onMain(() -> {
            assertOwnedWindow(); MessageRowView row = sourceRow();
            assertSame("The authorized source row cannot be replaced before the menu", authorizedRow[0], row);
            assertSame("The authorized immutable DTO cannot change during physical-file verification", authorizedValue[0], field(row, "value"));
            View thumbnail = descendant(row, kind.equals("image") ? "预览图片" : "播放视频");
            assertNotNull("Use the actual media-stage long-click target", thumbnail);
            assertTrue(((View) thumbnail.getParent()).performLongClick());
            Object menu = field(panel, "sharedMessageMenu"); assertNotNull(menu);
            Dialog dialog = (Dialog) field(menu, "dialog"); assertNotNull(dialog); assertTrue(dialog.isShowing());
            recordRowDiagnostics("actual-menu-shown");
            Context dialogContext = dialog.getContext();
            while (dialogContext != activity && dialogContext instanceof ContextWrapper)
                dialogContext = ((ContextWrapper) dialogContext).getBaseContext();
            assertSame("Only the actual owned Activity's menu is eligible", activity, dialogContext);
            TextView save = exactText(dialog.getWindow().getDecorView(), "保存到相册");
            assertNotNull("The real menu must expose Save", save); assertTrue(save.isEnabled());
            assertTrue(save.performClick()); // Real menu -> CreatorRowActions -> read -> production save worker.
        });
        JSONObject observed = entry.awaitPublished();
        result.put("published", observed).put("observedNotifications", entry.notifications);
        assertEquals("Exact typed MIME survives an opaque original filename", mime, observed.getString("mime"));
        assertEquals(0, observed.getInt("pending"));
        assertEquals(mime, target.getContentResolver().getType(entry.ownedUri));
        byte[] saved;
        try (InputStream input = target.getContentResolver().openInputStream(entry.ownedUri)) {
            assertNotNull(input); saved = read(input, original.length + 1);
        }
        assertArrayEquals("Actual MediaStore URI contains the production worker's original bytes", original, saved);
        // _size can lag the provider's asynchronous metadata scan. Exact streamed
        // bytes (including length) are authoritative; retain _size in the receipt.
        assertArrayEquals("Saving never rewrites its original source", original, Files.readAllBytes(source.toPath()));
        result.put("savedSHA256", sha256(saved)).put("sourcePreserved", true).put("assertionsPassed", true);
    }

    // Reuse the current owned publication seam. Only fixture data is injected;
    // real publishState does metadata preparation on the ordinary Controller worker.
    private void publish(JSONObject message) throws Exception {
        CompletableFuture<AIAssistantController.State> ready = new CompletableFuture<>();
        ((Handler) field(controller, "worker")).post(() -> {
            try {
                JSONObject data = new JSONObject(controller.state.data.toString()).put("messages", new JSONArray().put(message))
                    .put("questionMessages", new JSONArray()).put("questions", new JSONArray())
                    .put("messageDisplayUpdates", new JSONArray()).put("busy", false);
                set(controller, "data", data);
                Method method = AIAssistantController.class.getDeclaredMethod("publishState"); method.setAccessible(true);
                method.invoke(controller); ready.complete(controller.state);
            } catch (Throwable failure) { ready.completeExceptionally(failure); }
        });
        AIAssistantController.State published = ready.get(10, TimeUnit.SECONDS);
        assertTrue(controller.ownsPresentationState(published));
        onMain(() -> { assertOwnedWindow(); panel.onState(published); });
    }

    private final class OwnedEntry implements AutoCloseable {
        final Uri collection;
        final String name, normalizedName, relativePath;
        final long startedSeconds = System.currentTimeMillis() / 1000;
        final Semaphore changes = new Semaphore(0);
        final ContentObserver observer = new ContentObserver(new Handler(Looper.getMainLooper())) {
            @Override public void onChange(boolean selfChange, Uri changed) { notifications++; changes.release(); }
        };
        volatile int notifications;
        Uri ownedUri;
        JSONObject lastRow;
        OwnedEntry(String name, String extension, String kind) {
            this.name = name; normalizedName = name.endsWith("." + extension) ? name : name + "." + extension;
            relativePath = (kind.equals("image") ? "Pictures" : "Movies") + "/MaiChat/";
            collection = kind.equals("image") ? MediaStore.Images.Media.getContentUri(MediaStore.VOLUME_EXTERNAL_PRIMARY)
                : MediaStore.Video.Media.getContentUri(MediaStore.VOLUME_EXTERNAL_PRIMARY);
            target.getContentResolver().registerContentObserver(collection, true, observer);
        }
        JSONObject query() throws Exception {
            assertNotEquals("Never query MediaStore on the GUI thread", Looper.getMainLooper(), Looper.myLooper());
            Bundle args = new Bundle();
            args.putString(ContentResolver.QUERY_ARG_SQL_SELECTION,
                "(" + MediaStore.MediaColumns.DISPLAY_NAME + "=? OR " + MediaStore.MediaColumns.DISPLAY_NAME + "=?) AND "
                + MediaStore.MediaColumns.OWNER_PACKAGE_NAME + "=? AND " + MediaStore.MediaColumns.DATE_ADDED + ">=? AND ("
                + MediaStore.MediaColumns.RELATIVE_PATH + "=? OR " + MediaStore.MediaColumns.RELATIVE_PATH + "=?)");
            args.putStringArray(ContentResolver.QUERY_ARG_SQL_SELECTION_ARGS, new String[]{name, normalizedName,
                target.getPackageName(), Long.toString(startedSeconds), relativePath, relativePath.substring(0, relativePath.length() - 1)});
            args.putInt(MediaStore.QUERY_ARG_MATCH_PENDING, MediaStore.MATCH_INCLUDE);
            String[] columns = {"_id", "_display_name", "mime_type", "is_pending", "_size", "owner_package_name", "date_added", "relative_path"};
            try (Cursor cursor = target.getContentResolver().query(collection, columns, args, null)) {
                assertNotNull("Owned exact-name query must return a cursor", cursor);
                assertTrue("A unique UUID source may create at most one URI", cursor.getCount() <= 1);
                if (!cursor.moveToFirst()) return null;
                String actualName = cursor.getString(1), owner = cursor.getString(5), directory = cursor.getString(7);
                assertTrue(name.equals(actualName) || normalizedName.equals(actualName));
                assertEquals(target.getPackageName(), owner); assertTrue(cursor.getLong(6) >= startedSeconds);
                assertTrue(relativePath.equals(directory) || relativePath.substring(0, relativePath.length() - 1).equals(directory));
                Uri uri = ContentUris.withAppendedId(collection, cursor.getLong(0));
                if (ownedUri != null) assertEquals("The same exact inserted row must be published", ownedUri, uri);
                ownedUri = uri;
                lastRow = new JSONObject().put("uri", uri.toString()).put("displayName", actualName).put("owner", owner)
                    .put("mime", cursor.getString(2)).put("pending", cursor.getInt(3)).put("bytes", cursor.getLong(4))
                    .put("dateAdded", cursor.getLong(6)).put("relativePath", directory);
                return lastRow;
            }
        }
        JSONObject awaitPublished() throws Exception {
            long deadline = SystemClock.uptimeMillis() + 30_000;
            while (SystemClock.uptimeMillis() < deadline) {
                JSONObject row = query();
                if (row != null && row.getInt("pending") == 0) return row;
                // Notifications are only wake-ups; do not inspect unrelated changed URIs.
                changes.tryAcquire(250, TimeUnit.MILLISECONDS);
            }
            fail("Actual Save did not publish its exact owned URI; last row=" + lastRow); return null;
        }
        @Override public void close() { target.getContentResolver().unregisterContentObserver(observer); }
        void removeExactOwnedUri() throws Exception {
            JSONObject row = query(); // Also catches a late insertion by this same UUID source only.
            if (row == null) { result.put("cleanup", "No remaining owned URI"); return; }
            Uri exact = ownedUri;
            assertEquals("Delete only the positively identified owned URI", 1,
                target.getContentResolver().delete(exact, null, null));
            assertNull("Exact owned row removed", query());
            result.put("removedOwnedUri", exact.toString()).put("cleanup", "exact owned URI deleted");
        }
    }

    @After public void cleanup() throws Exception {
        if (!ownedGuardPassed) return;
        boolean workersStopped = false;
        try {
            if (panel != null) onMain(() -> { panel.setForeground(false); panel.closeLocalMusic();
                Object menu = field(panel, "sharedMessageMenu"); if (menu != null) ((MessageActionMenu) menu).close(); });
            if (controller != null) {
                controller.close(); Thread worker = (Thread) field(controller, "thread"); worker.join(15_000);
                assertFalse("Owned Controller must stop", worker.isAlive());
            }
            // Join only newly created, in-process production save workers; never stop a thread or app.
            for (Thread thread : Thread.getAllStackTraces().keySet())
                if (!priorSaveWorkers.contains(thread) && "agent-media-save".equals(thread.getName())) {
                    thread.join(10_000); assertFalse("Owned save worker must finish before exact-URI cleanup", thread.isAlive());
                }
            workersStopped = true;
            if (entry != null) entry.removeExactOwnedUri();
        } catch (Exception | AssertionError failure) {
            result.put("cleanupFailure", failure.toString()); throw failure;
        } finally {
            result.put("workersStopped", workersStopped).put("ownedCacheRetained", !workersStopped);
            if (entry != null) { if (entry.lastRow != null) result.put("lastOwnedRow", entry.lastRow); entry.close(); }
            if (evidence != null) {
                try (FileOutputStream output = new FileOutputStream(evidence)) {
                    output.write(result.toString(2).getBytes(StandardCharsets.UTF_8));
                }
                Bundle status = new Bundle(); status.putString("ownedMediaSaveEvidence", evidence.getAbsolutePath());
                instrumentation.sendStatus(0, status); // Visible in am instrument output even on assertion failure.
                System.out.println("ownedMediaSaveEvidence: " + evidence.getAbsolutePath());
            }
            if (activity != null) onMain(() -> activity.finish());
            if (instrumentation != null) instrumentation.waitForIdleSync();
            for (String name : preferences) target.deleteSharedPreferences(name);
            if (ownedRoot != null && workersStopped) deleteOwned(ownedRoot, ownedRoot.getCanonicalPath());
        }
    }

    private final class OwnedContext extends ContextWrapper {
        OwnedContext(Context base) { super(base); }
        @Override public Context getApplicationContext() { return this; }
        @Override public File getFilesDir() { return files; }
        @Override public File getCacheDir() { return cache; }
        @Override public File getNoBackupFilesDir() { return noBackup; }
        @Override public SharedPreferences getSharedPreferences(String name, int mode) {
            String owned = prefix + name; preferences.add(owned); return target.getSharedPreferences(owned, mode);
        }
    }
    private MessageRowView sourceRow() {
        for (int i = 0; i < list.getChildCount(); i++) if (list.getChildAt(i) instanceof MessageRowView) {
            MessageRowView row = (MessageRowView) list.getChildAt(i);
            MessagePresentation value = (MessagePresentation) field(row, "value");
            if (value != null && (prefix + "message").equals(value.source.messageId)) return row;
        }
        return null;
    }
    private void recordRowDiagnostics(String phase) {
        try {
            JSONArray rows = new JSONArray();
            for (int i = 0; i < list.getChildCount() && rows.length() < 4; i++) {
                View child = list.getChildAt(i); if (!(child instanceof MessageRowView)) continue;
                MessagePresentation value = (MessagePresentation) field(child, "value"); if (value == null) continue;
                JSONArray blocks = new JSONArray();
                for (MessagePresentation.Block block : value.blocks) {
                    if (blocks.length() >= 8) break;
                    JSONObject item = new JSONObject().put("type", block.getClass().getSimpleName()).put("key", block.key)
                        .put("sourceMessage", block.source.messageId).put("sourcePart", block.source.partId);
                    if (block instanceof MessagePresentation.Media) {
                        MessagePresentation.Media media = (MessagePresentation.Media) block;
                        item.put("kind", media.kind.name()).put("state", media.state.name()).put("mime", media.mimeType)
                            .put("actions", media.actions.toString()).put("path", media.originalPath);
                        if (media.local != null) item.put("localRegular", media.local.regular)
                            .put("localBytes", media.local.bytes).put("resolvedPath", media.local.resolvedPath);
                    }
                    blocks.put(item);
                }
                rows.put(new JSONObject().put("displayRow", value.displayRowId).put("sourceMessage", value.source.messageId)
                    .put("channel", value.source.scope.channel.name()).put("rowActions", value.actions.toString())
                    .put("attached", child.isAttachedToWindow()).put("shown", child.isShown()).put("blocks", blocks));
            }
            JSONObject observed = new JSONObject().put("phase", phase).put("expectedSourceMessage", prefix + "message")
                .put("controllerReady", controller.state.ready).put("selected", controller.state.selected)
                .put("visibleRows", rows).put("maxRows", 4).put("maxBlocksPerRow", 8);
            result.put("sourceDiagnostics", observed);
            Bundle status = new Bundle(); status.putString("ownedMediaSaveDiagnostics", observed.toString());
            instrumentation.sendStatus(0, status);
        } catch (Exception failure) { throw new AssertionError("Cannot record owned row diagnostics", failure); }
    }
    private void assertOwnedWindow() {
        assertEquals(target.getPackageName(), activity.getPackageName());
        assertFalse(activity.isFinishing()); assertTrue(activity.hasWindowFocus());
        assertTrue(activity.getWindow().getDecorView().isAttachedToWindow());
    }
    private void barrier() throws Exception {
        CompletableFuture<Void> done = new CompletableFuture<>();
        ((Handler) field(controller, "worker")).post(() -> done.complete(null)); done.get(10, TimeUnit.SECONDS);
    }
    private interface Check { boolean test() throws Exception; }
    private void await(String description, Check check, long timeout) throws Exception {
        long until = SystemClock.uptimeMillis() + timeout;
        while (SystemClock.uptimeMillis() < until) {
            final boolean[] ok = {false}; onMain(() -> { try { ok[0] = check.test(); } catch (Exception e) { throw new AssertionError(e); } });
            if (ok[0]) return; SystemClock.sleep(40);
        }
        fail(description);
    }
    private void onMain(Runnable action) { instrumentation.runOnMainSync(action); }
    private static Object field(Object owner, String name) {
        try { Field field = owner.getClass().getDeclaredField(name); field.setAccessible(true); return field.get(owner); }
        catch (Exception error) { throw new AssertionError(error); }
    }
    private static void set(Object owner, String name, Object value) throws Exception {
        Field field = owner.getClass().getDeclaredField(name); field.setAccessible(true); field.set(owner, value);
    }
    private static View descendant(View view, String description) {
        if (view.getContentDescription() != null && description.contentEquals(view.getContentDescription())) return view;
        if (view instanceof ViewGroup) for (int i = 0; i < ((ViewGroup) view).getChildCount(); i++) {
            View found = descendant(((ViewGroup) view).getChildAt(i), description); if (found != null) return found;
        }
        return null;
    }
    private static TextView exactText(View view, String value) {
        if (view instanceof TextView && value.contentEquals(((TextView) view).getText())) return (TextView) view;
        if (view instanceof ViewGroup) for (int i = 0; i < ((ViewGroup) view).getChildCount(); i++) {
            TextView found = exactText(((ViewGroup) view).getChildAt(i), value); if (found != null) return found;
        }
        return null;
    }
    private static byte[] read(InputStream input, int bound) throws Exception {
        ByteArrayOutputStream output = new ByteArrayOutputStream(); byte[] buffer = new byte[4096]; int count;
        while ((count = input.read(buffer)) != -1) { assertTrue("Owned media read remains bounded", output.size() + count <= bound); output.write(buffer, 0, count); }
        return output.toByteArray();
    }
    private static String sha256(byte[] bytes) throws Exception {
        StringBuilder text = new StringBuilder(); for (byte value : MessageDigest.getInstance("SHA-256").digest(bytes))
            text.append(String.format(java.util.Locale.ROOT, "%02x", value & 255)); return text.toString();
    }
    private static void deleteOwned(File file, String root) throws Exception {
        String path = file.getCanonicalPath(); assertTrue(path.equals(root) || path.startsWith(root + File.separator));
        File[] children = file.listFiles(); if (children != null) for (File child : children) deleteOwned(child, root);
        if (file.exists()) assertTrue("Only remove this fixture's owned cache subtree", file.delete());
    }
}

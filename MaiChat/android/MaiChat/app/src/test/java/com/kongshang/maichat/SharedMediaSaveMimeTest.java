// Candidate02 source-entry contract: real adapter/row/menu/action/read/export.
// Only native startup/image decoding and the external MediaStore endpoint are owned.
package com.kongshang.maichat;

import static org.junit.Assert.*;

import android.app.Activity;
import android.app.Dialog;
import android.content.ContentProvider;
import android.content.ContentUris;
import android.content.ContentValues;
import android.content.pm.ProviderInfo;
import android.database.Cursor;
import android.graphics.Bitmap;
import android.graphics.Color;
import android.net.Uri;
import android.os.Looper;
import android.os.ParcelFileDescriptor;
import android.provider.MediaStore;
import android.view.View;
import android.view.ViewGroup;
import android.widget.BaseAdapter;
import android.widget.LinearLayout;
import android.widget.TextView;
import java.io.File;
import java.io.FileNotFoundException;
import java.io.FileOutputStream;
import java.nio.file.Files;
import java.util.Map;
import java.util.concurrent.ConcurrentHashMap;
import java.util.concurrent.CountDownLatch;
import java.util.concurrent.TimeUnit;
import java.util.concurrent.atomic.AtomicInteger;
import org.json.JSONArray;
import org.json.JSONObject;
import org.junit.After;
import org.junit.Before;
import org.junit.Rule;
import org.junit.Test;
import org.junit.rules.TemporaryFolder;
import org.junit.runner.RunWith;
import org.robolectric.Robolectric;
import org.robolectric.RobolectricTestRunner;
import org.robolectric.Shadows;
import org.robolectric.annotation.Config;
import org.robolectric.annotation.GraphicsMode;
import org.robolectric.shadows.ShadowContentResolver;
import org.robolectric.shadows.ShadowDialog;
import org.robolectric.util.ReflectionHelpers;

@RunWith(RobolectricTestRunner.class)
@GraphicsMode(GraphicsMode.Mode.NATIVE)
@Config(sdk = 34, qualifiers = "w400dp-h800dp-mdpi", shadows = {
    AIAssistantSessionDrawerTest.OwnedController.class,
    AIAssistantSessionDrawerTest.OwnedImageLoader.class})
public final class SharedMediaSaveMimeTest {
    @Rule public final TemporaryFolder files = new TemporaryFolder();
    private Activity activity;
    private AIAssistantController controller;
    private AIAssistantPanel panel;
    private File workspace;
    private OwnedMediaStore provider;

    @Before public void setup() throws Exception {
        activity = Robolectric.buildActivity(Activity.class).setup().get();
        MaiChatTheme.configure(activity); MaiChatTypography.configure(activity); MarkdownRenderer.initialize(activity);
        controller = new AIAssistantController(activity, "http://owned.invalid");
        File root = new File(activity.getCacheDir(), "owned-source-" + System.nanoTime());
        assertTrue("Source authority requires the owned App container", root.mkdir());
        workspace = new File(root, "Workspace"); assertTrue(workspace.mkdir());
        ReflectionHelpers.setField(controller, "root", root);
        panel = new AIAssistantPanel(activity, controller);
        provider = new OwnedMediaStore(files.newFolder("owned-gallery"));
        ProviderInfo info = new ProviderInfo(); info.authority = "media"; info.exported = true;
        provider.attachInfo(activity, info);
        // Verified against the installed Robolectric4.12.2 public shadow API.
        ShadowContentResolver.registerProviderInternal("media", provider);
    }

    @After public void cleanup() {
        Dialog dialog = ShadowDialog.getLatestDialog(); if (dialog != null) dialog.dismiss();
        if (panel != null) panel.setForeground(false);
        if (controller != null) controller.close();
        if (activity != null) activity.finish();
    }

    @Test public void generatedPngWithExtensionReachesTheOrdinarySaveWorker() throws Exception {
        saveActualGeneratedImage("owned-control.png");
    }

    @Test public void generatedPngWithoutExtensionPreservesItsDeclaredMimeAtMediaStore() throws Exception {
        saveActualGeneratedImage("owned-png-cache");
    }

    private void saveActualGeneratedImage(String filename) throws Exception {
        File source = new File(workspace, filename);
        Bitmap image = Bitmap.createBitmap(3, 2, Bitmap.Config.ARGB_8888); image.eraseColor(Color.BLUE);
        try (FileOutputStream output = new FileOutputStream(source)) {
            assertTrue(image.compress(Bitmap.CompressFormat.PNG, 100, output));
        } finally { image.recycle(); }
        byte[] original = Files.readAllBytes(source.toPath());
        JSONObject artifact = new JSONObject().put("delivery", "current_ai_session").put("type", "image")
            .put("path", filename).put("name", filename).put("mime_type", "image/png").put("caption", "");
        JSONObject part = new JSONObject().put("id", "owned-save-part").put("kind", "tool")
            .put("tool", "agent_send_media").put("state", "completed").put("output", artifact.toString());
        JSONObject message = new JSONObject().put("id", "owned-save-message").put("role", "assistant")
            .put("created", 1000).put("completed", 2000).put("active", false)
            .put("parts", new JSONArray().put(part));
        JSONObject data = new JSONObject().put("sessions", new JSONArray()).put("devices", new JSONArray())
            .put("messages", new JSONArray().put(message));
        // Existing candidate02 test helper invokes actual production publication
        // and display-file metadata preparation on Controller's ordinary worker.
        AIAssistantController.State published = OwnedPresentationState.publish(controller, data, null, "owned-save-session");
        AIAssistantController.DisplayFile prepared = published.displayFiles.get(filename);
        assertNotNull("Actual metadata worker must publish the source path", prepared);
        assertTrue("Actual worker must authorize this regular App-owned file; resolved=" + prepared.path, prepared.regular);
        assertEquals(source.getCanonicalPath(), new File(prepared.path).getCanonicalPath());
        assertEquals(original.length, prepared.bytes);
        panel.onState(published);
        BaseAdapter adapter = ReflectionHelpers.getField(panel, "adapter");
        LinearLayout mounted = new LinearLayout(activity); mounted.setOrientation(LinearLayout.VERTICAL);
        View row = adapter.getView(0, null, mounted); mounted.addView(row); activity.setContentView(mounted);
        mounted.measure(View.MeasureSpec.makeMeasureSpec(400, View.MeasureSpec.EXACTLY),
            View.MeasureSpec.makeMeasureSpec(800, View.MeasureSpec.AT_MOST));
        mounted.layout(0, 0, 400, mounted.getMeasuredHeight());
        assertTrue("The actual common row is attached", row.isAttachedToWindow());
        assertTrue(row instanceof MessageRowView);
        MessagePresentation projected = ReflectionHelpers.getField(row, "value");
        MessagePresentation.Media media = null;
        for (MessagePresentation.Block block : projected.blocks)
            if (block instanceof MessagePresentation.Media) media = (MessagePresentation.Media) block;
        assertNotNull("The real generated-image source adapter must produce media", media);
        assertEquals("image/png", media.mimeType);
        assertNotNull(media.local); assertTrue(media.local.regular);
        assertTrue("Only use a capability actually advertised by the production source", media.actions.contains(MessagePresentation.MediaAction.SAVE));
        View thumbnail = descendant(row, MaiImageThumbnailView.class);
        assertNotNull(thumbnail);
        assertTrue("Open the actual shared image menu", ((View) thumbnail.getParent()).performLongClick());
        Dialog menu = ShadowDialog.getLatestDialog(); assertNotNull(menu);
        TextView save = text(menu.getWindow().getDecorView(), "保存到相册");
        assertNotNull("The actual menu must advertise Save", save); assertTrue(save.isEnabled());
        MessagePresentation.Binding selectedBinding = ReflectionHelpers.getField(row, "binding");
        System.out.println("mime-save-observe before-click current=" + ((MessageRowView) row).actions().current(selectedBinding)
            + " attached=" + row.isAttachedToWindow());
        assertTrue(save.performClick()); // Actual MessageActionMenu -> CreatorRowActions -> read/export.

        long until = System.nanoTime() + TimeUnit.SECONDS.toNanos(5);
        while (provider.published.getCount() != 0 && System.nanoTime() < until) {
            Shadows.shadowOf(Looper.getMainLooper()).idle(); Thread.sleep(10);
        }
        String observation = "current=" + ((MessageRowView) row).actions().current(selectedBinding)
            + " attached=" + row.isAttachedToWindow() + " selected=" + controller.state.selected
            + " provider=" + provider.observation()
            + " toast=" + org.robolectric.shadows.ShadowToast.getTextOfLatestToast();
        System.out.println("mime-save-observe after-wait " + observation);
        assertNotNull("The actual source dispatch must reach MediaStore insert; " + observation, provider.inserted);
        assertEquals("Declared image/png must survive opaque cache filenames; " + observation, "image/png",
            provider.inserted.getAsString(MediaStore.MediaColumns.MIME_TYPE));
        assertEquals("The actual save worker must insert/copy/publish; " + observation, 0, provider.published.getCount());
        assertEquals(1, provider.inserts.get()); assertEquals(0, provider.deletes.get());
        assertEquals("No MediaStore operation on the GUI thread", 0, provider.mainCalls.get());
        assertNotNull(provider.destination);
        assertArrayEquals("The real worker copies the owned original PNG", original, Files.readAllBytes(provider.destination.toPath()));
        assertArrayEquals("Saving never rewrites its source", original, Files.readAllBytes(source.toPath()));
    }

    private static <T extends View> T descendant(View view, Class<T> type) {
        if (type.isInstance(view)) return type.cast(view);
        if (view instanceof ViewGroup) for (int i = 0; i < ((ViewGroup) view).getChildCount(); i++) {
            T result = descendant(((ViewGroup) view).getChildAt(i), type); if (result != null) return result;
        }
        return null;
    }
    private static TextView text(View view, String value) {
        if (view instanceof TextView && value.contentEquals(((TextView) view).getText())) return (TextView) view;
        if (view instanceof ViewGroup) for (int i = 0; i < ((ViewGroup) view).getChildCount(); i++) {
            TextView result = text(((ViewGroup) view).getChildAt(i), value); if (result != null) return result;
        }
        return null;
    }

    // Own only the external platform endpoint. No export/dispatch/predicate is
    // shadowed: real ContentResolver calls and real copied bytes are observed.
    public static final class OwnedMediaStore extends ContentProvider {
        final File directory;
        final boolean useOfficialOutputEndpoint;
        final AtomicInteger inserts = new AtomicInteger(), deletes = new AtomicInteger(), mainCalls = new AtomicInteger();
        final AtomicInteger opens = new AtomicInteger(), updates = new AtomicInteger();
        final java.util.List<String> events = new java.util.concurrent.CopyOnWriteArrayList<>();
        final CountDownLatch published = new CountDownLatch(1);
        final Map<String, File> outputs = new ConcurrentHashMap<>();
        volatile ContentValues inserted;
        volatile File destination;
        OwnedMediaStore(File directory) { this(directory, true); }
        OwnedMediaStore(File directory, boolean useOfficialOutputEndpoint) { this.directory = directory; this.useOfficialOutputEndpoint = useOfficialOutputEndpoint; }
        @Override public boolean onCreate() { return true; }
        private void observeThread() { if (Looper.myLooper() == Looper.getMainLooper()) mainCalls.incrementAndGet(); }
        @Override public Uri insert(Uri collection, ContentValues values) {
            observeThread(); events.add("insert:" + collection); inserted = new ContentValues(values);
            Uri target = ContentUris.withAppendedId(collection, inserts.incrementAndGet());
            destination = new File(directory, "owned-export-" + inserts.get()); outputs.put(target.toString(), destination);
            if (useOfficialOutputEndpoint) {
                try {
                    // Official Robolectric external-provider stream seam only.
                    // Production still writes every byte and performs pending publication.
                    Shadows.shadowOf(getContext().getContentResolver()).registerOutputStream(target, new FileOutputStream(destination));
                    events.add("official-output-endpoint:" + target);
                } catch (java.io.IOException failure) { throw new IllegalStateException("Owned output endpoint failed", failure); }
            }
            return target;
        }
        @Override public ParcelFileDescriptor openFile(Uri uri, String mode) throws FileNotFoundException {
            observeThread(); opens.incrementAndGet(); events.add("openFile:" + mode + ":" + uri); File file = outputs.get(uri.toString());
            if (file == null) throw new FileNotFoundException("Only owned inserted URIs may be written");
            return ParcelFileDescriptor.open(file, ParcelFileDescriptor.MODE_CREATE | ParcelFileDescriptor.MODE_TRUNCATE | ParcelFileDescriptor.MODE_READ_WRITE);
        }
        @Override public int update(Uri uri, ContentValues values, String selection, String[] args) {
            observeThread(); updates.incrementAndGet(); events.add("update:" + values);
            if (outputs.containsKey(uri.toString()) && Integer.valueOf(0).equals(values.getAsInteger(MediaStore.MediaColumns.IS_PENDING))) published.countDown();
            return 1;
        }
        @Override public int delete(Uri uri, String selection, String[] args) {
            observeThread(); events.add("delete:" + uri); deletes.incrementAndGet(); File file = outputs.remove(uri.toString()); if (file != null) file.delete(); return 1;
        }
        String observation() { return "insert=" + inserts.get() + ",open=" + opens.get() + ",update=" + updates.get()
            + ",delete=" + deletes.get() + ",main=" + mainCalls.get() + ",mime="
            + (inserted == null ? "none" : inserted.getAsString(MediaStore.MediaColumns.MIME_TYPE)) + ",events=" + events; }
        @Override public String getType(Uri uri) { return inserted == null ? null : inserted.getAsString(MediaStore.MediaColumns.MIME_TYPE); }
        @Override public Cursor query(Uri uri, String[] projection, String selection, String[] args, String order) { return null; }
    }
}

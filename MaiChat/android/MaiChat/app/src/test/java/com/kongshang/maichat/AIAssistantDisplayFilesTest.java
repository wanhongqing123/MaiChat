// Actual controller worker/publication and history binding; only path I/O and native startup are owned seams.
package com.kongshang.maichat;

import static org.junit.Assert.*;

import android.app.Activity;
import android.os.Handler;
import android.os.Looper;
import android.view.View;
import java.io.File;
import java.util.Map;
import java.util.concurrent.CompletableFuture;
import java.util.concurrent.TimeUnit;
import java.util.concurrent.atomic.AtomicInteger;
import org.json.JSONArray;
import org.json.JSONObject;
import org.junit.After;
import org.junit.Before;
import org.junit.Test;
import org.junit.runner.RunWith;
import org.robolectric.Robolectric;
import org.robolectric.RobolectricTestRunner;
import org.robolectric.Shadows;
import org.robolectric.annotation.Config;
import org.robolectric.annotation.Implementation;
import org.robolectric.annotation.Implements;
import org.robolectric.util.ReflectionHelpers;

@RunWith(RobolectricTestRunner.class)
@Config(sdk = 34, shadows = {AIAssistantDisplayFilesTest.OwnedController.class,
    AIAssistantSessionDrawerTest.OwnedImageLoader.class})
public final class AIAssistantDisplayFilesTest {
    private Activity activity;
    private AIAssistantController controller;
    private AIAssistantPanel panel;
    private JSONObject nativeSnapshot;

    @Before public void setup() throws Exception {
        activity = Robolectric.buildActivity(Activity.class).setup().get();
        OwnedController.resolutions.set(0);
        OwnedController.source = File.createTempFile("owned-display-file-", ".png", activity.getCacheDir());
        java.nio.file.Files.write(OwnedController.source.toPath(), new byte[]{1, 2, 3, 4});
        controller = new AIAssistantController(activity, "http://owned.invalid");
        nativeSnapshot = new JSONObject().put("sessions", new JSONArray()).put("devices", new JSONArray())
            .put("messages", new JSONArray().put(new JSONObject().put("id", "owned-message")
                .put("role", "user").put("created", 1).put("parts", new JSONArray()
                    .put(new JSONObject().put("id", "owned-text").put("kind", "text").put("text", "Owned caption"))
                    .put(new JSONObject().put("id", "owned-image").put("kind", "image").put("path", "owned.png")))));
    }

    @After public void close() {
        if (panel != null) panel.setForeground(false);
        if (controller != null) controller.close();
        if (OwnedController.source != null) assertTrue(OwnedController.source.delete());
        activity.finish();
    }

    @Test public void publicationPreparesAnImmutableFileProjectionWithoutChangingNativeParts() throws Exception {
        String original = nativeSnapshot.toString();
        publish(nativeSnapshot, null);
        Map<?, ?> files = displayFiles();
        assertEquals(1, OwnedController.resolutions.get());
        assertTrue(files.containsKey("owned.png"));
        Object file = files.get("owned.png");
        assertEquals(OwnedController.source.getPath(), ReflectionHelpers.getField(file, "path"));
        assertEquals(Boolean.TRUE, ReflectionHelpers.getField(file, "regular"));
        assertEquals(Long.valueOf(4), ReflectionHelpers.getField(file, "bytes"));
        assertEquals("Native/persistent/model message JSON must stay exactly unchanged", original, nativeSnapshot.toString());
        assertFalse(controller.state.data.has("displayFiles"));
        assertFalse(controller.state.data.getJSONArray("messages").getJSONObject(0).getJSONArray("parts")
            .getJSONObject(1).has("_displayFile"));
        try {
            @SuppressWarnings("unchecked") Map<Object, Object> mutable = (Map<Object, Object>) files;
            mutable.put("unexpected", file);
            fail("The UI projection must be immutable after publication");
        } catch (UnsupportedOperationException expected) { }
    }

    @Test public void bindingHistoricalMediaDoesNotResolveOrStatItsPathOnTheUiThread() throws Exception {
        publish(nativeSnapshot, null);
        int readsBeforeBinding = OwnedController.resolutions.get();
        panel = new AIAssistantPanel(activity, controller);
        panel.onState(controller.state);
        activity.setContentView(panel);
        for (int pass = 0; pass < 3; pass++) {
            Shadows.shadowOf(Looper.getMainLooper()).idle();
            panel.measure(View.MeasureSpec.makeMeasureSpec(400, View.MeasureSpec.EXACTLY),
                View.MeasureSpec.makeMeasureSpec(800, View.MeasureSpec.EXACTLY));
            panel.layout(0, 0, 400, 800);
        }
        assertEquals("Binding must use worker-prepared file availability, never repeat path I/O",
            readsBeforeBinding, OwnedController.resolutions.get());
    }

    @Test public void remoteFileHintsCannotAuthorizeAnAndroidPathOrSurviveTheUiProjection() throws Exception {
        JSONObject remote = new JSONObject().put("id", "owned-session").put("device_slot", "owned-desktop")
            .put("login_session_id", "owned-login").put("online", true);
        nativeSnapshot.put("displayFiles", new JSONObject().put("owned.png", new JSONObject()
            .put("path", OwnedController.source.getPath()).put("regular", true).put("bytes", 4)));
        nativeSnapshot.getJSONArray("messages").getJSONObject(0).getJSONArray("parts").getJSONObject(1)
            .put("_displayFile", new JSONObject().put("path", OwnedController.source.getPath()).put("regular", true));
        String original = nativeSnapshot.toString();
        publish(nativeSnapshot, remote);
        assertEquals("Remote filesystem metadata is not a local file-read authority", 0, OwnedController.resolutions.get());
        assertFalse("Untrusted incoming hints must be removed from the detached UI snapshot", controller.state.data.has("displayFiles"));
        assertTrue(displayFiles().isEmpty());
        assertFalse(controller.state.data.getJSONArray("messages").getJSONObject(0).getJSONArray("parts")
            .getJSONObject(1).has("_displayFile"));
        assertEquals("Sanitization must not mutate the transport/native source object", original, nativeSnapshot.toString());
    }

    private Map<?, ?> displayFiles() {
        try { return ReflectionHelpers.getField(controller.state, "displayFiles"); }
        catch (RuntimeException absent) {
            fail("Published history must supply an immutable worker-prepared file projection");
            return null;
        }
    }
    private void publish(JSONObject source, JSONObject remote) throws Exception {
        Handler worker = ReflectionHelpers.getField(controller, "worker");
        CompletableFuture<Void> finished = new CompletableFuture<>();
        worker.post(() -> {
            try {
                ReflectionHelpers.setField(controller, "selected", "owned-session");
                ReflectionHelpers.setField(controller, "data", remote == null ? source : new JSONObject());
                ReflectionHelpers.setField(controller, "remoteData", remote == null ? new JSONObject() : source);
                ReflectionHelpers.setField(controller, "selectedRemote", remote);
                ReflectionHelpers.callInstanceMethod(controller, "publishState");
                finished.complete(null);
            } catch (Throwable error) { finished.completeExceptionally(error); }
        });
        finished.get(3, TimeUnit.SECONDS);
        Shadows.shadowOf(Looper.getMainLooper()).idle();
    }

    @Implements(value = AIAssistantController.class, isInAndroidSdk = false)
    public static final class OwnedController {
        static File source;
        static final AtomicInteger resolutions = new AtomicInteger();
        @Implementation protected void initialize() { }
        @Implementation protected void setListener(AIAssistantController.Listener listener) { }
        @Implementation protected void clearListener(AIAssistantController.Listener listener) { }
        @Implementation protected boolean modelSettingsReady() { return true; }
        @Implementation protected File workspaceFile(String path) {
            resolutions.incrementAndGet();
            assertNotSame("A history row must never resolve/stat its path on the UI thread",
                Looper.getMainLooper(), Looper.myLooper());
            return "owned.png".equals(path) ? source : null;
        }
    }
}

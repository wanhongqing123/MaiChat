// Owned ordinary-player gesture regression. No account, model request or real Cloud data.
package com.kongshang.maichat.tools;

import static org.junit.Assert.*;

import android.app.Activity;
import android.app.Instrumentation;
import android.content.Context;
import android.content.Intent;
import android.graphics.Bitmap;
import android.graphics.Color;
import android.os.SystemClock;
import android.util.Log;
import android.view.MotionEvent;
import android.widget.SeekBar;
import android.widget.TextView;
import android.view.TextureView;
import androidx.test.ext.junit.runners.AndroidJUnit4;
import androidx.test.platform.app.InstrumentationRegistry;
import com.kongshang.maichat.MainActivity;
import com.kongshang.maichat.MaiFfplayVideoView;
import java.io.File;
import java.io.FileOutputStream;
import java.io.InputStream;
import java.lang.reflect.Field;
import java.lang.reflect.Method;
import java.util.concurrent.atomic.AtomicReference;
import org.junit.Test;
import org.junit.runner.RunWith;

@RunWith(AndroidJUnit4.class)
public final class MaiVideoScrubInstrumentedTest {
    private final Instrumentation instrumentation = InstrumentationRegistry.getInstrumentation();

    @Test public void pausedDragShowsDecodedFrameBeforeRelease() throws Exception { exercise(true); }
    @Test public void playingDragAndReverseRetainPlaybackState() throws Exception { exercise(false); }
    @Test public void pausedReverseWaitsForMatchingDecodedFrameBeforeRelease() throws Exception { exercise(true, true); }
    @Test public void playingReverseWaitsForMatchingDecodedFrameBeforeRelease() throws Exception { exercise(false, true); }

    @Test public void cancelDropsDeferredTargetAndOldFingerCannotSeekReplacement() throws Exception {
        Context context = instrumentation.getTargetContext();
        Activity activity = instrumentation.startActivitySync(new Intent(context, MainActivity.class)
            .addFlags(Intent.FLAG_ACTIVITY_NEW_TASK));
        File first = ownedClip(context, "cancel"), replacement = ownedClip(context, "replacement");
        SeekBar bar = null;
        long down = 0;
        try {
            instrumentation.runOnMainSync(() -> assertTrue(((MainActivity) activity)
                .openAgentVideo(first.getAbsolutePath(), 0)));
            MaiFfplayVideoView player = awaitPlayer(activity, first.getAbsolutePath());
            instrumentation.runOnMainSync(() -> assertTrue(player.command("pause")));
            long deadline = SystemClock.uptimeMillis() + 3000;
            while (status(player)[3] != 1 && SystemClock.uptimeMillis() < deadline) SystemClock.sleep(20);
            assertEquals(1, status(player)[3]);
            final SeekBar heldBar = field(player, "seekBar", SeekBar.class);
            bar = heldBar;
            final long duration = status(player)[1], firstDown = SystemClock.uptimeMillis();
            down = firstDown;
            final int[] previewProgress = new int[1];
            final Object controller = field(player, "scrubber", Object.class);
            instrumentation.runOnMainSync(() -> {
                dispatchTouch(heldBar, firstDown, MotionEvent.ACTION_DOWN,
                    heldBar.getProgress() / (float) heldBar.getMax());
                previewProgress[0] = dispatchTouch(heldBar, firstDown, MotionEvent.ACTION_MOVE, 0.25f);
                dispatchTouch(heldBar, firstDown, MotionEvent.ACTION_MOVE, 0.9f);
                try {
                    assertTrue("fixture must leave the newer preview deferred",
                        field(controller, "pending", Boolean.class));
                } catch (Exception error) { throw new AssertionError(error); }
                dispatchTouch(heldBar, firstDown, MotionEvent.ACTION_CANCEL, 0.9f);
                assertFalse(heldBar.isPressed());
            });
            down = 0;
            long acceptedTarget = targetFromProgress(heldBar, duration, previewProgress[0]);
            assertTrue(awaitPosition(player, acceptedTarget, true, 2500));
            SystemClock.sleep(350); // A canceled 150ms preview must not submit later.
            assertTrue("cancel must not commit the newer queued target",
                Math.abs(status(player)[0] - acceptedTarget) <= 250000);
            captureMatchingFrame(context, player, heldBar, acceptedTarget, true, Color.RED,
                "scrub-canceled-preview.png", false);

            long oldGeneration = field(player, "playbackGeneration", Long.class);
            final long replacementDown = SystemClock.uptimeMillis();
            down = replacementDown;
            instrumentation.runOnMainSync(() -> {
                dispatchTouch(heldBar, replacementDown, MotionEvent.ACTION_DOWN,
                    heldBar.getProgress() / (float) heldBar.getMax());
                dispatchTouch(heldBar, replacementDown, MotionEvent.ACTION_MOVE, 0.6f);
                dispatchTouch(heldBar, replacementDown, MotionEvent.ACTION_MOVE, 0.9f);
                player.setVideoPath(replacement.getAbsolutePath(), 0);
            });
            assertSame(player, awaitPlayer(activity, replacement.getAbsolutePath()));
            // Native handles are pointers and an allocator may reuse their address.
            assertTrue(field(player, "playbackHandle", Long.class) != 0);
            assertTrue(field(player, "playbackGeneration", Long.class) > oldGeneration);
            instrumentation.runOnMainSync(() -> assertTrue(player.command("pause")));
            deadline = SystemClock.uptimeMillis() + 3000;
            while (status(player)[3] != 1 && SystemClock.uptimeMillis() < deadline) SystemClock.sleep(20);
            assertEquals(1, status(player)[3]);
            touch(heldBar, replacementDown, MotionEvent.ACTION_MOVE, 0.95f);
            touch(heldBar, replacementDown, MotionEvent.ACTION_UP, 0.95f);
            down = 0;
            SystemClock.sleep(350);
            long[] finalState = status(player);
            assertTrue("old finger/callback must not seek the replacement clip", finalState[0] < 1_000_000);
            assertEquals(1, finalState[3]);
            assertEquals(0, finalState[5]);
            assertSame(player, MaiFfplayVideoView.activeView());
            assertEquals(replacement.getAbsolutePath(), player.currentVideoPath());
            capture(context, "scrub-replacement-old-finger.png");
            Log.i("MAICHAT_SCRUB_TEST", "cancelAndReplacementGuard=true native="
                + java.util.Arrays.toString(finalState));
        } finally {
            if (bar != null && down != 0) touch(bar, down, MotionEvent.ACTION_CANCEL, 0.95f);
            instrumentation.runOnMainSync(() -> {
                ((MainActivity) activity).commandAgentVideo("close", 0, 0, 0);
                activity.finish();
            });
            instrumentation.waitForIdleSync();
            long deadline = SystemClock.uptimeMillis() + 5000;
            while (!activity.isDestroyed() && SystemClock.uptimeMillis() < deadline) SystemClock.sleep(20);
            first.delete(); replacement.delete();
        }
    }

    private File ownedClip(Context context, String suffix) throws Exception {
        File clip = new File(context.getCacheDir(), "owned-scrub-" + suffix + "-" + java.util.UUID.randomUUID() + ".mp4");
        try (InputStream input = instrumentation.getContext().getAssets().open("scrub-marker-sample.mp4");
             FileOutputStream output = new FileOutputStream(clip)) {
            byte[] bytes = new byte[8192]; int count;
            while ((count = input.read(bytes)) >= 0) output.write(bytes, 0, count);
        }
        return clip;
    }

    private MaiFfplayVideoView awaitPlayer(Activity activity, String expectedPath) throws Exception {
        long deadline = SystemClock.uptimeMillis() + 15000;
        MaiFfplayVideoView player;
        do {
            player = MaiFfplayVideoView.activeView();
            if (player != null && expectedPath.equals(player.currentVideoPath())
                    && player.hasPresentedFrame() && status(player)[1] > 0) return player;
            SystemClock.sleep(30);
        } while (SystemClock.uptimeMillis() < deadline);
        instrumentation.runOnMainSync(() -> {
            try {
                android.app.Dialog dialog = field(activity, "videoDialog", android.app.Dialog.class);
                MaiFfplayVideoView owned = dialog == null || dialog.getWindow() == null ? null
                    : findPlayer(dialog.getWindow().getDecorView());
                Log.i("MAICHAT_SCRUB_TEST", "openTimeout hostFinishing=" + activity.isFinishing()
                    + " hostDestroyed=" + activity.isDestroyed() + " dialogShowing="
                    + (dialog != null && dialog.isShowing()) + " playerView=" + (owned != null)
                    + " surfaceReady=" + (owned != null && field(owned, "surface", TextureView.class).isAvailable())
                    + " nativeHandle=" + (owned != null && field(owned, "playbackHandle", Long.class) != 0)
                    + " error=" + (owned == null ? "none" : field(owned, "errorLabel", TextView.class).getText()));
            } catch (Exception error) { throw new AssertionError(error); }
        });
        fail("ordinary Graphics player must open and present the owned requested clip");
        return null;
    }

    private static MaiFfplayVideoView findPlayer(android.view.View view) {
        if (view instanceof MaiFfplayVideoView) return (MaiFfplayVideoView) view;
        if (view instanceof android.view.ViewGroup) {
            android.view.ViewGroup group = (android.view.ViewGroup) view;
            for (int index = 0; index < group.getChildCount(); index++) {
                MaiFfplayVideoView found = findPlayer(group.getChildAt(index));
                if (found != null) return found;
            }
        }
        return null;
    }

    private void exercise(boolean paused) throws Exception { exercise(paused, false); }
    private void exercise(boolean paused, boolean marker) throws Exception {
        Context context = instrumentation.getTargetContext();
        Activity activity = instrumentation.startActivitySync(new Intent(context, MainActivity.class)
            .addFlags(Intent.FLAG_ACTIVITY_NEW_TASK));
        File clip = new File(context.getCacheDir(), "owned-scrub-" + java.util.UUID.randomUUID() + ".mp4");
        try {
            try (InputStream input = instrumentation.getContext().getAssets().open(marker ? "scrub-marker-sample.mp4" : "scrub-sample.mp4");
                 FileOutputStream output = new FileOutputStream(clip)) {
                byte[] bytes = new byte[8192]; int count;
                while ((count = input.read(bytes)) >= 0) output.write(bytes, 0, count);
            }
            instrumentation.runOnMainSync(() -> assertTrue(((MainActivity) activity)
                .openAgentVideo(clip.getAbsolutePath(), 0)));
            assertOpenedPlayerScrub(activity, clip.getAbsolutePath(), paused, marker, "");
        } finally {
            instrumentation.runOnMainSync(() -> {
                ((MainActivity) activity).commandAgentVideo("close", 0, 0, 0);
                activity.finish();
            });
            // Finish is asynchronous. Settle this owned host before a following
            // test creates another ordinary player or native Graphics surface.
            instrumentation.waitForIdleSync();
            long deadline = SystemClock.uptimeMillis() + 5000;
            while (!activity.isDestroyed() && SystemClock.uptimeMillis() < deadline)
                SystemClock.sleep(20);
            clip.delete();
        }
    }

    // Shared by local-file and owned local-TLS Cloud cases: the caller opens
    // the ordinary player, while these assertions retain real SeekBar/JNI/pixels.
    public void assertOpenedPlayerScrub(Activity activity, String expectedPath,
            boolean paused, boolean marker, String prefix) throws Exception {
        Context context = instrumentation.getTargetContext();
        SeekBar bar = null;
        long down = 0;
        try {
            MaiFfplayVideoView player = awaitPlayer(activity, expectedPath);
            assertTrue("owned dynamic source must present", player.hasPresentedFrame());
            final MaiFfplayVideoView active = player;
            long deadline;
            if (paused) {
                instrumentation.runOnMainSync(() -> assertTrue(active.command("pause")));
                deadline = SystemClock.uptimeMillis() + 3000;
                while (status(active)[3] != 1 && SystemClock.uptimeMillis() < deadline) SystemClock.sleep(20);
            }
            assertEquals(paused ? 1 : 0, status(active)[3]);
            bar = field(active, "seekBar", SeekBar.class);
            assertTrue(bar.getWidth() > 50);
            long beforeFrame = fingerprint(snapshot(active));
            down = SystemClock.uptimeMillis();
            touch(bar, down, MotionEvent.ACTION_DOWN, 0.03f);
            touch(bar, down, MotionEvent.ACTION_MOVE, 0.75f);
            // AbsSeekBar retains the thumb's DOWN offset. A DOWN 3% to the
            // right of a zero-position thumb followed by a MOVE to 75% yields
            // 72%, not 75%. The real native control's progress is the contract.
            long duration = status(active)[1];
            long target = targetFromBar(bar, duration);
            assertTrue("held gesture must request a forward preview", target > duration / 2);
            assertHeldTime(active, target, duration);
            boolean reached = awaitPosition(active, target, paused, 1800);
            long afterFrame = fingerprint(snapshot(active));
            Log.i("MAICHAT_SCRUB_TEST", "held=true paused=" + paused + " targetUs=" + target
                + " actualUs=" + status(active)[0] + " barProgress=" + progress(bar)
                + " decodedFrameChanged=" + (beforeFrame != afterFrame));
            if (marker) captureMatchingFrame(context, active, bar, target, paused, Color.YELLOW,
                paused ? prefix + "scrub-marker-paused-held.png" : prefix + "scrub-marker-playing-held.png", true);
            else capture(context, paused ? prefix + "scrub-paused-held.png" : prefix + "scrub-playing-held.png");
            assertTrue("actual decoded position must reach finger target BEFORE UP", reached);
            assertTrue("TextureView frame must change BEFORE UP, not only its time label", beforeFrame != afterFrame);
            assertHeldTime(active, target, duration);
            assertEquals(paused ? 1 : 0, status(active)[3]);

            // One held gesture reverses rapidly; obsolete forward targets must not win later.
            touch(bar, down, MotionEvent.ACTION_MOVE, 0.9f);
            touch(bar, down, MotionEvent.ACTION_MOVE, 0.25f);
            long reverseTarget = targetFromBar(bar, duration);
            assertTrue("reverse gesture must replace the forward target", reverseTarget < duration / 2);
            assertTrue("latest reverse target wins while held", awaitPosition(active,
                reverseTarget, paused, 1800));
            assertHeldTime(active, reverseTarget, duration);
            assertEquals(paused ? 1 : 0, status(active)[3]);
            if (marker) captureMatchingFrame(context, active, bar, reverseTarget, paused, Color.RED,
                paused ? prefix + "scrub-marker-paused-reversed.png" : prefix + "scrub-marker-playing-reversed.png", true);
            else capture(context, paused ? prefix + "scrub-paused-reversed.png" : prefix + "scrub-playing-reversed.png");
            float finalFraction = marker ? 0.5f : 0.6f;
            touch(bar, down, MotionEvent.ACTION_MOVE, finalFraction);
            // Capture the progress inside UP dispatch, before an ordinary
            // post-release clock poll can advance a playing SeekBar again.
            int releasedProgress = touch(bar, down, MotionEvent.ACTION_UP, finalFraction);
            long finalTarget = targetFromProgress(bar, duration, releasedProgress);
            down = 0;
            assertTrue("release commits the final exact target", awaitPosition(active,
                finalTarget, paused, 2500));
            assertEquals(paused ? 1 : 0, status(active)[3]);
            if (marker) captureMatchingFrame(context, active, bar, finalTarget, paused, Color.GREEN,
                paused ? prefix + "scrub-marker-paused-final.png" : prefix + "scrub-marker-playing-final.png", false);
            assertSame(active, MaiFfplayVideoView.activeView());
            assertEquals(expectedPath, active.currentVideoPath());
        } finally {
            if (bar != null && down != 0) touch(bar, down, MotionEvent.ACTION_CANCEL, 0.6f);
        }
    }

    private int progress(SeekBar bar) {
        java.util.concurrent.atomic.AtomicInteger value = new java.util.concurrent.atomic.AtomicInteger();
        instrumentation.runOnMainSync(() -> value.set(bar.getProgress()));
        return value.get();
    }

    private long targetFromBar(SeekBar bar, long duration) {
        return targetFromProgress(bar, duration, progress(bar));
    }

    private long targetFromProgress(SeekBar bar, long duration, int progress) {
        java.util.concurrent.atomic.AtomicLong target = new java.util.concurrent.atomic.AtomicLong();
        instrumentation.runOnMainSync(() -> target.set(Math.round(duration *
            (progress - bar.getMin()) / (double) (bar.getMax() - bar.getMin()))));
        return target.get();
    }

    private void assertHeldTime(MaiFfplayVideoView player, long target, long duration) throws Exception {
        TextView time = field(player, "timeLabel", TextView.class);
        AtomicReference<String> actual = new AtomicReference<>();
        instrumentation.runOnMainSync(() -> actual.set(time.getText().toString()));
        assertEquals("held time follows the control's current target, not the decoder clock",
            timestamp(target) + " / " + timestamp(duration), actual.get());
    }

    private static String timestamp(long microseconds) {
        long seconds = Math.max(0, microseconds / 1_000_000);
        return String.format(java.util.Locale.US, "%d:%02d", seconds / 60, seconds % 60);
    }

    private int touch(SeekBar bar, long down, int action, float fraction) {
        java.util.concurrent.atomic.AtomicInteger progress = new java.util.concurrent.atomic.AtomicInteger();
        instrumentation.runOnMainSync(() -> progress.set(dispatchTouch(bar, down, action, fraction)));
        return progress.get();
    }

    private int dispatchTouch(SeekBar bar, long down, int action, float fraction) {
        float x = bar.getPaddingLeft() + fraction * (bar.getWidth() - bar.getPaddingLeft() - bar.getPaddingRight());
        MotionEvent event = MotionEvent.obtain(down, SystemClock.uptimeMillis(), action, x, bar.getHeight() / 2f, 0);
        try {
            assertTrue("ordinary SeekBar handles the gesture", bar.dispatchTouchEvent(event));
            return bar.getProgress();
        } finally { event.recycle(); }
    }

    private boolean awaitPosition(MaiFfplayVideoView player, long expected, boolean paused, long timeout) throws Exception {
        long deadline = SystemClock.uptimeMillis() + timeout;
        while (SystemClock.uptimeMillis() < deadline) {
            long[] value = status(player);
            long tolerance = paused ? 250000 : 650000;
            if (Math.abs(value[0] - expected) <= tolerance && value[3] == (paused ? 1 : 0)
                    && (value.length < 7 || value[5] == 0)) {
                SystemClock.sleep(80); // Let the actual TextureView consume the decoded frame.
                return true;
            }
            SystemClock.sleep(20);
        }
        return false;
    }

    // The source has a large color marker: red1..3s, green3..5s, yellow5..7s,
    // magenta7..8s. This independently rejects the observed stale7.32s frame
    // after the native clock already reports2s. Check BOTH texture and composed screen.
    private void captureMatchingFrame(Context context, MaiFfplayVideoView player, SeekBar bar,
            long target, boolean paused, int expected, String name, boolean held) throws Exception {
        long deadline = SystemClock.uptimeMillis() + 3500;
        int textureColor = 0, screenColor = 0;
        long lastProbe = 0;
        long[] lastState = new long[0];
        while (SystemClock.uptimeMillis() < deadline) {
            long[] value = status(player);
            lastState = value;
            if (SystemClock.uptimeMillis() - lastProbe > 250) {
                lastProbe = SystemClock.uptimeMillis();
                Bitmap probe = snapshot(player);
                int[] pixel = markerPoint(probe.getWidth(), probe.getHeight());
                int color = probe.getPixel(pixel[0], pixel[1]); probe.recycle();
                Log.i("MAICHAT_SCRUB_TEST", "frameProbe held=" + held + " paused=" + paused
                    + " targetUs=" + target + " native=" + java.util.Arrays.toString(value)
                    + " textureRgb=" + Integer.toHexString(color));
            }
            if (value.length < 7 || value[5] != 0 || value[3] != (paused ? 1 : 0)
                    || Math.abs(value[0] - target) > (paused ? 250000 : 650000)) {
                SystemClock.sleep(30); continue;
            }
            if (held) assertTrue("the finger must remain held until corresponding frame is visible", bar.isPressed());
            Bitmap texture = snapshot(player);
            int[] point = markerPoint(texture.getWidth(), texture.getHeight());
            textureColor = texture.getPixel(point[0], point[1]); texture.recycle();
            if (!sameMarker(textureColor, expected)) { SystemClock.sleep(30); continue; }
            TextureView surface = field(player, "surface", TextureView.class);
            int[] origin = new int[2]; instrumentation.runOnMainSync(() -> surface.getLocationOnScreen(origin));
            Bitmap screen = instrumentation.getUiAutomation().takeScreenshot(); assertNotNull(screen);
            try {
                int x = origin[0] + point[0], y = origin[1] + point[1];
                assertTrue(x >= 0 && y >= 0 && x < screen.getWidth() && y < screen.getHeight());
                screenColor = screen.getPixel(x, y);
                if (!sameMarker(screenColor, expected)) { SystemClock.sleep(30); continue; }
                try (FileOutputStream output = new FileOutputStream(new File(context.getExternalFilesDir(null), name))) {
                    assertTrue(screen.compress(Bitmap.CompressFormat.PNG, 100, output));
                }
                Log.i("MAICHAT_SCRUB_TEST", "matchingDecodedFrame=true held=" + held + " paused=" + paused
                    + " targetUs=" + target + " actualUs=" + value[0] + " seeking=" + value[5]
                    + " textureRgb=" + Integer.toHexString(textureColor) + " screenRgb=" + Integer.toHexString(screenColor));
                return;
            } finally { screen.recycle(); }
        }
        fail("corresponding decoded marker frame must be visible before release; targetUs=" + target
            + " native=" + java.util.Arrays.toString(lastState)
            + " texture=" + Integer.toHexString(textureColor) + " screen=" + Integer.toHexString(screenColor));
    }

    private static int[] markerPoint(int width, int height) {
        float scale = Math.min(width / 320f, height / 180f);
        return new int[]{Math.round((width - 320 * scale) / 2 + 60 * scale), height / 2};
    }
    private static boolean sameMarker(int actual, int expected) {
        return Math.abs(Color.red(actual) - Color.red(expected)) < 65
            && Math.abs(Color.green(actual) - Color.green(expected)) < 65
            && Math.abs(Color.blue(actual) - Color.blue(expected)) < 65;
    }

    private static long[] status(MaiFfplayVideoView player) throws Exception {
        Field field = MaiFfplayVideoView.class.getDeclaredField("playbackHandle"); field.setAccessible(true);
        Method method = MaiFfplayVideoView.class.getDeclaredMethod("nativePlaybackStatus", long.class);
        method.setAccessible(true); long[] value = (long[]) method.invoke(null, field.getLong(player));
        return value == null ? new long[5] : value;
    }

    private static <T> T field(Object object, String name, Class<T> type) throws Exception {
        Field field = object.getClass().getDeclaredField(name); field.setAccessible(true); return type.cast(field.get(object));
    }

    private Bitmap snapshot(MaiFfplayVideoView player) {
        AtomicReference<Bitmap> image = new AtomicReference<>();
        instrumentation.runOnMainSync(() -> image.set(player.snapshot()));
        assertNotNull("native texture has real pixels", image.get()); return image.get();
    }

    private static long fingerprint(Bitmap image) {
        try {
            long hash = 1;
            for (int y = 0; y < image.getHeight(); y += 8)
                for (int x = 0; x < image.getWidth(); x += 8) hash = hash * 31 + image.getPixel(x, y);
            return hash;
        } finally { image.recycle(); }
    }

    private void capture(Context context, String name) throws Exception {
        Bitmap image = instrumentation.getUiAutomation().takeScreenshot(); assertNotNull(image);
        try (FileOutputStream output = new FileOutputStream(new File(context.getExternalFilesDir(null), name))) {
            assertTrue(image.compress(Bitmap.CompressFormat.PNG, 100, output));
        } finally { image.recycle(); }
    }
}

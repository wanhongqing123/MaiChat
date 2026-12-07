// Verifies the production image preview's composed pixels, including the area outside the image.
// Uses an app-local synthetic image and never sends messages or changes account data or drafts.
package com.kongshang.maichat;

import static org.junit.Assert.assertNotNull;
import static org.junit.Assert.assertEquals;
import static org.junit.Assert.assertSame;
import static org.junit.Assert.assertTrue;

import android.app.Instrumentation;
import android.app.UiAutomation;
import android.content.Context;
import android.content.Intent;
import android.graphics.Bitmap;
import android.graphics.Color;
import android.graphics.Rect;
import android.graphics.RectF;
import android.os.Bundle;
import android.os.SystemClock;
import android.view.KeyEvent;
import android.view.View;
import android.view.ViewGroup;
import android.view.accessibility.AccessibilityNodeInfo;
import android.widget.FrameLayout;
import android.widget.ImageView;
import android.widget.LinearLayout;
import androidx.test.ext.junit.runners.AndroidJUnit4;
import androidx.test.platform.app.InstrumentationRegistry;
import java.io.File;
import java.io.FileOutputStream;
import java.lang.reflect.Field;
import java.lang.reflect.Method;
import java.util.concurrent.atomic.AtomicReference;
import org.junit.Test;
import org.junit.runner.RunWith;

@RunWith(AndroidJUnit4.class)
public final class MaiImagePreviewBackgroundInstrumentedTest {
    private static final String PREVIEW_DESCRIPTION = "图片预览，单击关闭，双击缩放";

    @Test public void isolatedProductionThumbnailCapturesItsFrameAndReturnsToTheSameRow() throws Exception {
        // This test mounts an owned surface over the Activity. Never allow it to
        // cover a real account's page or invoke its preview listener in production.
        assertTrue("Thumbnail transition acceptance requires the isolated application ID",
            BuildConfig.APPLICATION_ID.endsWith(".isolated"));
        Instrumentation instrumentation = InstrumentationRegistry.getInstrumentation();
        Context target = instrumentation.getTargetContext();
        assertEquals(BuildConfig.APPLICATION_ID, target.getPackageName());
        File source = File.createTempFile("owned-image-preview-origin-", ".png", target.getCacheDir());
        MainActivity activity = null;
        Bitmap capture = null;
        AtomicReference<LinearLayout> surface = new AtomicReference<>();
        AtomicReference<View> row = new AtomicReference<>();
        AtomicReference<ImageView> thumbnail = new AtomicReference<>();
        try {
            Bitmap marker = Bitmap.createBitmap(120, 120, Bitmap.Config.ARGB_8888);
            marker.eraseColor(Color.WHITE);
            for (int y = 48; y < 72; y++) {
                for (int x = 48; x < 72; x++) marker.setPixel(x, y, Color.MAGENTA);
            }
            try (FileOutputStream output = new FileOutputStream(source)) {
                assertTrue("Write the owned opaque thumbnail image",
                    marker.compress(Bitmap.CompressFormat.PNG, 100, output));
            } finally {
                marker.recycle();
            }
            activity = (MainActivity) instrumentation.startActivitySync(new Intent(target, MainActivity.class)
                .addFlags(Intent.FLAG_ACTIVITY_NEW_TASK));
            instrumentation.waitForIdleSync();
            MainActivity host = activity;
            awaitStableHost(instrumentation, host);
            instrumentation.runOnMainSync(() -> {
                try {
                    LinearLayout owned = new LinearLayout(host);
                    owned.setOrientation(LinearLayout.VERTICAL);
                    owned.setBackgroundColor(Color.WHITE);
                    float density = host.getResources().getDisplayMetrics().density;
                    owned.setPadding(Math.round(12 * density), Math.round(48 * density),
                        Math.round(12 * density), Math.round(12 * density));
                    RemoteIMMessage message = new RemoteIMMessage("owned-preview-peer", "owned-preview-owner", "",
                        RemoteIMMessage.Direction.INCOMING, RemoteIMMessage.Status.RECEIVED, 1796160000000L,
                        new RemoteIMImageAttachment(source.getAbsolutePath(), 120, 120, source.length()), null);
                    Method factory = MainActivity.class.getDeclaredMethod("messageBubble", RemoteIMMessage.class,
                        RemoteIMContact.class, RemoteIMApprovalDisplayPolicy.State.class);
                    factory.setAccessible(true);
                    View productionRow = (View) factory.invoke(host, message, null,
                        RemoteIMApprovalDisplayPolicy.State.AVAILABLE);
                    owned.addView(productionRow, new LinearLayout.LayoutParams(-1, -2));
                    // Mount the real production row without inserting a message,
                    // selecting a peer, or changing any session/history storage.
                    FrameLayout content = host.findViewById(android.R.id.content);
                    content.addView(owned, new FrameLayout.LayoutParams(-1, -1));
                    surface.set(owned);
                    row.set(productionRow);
                    thumbnail.set(findThumbnail(productionRow));
                    assertNotNull("The production image branch owns a real thumbnail", thumbnail.get());
                } catch (ReflectiveOperationException error) {
                    throw new AssertionError("Mount the production image message row", error);
                }
            });
            RectF before = new RectF();
            capture = awaitSourceScreenshot(instrumentation, thumbnail.get(), before);
            reportTransitionScreenshot(instrumentation, target, capture, "before");
            capture.recycle();
            capture = null;
            instrumentation.runOnMainSync(() -> {
                try {
                    RectF displayed = MaiImagePreviewTransition.sourceFrame(thumbnail.get(), null);
                    assertNotNull("The clicked thumbnail is attached and visibly laid out", displayed);
                    assertTrue("Invoke the production thumbnail click listener", thumbnail.get().performClick());
                    Field originField = MainActivity.class.getDeclaredField("galleryImageOrigin");
                    originField.setAccessible(true);
                    Object origin = originField.get(host);
                    assertNotNull("The production click captures an image return origin", origin);
                    Field frameField = MaiImagePreviewOrigin.class.getDeclaredField("screenFrame");
                    frameField.setAccessible(true);
                    assertFrameEquals("Captured origin uses the displayed image", displayed,
                        (RectF) frameField.get(origin));
                } catch (ReflectiveOperationException error) {
                    throw new AssertionError("Read the production thumbnail's captured origin", error);
                }
            });
            UiAutomation automation = instrumentation.getUiAutomation();
            Rect viewport = new Rect();
            capture = awaitPresentedPreview(automation, viewport);
            reportTransitionScreenshot(instrumentation, target, capture, "preview");
            assertPatch(capture, viewport.centerX(), viewport.centerY(), Color.MAGENTA,
                "The opened production preview presents this owned image");
            capture.recycle();
            capture = null;
            instrumentation.sendKeyDownUpSync(KeyEvent.KEYCODE_BACK);
            long deadline = SystemClock.uptimeMillis() + 10_000;
            while (previewBounds(automation) != null && SystemClock.uptimeMillis() < deadline)
                SystemClock.sleep(100);
            assertTrue("Back closes the production preview", previewBounds(automation) == null);
            awaitStableHost(instrumentation, host);
            RectF after = new RectF();
            capture = awaitSourceScreenshot(instrumentation, thumbnail.get(), after);
            reportTransitionScreenshot(instrumentation, target, capture, "after");
            instrumentation.runOnMainSync(() -> {
                assertSame("Returning retains the exact source row", row.get(), surface.get().getChildAt(0));
                assertSame("Returning retains the exact source thumbnail", thumbnail.get(), findThumbnail(row.get()));
                assertTrue("The retained row is still mounted", row.get().isAttachedToWindow());
            });
            assertFrameEquals("Returning restores the displayed source frame", before, after);
        } finally {
            if (capture != null) capture.recycle();
            if (activity != null) {
                MainActivity host = activity;
                instrumentation.runOnMainSync(() -> {
                    // The isolated package guard makes Activity teardown owned;
                    // finish also disposes a preview if an assertion interrupted it.
                    if (surface.get() != null && surface.get().getParent() instanceof ViewGroup)
                        ((ViewGroup) surface.get().getParent()).removeView(surface.get());
                    host.finish();
                });
                instrumentation.waitForIdleSync();
            }
            source.delete();
        }
    }

    private static ImageView findThumbnail(View view) {
        if (view instanceof MaiImageThumbnailView) return (ImageView) view;
        if (view instanceof ViewGroup) {
            ViewGroup group = (ViewGroup) view;
            for (int index = 0; index < group.getChildCount(); index++) {
                ImageView found = findThumbnail(group.getChildAt(index));
                if (found != null) return found;
            }
        }
        return null;
    }

    private static Bitmap awaitSourceScreenshot(Instrumentation instrumentation, ImageView thumbnail, RectF frame) {
        long deadline = SystemClock.uptimeMillis() + 15_000;
        AtomicReference<RectF> displayed = new AtomicReference<>();
        while (SystemClock.uptimeMillis() < deadline) {
            instrumentation.runOnMainSync(() -> displayed.set(
                thumbnail.getDrawable() == null ? null : MaiImagePreviewTransition.sourceFrame(thumbnail, null)));
            RectF observed = displayed.get();
            Bitmap screenshot = observed == null ? null : instrumentation.getUiAutomation().takeScreenshot();
            if (screenshot != null && isPatch(screenshot, Math.round(observed.centerX()),
                    Math.round(observed.centerY()), Color.MAGENTA)) {
                frame.set(observed);
                return screenshot;
            }
            if (screenshot != null) screenshot.recycle();
            SystemClock.sleep(100);
        }
        throw new AssertionError("The owned production thumbnail marker did not appear within 15 seconds");
    }

    private static void assertFrameEquals(String label, RectF expected, RectF observed) {
        assertNotNull(label, observed);
        assertEquals(label + " left", expected.left, observed.left, 1f);
        assertEquals(label + " top", expected.top, observed.top, 1f);
        assertEquals(label + " right", expected.right, observed.right, 1f);
        assertEquals(label + " bottom", expected.bottom, observed.bottom, 1f);
    }

    private static void reportTransitionScreenshot(Instrumentation instrumentation, Context target,
            Bitmap screenshot, String phase) throws Exception {
        File directory = target.getExternalFilesDir("image-preview-background-regression");
        assertNotNull("External app files retain transition evidence", directory);
        assertTrue(directory.isDirectory() || directory.mkdirs());
        File evidence = File.createTempFile("transition-" + phase + "-", ".png", directory);
        try (FileOutputStream output = new FileOutputStream(evidence)) {
            assertTrue(screenshot.compress(Bitmap.CompressFormat.PNG, 100, output));
        }
        Bundle result = new Bundle();
        result.putString("imagePreviewTransition" + phase + "Screenshot", evidence.getAbsolutePath());
        instrumentation.sendStatus(0, result);
    }

    @Test public void completeWhiteImageHasBlackLetterboxingInProductionPreview() throws Exception {
        Instrumentation instrumentation = InstrumentationRegistry.getInstrumentation();
        Context target = instrumentation.getTargetContext();
        File source = File.createTempFile("image-preview-background-", ".png", target.getCacheDir());
        MainActivity activity = null;
        Bitmap capture = null;
        try {
            Bitmap white = Bitmap.createBitmap(120, 120, Bitmap.Config.ARGB_8888);
            white.eraseColor(Color.WHITE);
            // A white center alone also matches unrelated screenshots. This unique 24 x 24
            // marker proves that the composed foreground belongs to this test's source.
            for (int y = 48; y < 72; y++) {
                for (int x = 48; x < 72; x++) white.setPixel(x, y, Color.MAGENTA);
            }
            try (FileOutputStream output = new FileOutputStream(source)) {
                assertTrue("Write the synthetic preview image",
                    white.compress(Bitmap.CompressFormat.PNG, 100, output));
            } finally {
                white.recycle();
            }
            Intent launch = new Intent(target, MainActivity.class)
                .addFlags(Intent.FLAG_ACTIVITY_NEW_TASK);
            activity = (MainActivity) instrumentation.startActivitySync(launch);
            instrumentation.waitForIdleSync();
            MainActivity host = activity;
            awaitStableHost(instrumentation, host);
            instrumentation.runOnMainSync(() -> host.showFullScreenImage(source.getAbsolutePath()));

            UiAutomation automation = instrumentation.getUiAutomation();
            Rect viewport = new Rect();
            capture = awaitPresentedPreview(automation, viewport);
            // Retain an actual composed screenshot on both RED and GREEN runs for host inspection.
            File evidenceDirectory = target.getExternalFilesDir("image-preview-background-regression");
            assertNotNull("External app files must be available for screenshot evidence", evidenceDirectory);
            assertTrue("Create screenshot evidence directory",
                evidenceDirectory.isDirectory() || evidenceDirectory.mkdirs());
            File evidence = File.createTempFile("preview-", ".png", evidenceDirectory);
            try (FileOutputStream output = new FileOutputStream(evidence)) {
                assertTrue(capture.compress(Bitmap.CompressFormat.PNG, 100, output));
            }
            Bundle result = new Bundle();
            result.putString("imagePreviewBackgroundScreenshot", evidence.getAbsolutePath());
            instrumentation.sendStatus(0, result);

            int centerX = viewport.centerX(), centerY = viewport.centerY();
            int imageHalfSize = Math.min(viewport.width(), viewport.height()) / 2;
            assertPatch(capture, centerX, centerY, Color.MAGENTA, "Presented test image marker");
            // The square must remain complete and fitted, rather than being stretched into the
            // letterbox. Sample its interior near all four sides, away from the action buttons.
            int inner = imageHalfSize * 3 / 4;
            assertPatch(capture, centerX - inner, centerY, Color.WHITE, "Image left interior");
            assertPatch(capture, centerX + inner, centerY, Color.WHITE, "Image right interior");
            assertPatch(capture, centerX, centerY - inner, Color.WHITE, "Image top interior");
            assertPatch(capture, centerX, centerY + inner, Color.WHITE, "Image bottom interior");

            if (viewport.height() > viewport.width()) {
                int margin = (viewport.height() - viewport.width()) / 2;
                int inset = Math.min(viewport.height() / 8, margin / 2);
                assertTrue("Portrait preview must have measurable top and bottom letterboxing", inset > 3);
                assertPatch(capture, centerX, viewport.top + inset, Color.BLACK, "Top letterbox");
                assertPatch(capture, centerX, viewport.bottom - inset - 1, Color.BLACK, "Bottom letterbox");
            } else {
                int margin = (viewport.width() - viewport.height()) / 2;
                int inset = Math.min(viewport.width() / 8, margin / 2);
                assertTrue("Landscape preview must have measurable left and right letterboxing", inset > 3);
                assertPatch(capture, viewport.left + inset, centerY, Color.BLACK, "Left letterbox");
                assertPatch(capture, viewport.right - inset - 1, centerY, Color.BLACK, "Right letterbox");
            }
        } finally {
            if (capture != null) capture.recycle();
            if (activity != null) {
                UiAutomation automation = instrumentation.getUiAutomation();
                Rect preview = previewBounds(automation);
                // Accessibility labels are shared by every preview. Never Back an unrelated
                // image merely because it exposes the same label as this test's dialog.
                if (preview != null && hasTestMarker(automation, preview)) {
                    instrumentation.sendKeyDownUpSync(KeyEvent.KEYCODE_BACK);
                    instrumentation.waitForIdleSync();
                    SystemClock.sleep(450);
                }
                // finish() also dismisses the Activity's dialogs. Leave an unrelated preview
                // untouched if ownership was not proven, including on a readiness timeout.
                if (previewBounds(automation) == null) {
                    MainActivity host = activity;
                    instrumentation.runOnMainSync(host::finish);
                }
            }
            source.delete();
        }
    }

    private static Bitmap awaitPresentedPreview(UiAutomation automation, Rect viewport) {
        long deadline = SystemClock.uptimeMillis() + 15_000;
        long markerSince = 0;
        while (SystemClock.uptimeMillis() < deadline) {
            Rect bounds = previewBounds(automation);
            Bitmap screenshot = bounds == null ? null : automation.takeScreenshot();
            if (screenshot != null && bounds.intersect(0, 0, screenshot.getWidth(), screenshot.getHeight())
                    && isPatch(screenshot, bounds.centerX(), bounds.centerY(), Color.MAGENTA)) {
                // Require the preview accessibility root AND this exact source's marker, then let
                // the independent background presenter settle before checking its letterboxing.
                if (markerSince == 0) markerSince = SystemClock.uptimeMillis();
                if (SystemClock.uptimeMillis() - markerSince >= 750) {
                    viewport.set(bounds);
                    return screenshot;
                }
            } else {
                markerSince = 0;
            }
            if (screenshot != null) screenshot.recycle();
            SystemClock.sleep(100);
        }
        throw new AssertionError("Production preview root and this source's stable magenta marker were not presented within 15 seconds");
    }

    private static void awaitStableHost(Instrumentation instrumentation, MainActivity activity)
            throws Exception {
        // render() dismisses image dialogs when the account generation changes. Observe the
        // existing restore state without issuing auth requests, altering preferences or logging
        // its private identity, so the test does not open a preview during that transition.
        Field sessionField = MainActivity.class.getDeclaredField("session");
        sessionField.setAccessible(true);
        AtomicReference<String> identity = new AtomicReference<>();
        String previousIdentity = null;
        long stableSince = 0;
        long deadline = SystemClock.uptimeMillis() + 20_000;
        while (SystemClock.uptimeMillis() < deadline) {
            instrumentation.runOnMainSync(() -> {
                try {
                    RemoteIMSessionController session = (RemoteIMSessionController) sessionField.get(activity);
                    identity.set(!activity.isFinishing() && !activity.isDestroyed()
                        && activity.hasWindowFocus() && activity.getWindow().getDecorView().isAttachedToWindow()
                        && session != null && !session.isRestoringAccount()
                        ? session.passwordChangeIdentity() : null);
                } catch (IllegalAccessException error) {
                    throw new IllegalStateException("Read host restore readiness", error);
                }
            });
            String observed = identity.get();
            if (observed != null && observed.equals(previousIdentity)) {
                if (SystemClock.uptimeMillis() - stableSince >= 750) return;
            } else {
                stableSince = SystemClock.uptimeMillis();
                previousIdentity = observed;
            }
            SystemClock.sleep(100);
        }
        throw new AssertionError("Test Activity focus and restored account generation did not stabilize within 20 seconds");
    }

    private static boolean hasTestMarker(UiAutomation automation, Rect bounds) {
        Bitmap screenshot = automation.takeScreenshot();
        if (screenshot == null) return false;
        try {
            return isPatch(screenshot, bounds.centerX(), bounds.centerY(), Color.MAGENTA);
        } finally {
            screenshot.recycle();
        }
    }

    private static Rect previewBounds(UiAutomation automation) {
        AccessibilityNodeInfo root = automation.getRootInActiveWindow();
        if (root == null) return null;
        try {
            return findPreview(root);
        } finally {
            root.recycle();
        }
    }

    private static Rect findPreview(AccessibilityNodeInfo node) {
        if (PREVIEW_DESCRIPTION.contentEquals(node.getContentDescription() == null
                ? "" : node.getContentDescription()) && node.isVisibleToUser()) {
            Rect bounds = new Rect();
            node.getBoundsInScreen(bounds);
            return bounds.isEmpty() ? null : bounds;
        }
        for (int index = 0; index < node.getChildCount(); index++) {
            AccessibilityNodeInfo child = node.getChild(index);
            if (child == null) continue;
            try {
                Rect found = findPreview(child);
                if (found != null) return found;
            } finally {
                child.recycle();
            }
        }
        return null;
    }

    private static void assertPatch(Bitmap bitmap, int x, int y, int expected, String label) {
        int observed = bitmap.getPixel(x, y);
        assertTrue(label + " at " + x + "," + y + ": expected RGB "
            + Integer.toHexString(expected) + ", observed " + Integer.toHexString(observed),
            isPatch(bitmap, x, y, expected));
    }

    private static boolean isPatch(Bitmap bitmap, int x, int y, int expected) {
        if (x < 3 || y < 3 || x + 3 >= bitmap.getWidth() || y + 3 >= bitmap.getHeight()) return false;
        for (int dy = -3; dy <= 3; dy++) {
            for (int dx = -3; dx <= 3; dx++) {
                int pixel = bitmap.getPixel(x + dx, y + dy);
                if (Math.abs(Color.red(pixel) - Color.red(expected)) > 3
                        || Math.abs(Color.green(pixel) - Color.green(expected)) > 3
                        || Math.abs(Color.blue(pixel) - Color.blue(expected)) > 3) return false;
            }
        }
        return true;
    }
}

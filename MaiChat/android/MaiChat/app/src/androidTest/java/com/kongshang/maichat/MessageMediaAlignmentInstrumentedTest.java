// Native production-row evidence without starting an account, SDK session or Activity lifecycle.
// Capture every owned case before checking alignment so a RED run retains all comparison images.
package com.kongshang.maichat;

import static org.junit.Assert.*;

import android.app.Instrumentation;
import android.content.ComponentName;
import android.content.Context;
import android.content.ContextWrapper;
import android.content.Intent;
import android.content.SharedPreferences;
import android.content.pm.ActivityInfo;
import android.content.res.Configuration;
import android.graphics.Bitmap;
import android.graphics.Canvas;
import android.graphics.Color;
import android.graphics.Rect;
import android.graphics.drawable.BitmapDrawable;
import android.os.Binder;
import android.os.Bundle;
import android.os.SystemClock;
import android.view.View;
import android.view.ViewGroup;
import android.widget.LinearLayout;
import android.widget.TextView;
import androidx.test.ext.junit.runners.AndroidJUnit4;
import androidx.test.platform.app.InstrumentationRegistry;
import java.io.File;
import java.io.FileOutputStream;
import java.lang.reflect.Field;
import java.lang.reflect.Method;
import java.nio.charset.StandardCharsets;
import java.util.ArrayList;
import java.util.Arrays;
import java.util.List;
import java.util.UUID;
import java.util.concurrent.CountDownLatch;
import java.util.concurrent.ExecutorService;
import java.util.concurrent.TimeUnit;
import org.json.JSONArray;
import org.json.JSONObject;
import org.junit.After;
import org.junit.Before;
import org.junit.Test;
import org.junit.runner.RunWith;

@RunWith(AndroidJUnit4.class)
public final class MessageMediaAlignmentInstrumentedTest {
    private static final long CREATED_AT = 1796160000000L;
    private static final int MARKER = Color.rgb(208, 47, 232);
    private static final String BODY = "Owned incoming text establishes the normal message content edge.";
    private static final String CAPTION = "Owned image caption with enough words to wrap within a narrow conversation pane.";
    private Instrumentation instrumentation;
    private Context target;
    private MainActivity host;
    private File directory;
    private File evidence;
    private String preferencePrefix;

    private static final class OwnedContext extends ContextWrapper {
        private final Context storage;
        private final File directory;
        private final String prefix;
        OwnedContext(Context resources, Context storage, File directory, String prefix) {
            super(resources);
            this.storage = storage; this.directory = directory; this.prefix = prefix;
        }
        @Override public Context getApplicationContext() { return this; }
        @Override public File getCacheDir() { return directory; }
        @Override public File getFilesDir() { return directory; }
        @Override public SharedPreferences getSharedPreferences(String name, int mode) {
            return storage.getSharedPreferences(prefix + name, mode);
        }
        @Override public Context createConfigurationContext(Configuration configuration) {
            return new OwnedContext(super.createConfigurationContext(configuration), storage, directory, prefix);
        }
    }

    private static final class Case {
        final String name;
        final int widthDp;
        final boolean compareAlignment;
        final boolean expectedCaption;
        final boolean expectedFailed;
        final LinearLayout root;
        final View imageRow;
        final LinearLayout outer;
        final LinearLayout bubble;
        final MarkdownContentView body;
        final MarkdownContentView caption;
        final MaiImageThumbnailView image;
        final TextView date;
        final View status;
        final JSONObject metrics = new JSONObject();
        final List<String> failures = new ArrayList<>();
        Case(String name, int widthDp, boolean compareAlignment, boolean expectedCaption,
                boolean expectedFailed, LinearLayout root, View imageRow,
                LinearLayout outer, LinearLayout bubble, MarkdownContentView body,
                MarkdownContentView caption, MaiImageThumbnailView image, TextView date, View status) {
            this.name = name; this.widthDp = widthDp; this.compareAlignment = compareAlignment;
            this.expectedCaption = expectedCaption; this.expectedFailed = expectedFailed;
            this.root = root; this.imageRow = imageRow; this.outer = outer; this.bubble = bubble;
            this.body = body; this.caption = caption; this.image = image; this.date = date; this.status = status;
        }
    }

    @Before public void createOwnedFactoryWithoutStartingMainActivity() throws Exception {
        instrumentation = InstrumentationRegistry.getInstrumentation();
        target = instrumentation.getTargetContext();
        preferencePrefix = "owned-media-alignment-" + UUID.randomUUID() + "-";
        directory = new File(target.getCacheDir(), preferencePrefix);
        assertTrue(directory.mkdirs());
        File external = target.getExternalFilesDir("message-media-alignment");
        assertNotNull(external);
        evidence = new File(external, preferencePrefix);
        assertTrue(evidence.mkdirs());
        onMain(() -> {
            Context context = new OwnedContext(target, target, directory, preferencePrefix);
            ActivityInfo info = target.getPackageManager().getActivityInfo(
                new ComponentName(target, MainActivity.class), 0);
            // Attach resources only: onCreate would restore the user's account and is excluded.
            host = (MainActivity) instrumentation.newActivity(MainActivity.class, context,
                new Binder(), null, new Intent(context, MainActivity.class), info,
                "Owned media alignment", null, null, null);
            host.setTheme(R.style.AppTheme);
            MaiChatTheme.configure(host);
            MaiChatTypography.configure(host);
            MarkdownRenderer.initialize(host);
            Field session = MainActivity.class.getDeclaredField("session");
            session.setAccessible(true);
            assertNull("Owned row factory must not initialize an account or SDK session", session.get(host));
        });
        CountDownLatch prepared = new CountDownLatch(1);
        MarkdownRenderer.preparePresentations(Arrays.asList(
            new MarkdownRenderer.Presentation(BODY, CREATED_AT),
            new MarkdownRenderer.Presentation(CAPTION, null)), () -> true, prepared::countDown);
        assertTrue("Owned Markdown must be ready for native measurement", prepared.await(10, TimeUnit.SECONDS));
    }

    @After public void releaseOnlyOwnedFactoryResources() throws Exception {
        if (host != null) onMain(() -> {
            Field executor = MainActivity.class.getDeclaredField("mediaExecutor");
            executor.setAccessible(true);
            ((ExecutorService) executor.get(host)).shutdownNow();
        });
        if (target != null && preferencePrefix != null) {
            target.deleteSharedPreferences(preferencePrefix + "maichat.appearance");
            target.deleteSharedPreferences(preferencePrefix + "maichat.notifications");
        }
        if (directory != null) {
            File[] files = directory.listFiles();
            if (files != null) for (File file : files) assertTrue(file.delete());
            assertTrue(directory.delete());
        }
        // Evidence intentionally survives RED and GREEN for host-side collection.
    }

    @Test public void incomingImagePixelsAlignWithTextWhileNarrowRowsKeepTheirMetadata() throws Exception {
        File portrait = source("portrait.png", 120, 240);
        File landscape = source("landscape.png", 480, 240);
        List<Case> cases = new ArrayList<>();
        onMain(() -> {
            for (int width : new int[]{340, 240}) {
                cases.add(createCase("incoming-portrait", width, portrait, "",
                    RemoteIMMessage.Direction.INCOMING, RemoteIMMessage.Status.RECEIVED));
                cases.add(createCase("incoming-caption", width, landscape, CAPTION,
                    RemoteIMMessage.Direction.INCOMING, RemoteIMMessage.Status.RECEIVED));
            }
            // Quote sender display can consult a session; keep this factory account-free.
            cases.add(createCase("outgoing-sent", 240, landscape, "",
                RemoteIMMessage.Direction.OUTGOING, RemoteIMMessage.Status.SENT));
            cases.add(createCase("outgoing-failed", 240, landscape, "",
                RemoteIMMessage.Direction.OUTGOING, RemoteIMMessage.Status.FAILED));
        });
        // Let only the production MessageImageLoader populate the production thumbnail.
        long deadline = SystemClock.uptimeMillis() + 10_000;
        boolean[] ready = {false};
        while (!ready[0] && SystemClock.uptimeMillis() < deadline) {
            onMain(() -> {
                ready[0] = true;
                for (Case item : cases) ready[0] &= decoded(item.image);
            });
            if (!ready[0]) SystemClock.sleep(30);
        }
        JSONArray observations = new JSONArray();
        for (Case item : cases) {
            onMain(() -> capture(item));
            observations.put(item.metrics);
        }
        File report = new File(evidence, "observations.json");
        try (FileOutputStream output = new FileOutputStream(report)) {
            output.write(new JSONObject().put("density", host.getResources().getDisplayMetrics().density)
                .put("cases", observations).toString(2).getBytes(StandardCharsets.UTF_8));
        }
        Bundle status = new Bundle();
        status.putString("messageMediaAlignmentEvidenceDirectory", evidence.getAbsolutePath());
        status.putString("messageMediaAlignmentObservations", report.getAbsolutePath());
        instrumentation.sendStatus(0, status);
        List<String> failures = new ArrayList<>();
        for (Case item : cases) for (String failure : item.failures)
            failures.add(item.name + "-" + item.widthDp + "dp: " + failure);
        assertTrue("Owned native alignment evidence: " + report + "\n" + String.join("\n", failures),
            failures.isEmpty());
    }

    private Case createCase(String name, int width, File source, String caption,
            RemoteIMMessage.Direction direction, RemoteIMMessage.Status state) throws Exception {
        LinearLayout root = new LinearLayout(host);
        root.setOrientation(LinearLayout.VERTICAL);
        root.setBackgroundColor(MaiChatTheme.PAGE);
        View textRow = row(new RemoteIMMessage("owned-reference", "owned-peer", "owned-owner", BODY,
            RemoteIMMessage.Direction.INCOMING, RemoteIMMessage.Status.RECEIVED, CREATED_AT,
            null, null, null, null));
        int imageWidth = source.getName().startsWith("portrait") ? 120 : 480;
        RemoteIMMessage message = new RemoteIMMessage("owned-" + name + "-" + width,
            "owned-peer", "owned-owner", caption, direction, state, CREATED_AT,
            new RemoteIMImageAttachment(source.getAbsolutePath(), imageWidth, 240, source.length()),
            null, null, null);
        View imageRow = row(message);
        root.addView(textRow, new LinearLayout.LayoutParams(-1, -2));
        root.addView(imageRow, new LinearLayout.LayoutParams(-1, -2));
        LinearLayout outer = (LinearLayout) ((ViewGroup) imageRow).getChildAt(0);
        LinearLayout bubble = (LinearLayout) outer.getChildAt(0);
        return new Case(name, width, direction == RemoteIMMessage.Direction.INCOMING,
            !caption.isEmpty(), direction == RemoteIMMessage.Direction.OUTGOING
                && state == RemoteIMMessage.Status.FAILED,
            root, imageRow, outer, bubble, find(textRow, MarkdownContentView.class),
            find(imageRow, MarkdownContentView.class), find(imageRow, MaiImageThumbnailView.class),
            (TextView) outer.getChildAt(1), outer.getChildCount() > 2 ? outer.getChildAt(2) : null);
    }

    private void capture(Case item) throws Exception {
        int width = dp(item.widthDp);
        item.root.measure(View.MeasureSpec.makeMeasureSpec(width, View.MeasureSpec.EXACTLY),
            View.MeasureSpec.makeMeasureSpec(0, View.MeasureSpec.UNSPECIFIED));
        item.root.layout(0, 0, item.root.getMeasuredWidth(), item.root.getMeasuredHeight());
        Bitmap bitmap = Bitmap.createBitmap(width, Math.max(1, item.root.getHeight()), Bitmap.Config.ARGB_8888);
        try {
            item.root.draw(new Canvas(bitmap));
            File png = new File(evidence, item.name + "-" + item.widthDp + "dp.png");
            try (FileOutputStream output = new FileOutputStream(png)) {
                if (!bitmap.compress(Bitmap.CompressFormat.PNG, 100, output))
                    throw new IllegalStateException("Cannot save owned row evidence");
            }
            Rect pixels = markerBounds(bitmap);
            Rect image = bounds(item.image, item.root), bubble = bounds(item.bubble, item.root);
            Rect date = bounds(item.date, item.root);
            int bodyLeft = contentLeft(item.body, item.root);
            int captionLeft = item.caption == null ? -1 : contentLeft(item.caption, item.root);
            item.metrics.put("name", item.name).put("widthDp", item.widthDp)
                .put("widthPixels", width).put("screenshot", png.getAbsolutePath())
                .put("decodedByProductionLoader", decoded(item.image))
                .put("expectedCaption", item.expectedCaption).put("captionPresent", item.caption != null)
                .put("expectedFailed", item.expectedFailed).put("statusPresent", item.status != null)
                .put("bodyContentLeft", bodyLeft).put("captionContentLeft", captionLeft)
                .put("imagePixels", rectangle(pixels)).put("imageView", rectangle(image))
                .put("bubble", rectangle(bubble)).put("date", rectangle(date))
                .put("imageMinusBodyPixels", pixels.isEmpty() ? JSONObject.NULL : pixels.left - bodyLeft)
                .put("bubbleHasBackground", item.bubble.getBackground() != null)
                .put("bubblePadding", new JSONArray(new int[]{item.bubble.getPaddingLeft(),
                    item.bubble.getPaddingTop(), item.bubble.getPaddingRight(), item.bubble.getPaddingBottom()}));
            check(item, decoded(item.image), "Production thumbnail did not decode");
            check(item, !pixels.isEmpty(), "Opaque marker is absent from drawn pixels");
            check(item, item.body != null && item.body.getChildCount() > 0, "Reference Markdown is empty");
            if (item.compareAlignment && !pixels.isEmpty()) {
                check(item, Math.abs(pixels.left - bodyLeft) <= 1,
                    "Image pixels x=" + pixels.left + " must align with text content x=" + bodyLeft);
                if (item.expectedCaption) check(item, Math.abs(pixels.left - captionLeft) <= 1,
                    "Image pixels x=" + pixels.left + " must align with caption content x=" + captionLeft);
            }
            check(item, item.bubble.getBackground() == null, "Image bubble must not add a shell background");
            check(item, item.bubble.getPaddingLeft() == 0 && item.bubble.getPaddingTop() == 0
                && item.bubble.getPaddingRight() == 0 && item.bubble.getPaddingBottom() == 0,
                "Image bubble must retain zero shell padding; content margins remain allowed");
            check(item, image.width() > 0 && image.height() > 0 && bubble.contains(image)
                && image.left >= 0 && image.right <= width, "Thumbnail must fit inside its bubble and row");
            check(item, item.date.getVisibility() == View.VISIBLE && date.width() > 0 && date.height() > 0
                && date.left >= bubble.right && date.right <= width,
                "Date must remain visible after the image within the row");
            // Expectations come from fixture inputs, so removing an entire production
            // child cannot make its geometry checks silently disappear.
            if (item.expectedCaption) check(item, item.caption != null,
                "The image message must retain its expected caption");
            if (item.caption != null) {
                Rect caption = bounds(item.caption, item.root);
                TextView text = find(item.caption, TextView.class);
                item.metrics.put("caption", rectangle(caption))
                    .put("captionVisibility", item.caption.getVisibility())
                    .put("captionTextLineCount", text == null ? 0 : text.getLineCount());
                check(item, item.caption.getVisibility() == View.VISIBLE && caption.width() > 0
                    && caption.height() > 0 && item.caption.getChildCount() > 0
                    && item.caption.getText().length() > 0 && text != null
                    && text.getVisibility() == View.VISIBLE && text.getWidth() > 0 && text.getHeight() > 0
                    && text.getText().length() > 0 && caption.right <= width && caption.left >= bubble.left,
                    "Expected caption must have visible nonempty native content within the row");
                if (item.expectedCaption && item.widthDp == 240)
                    check(item, text != null && text.getLineCount() > 1,
                        "The expected caption must wrap on the narrow row");
            }
            if (item.expectedFailed) check(item, item.status != null,
                "The failed message must retain its expected status control");
            if (item.status != null) {
                Rect state = bounds(item.status, item.root);
                item.metrics.put("status", rectangle(state))
                    .put("statusDescription", String.valueOf(item.status.getContentDescription()));
                check(item, item.status.getVisibility() == View.VISIBLE && state.width() > 0 && state.height() > 0
                    && state.left >= date.right && state.right <= width,
                    "Failed status must remain visible after the date within the row");
                if (item.expectedFailed) check(item,
                    "发送失败".contentEquals(item.status.getContentDescription() == null
                        ? "" : item.status.getContentDescription()),
                    "The expected failed status must retain its failure description");
            }
            item.metrics.put("failures", new JSONArray(item.failures));
        } finally { bitmap.recycle(); }
    }

    private File source(String name, int width, int height) throws Exception {
        File source = new File(directory, name);
        Bitmap bitmap = Bitmap.createBitmap(width, height, Bitmap.Config.ARGB_8888);
        bitmap.eraseColor(MARKER);
        try (FileOutputStream output = new FileOutputStream(source)) {
            assertTrue(bitmap.compress(Bitmap.CompressFormat.PNG, 100, output));
        } finally { bitmap.recycle(); }
        return source;
    }

    private View row(RemoteIMMessage message) throws Exception {
        Method method = MainActivity.class.getDeclaredMethod("messageBubble", RemoteIMMessage.class,
            RemoteIMContact.class, RemoteIMApprovalDisplayPolicy.State.class);
        method.setAccessible(true);
        return (View) method.invoke(host, message, null, RemoteIMApprovalDisplayPolicy.State.AVAILABLE);
    }
    private static boolean decoded(MaiImageThumbnailView view) {
        return view != null && view.getVisibility() == View.VISIBLE
            && view.getDrawable() instanceof BitmapDrawable
            && !((BitmapDrawable) view.getDrawable()).getBitmap().isRecycled();
    }
    private static <T extends View> T find(View view, Class<T> type) {
        if (type.isInstance(view)) return type.cast(view);
        if (view instanceof ViewGroup) for (int index = 0; index < ((ViewGroup) view).getChildCount(); index++) {
            T found = find(((ViewGroup) view).getChildAt(index), type);
            if (found != null) return found;
        }
        return null;
    }
    private static Rect bounds(View view, View root) {
        if (view == null) return new Rect();
        int left = 0, top = 0;
        View current = view;
        while (current != root) {
            left += current.getLeft(); top += current.getTop();
            current = (View) current.getParent();
        }
        return new Rect(left, top, left + view.getWidth(), top + view.getHeight());
    }
    private static int contentLeft(View view, View root) {
        return view == null ? -1 : bounds(view, root).left + view.getPaddingLeft();
    }
    private static Rect markerBounds(Bitmap bitmap) {
        int left = bitmap.getWidth(), top = bitmap.getHeight(), right = -1, bottom = -1;
        for (int y = 0; y < bitmap.getHeight(); y++) for (int x = 0; x < bitmap.getWidth(); x++) {
            int pixel = bitmap.getPixel(x, y);
            if (Math.abs(Color.red(pixel) - Color.red(MARKER)) <= 8
                    && Math.abs(Color.green(pixel) - Color.green(MARKER)) <= 8
                    && Math.abs(Color.blue(pixel) - Color.blue(MARKER)) <= 8) {
                left = Math.min(left, x); top = Math.min(top, y);
                right = Math.max(right, x); bottom = Math.max(bottom, y);
            }
        }
        return right < left ? new Rect() : new Rect(left, top, right + 1, bottom + 1);
    }
    private static JSONArray rectangle(Rect rect) {
        return new JSONArray().put(rect.left).put(rect.top).put(rect.right).put(rect.bottom);
    }
    private static void check(Case item, boolean condition, String failure) {
        if (!condition) item.failures.add(failure);
    }
    private int dp(int value) { return Math.round(value * host.getResources().getDisplayMetrics().density); }
    private interface CheckedAction { void run() throws Exception; }
    private void onMain(CheckedAction action) {
        instrumentation.runOnMainSync(() -> {
            try { action.run(); }
            catch (Exception error) { throw new AssertionError(error); }
        });
    }
}

// Native production-row regression with an unattached MainActivity factory.
// Its account/SDK lifecycle never runs; all files and preferences belong to this fixture.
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
import android.os.Binder;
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
import java.util.Collections;
import java.util.UUID;
import java.util.concurrent.CountDownLatch;
import java.util.concurrent.ExecutorService;
import java.util.concurrent.TimeUnit;

import org.junit.After;
import org.junit.Before;
import org.junit.Test;
import org.junit.runner.RunWith;

@RunWith(AndroidJUnit4.class)
public final class MessageStatusInstrumentedTest {
    private static final long CREATED_AT = 1796160000000L;
    private Instrumentation instrumentation;
    private MainActivity host;
    private File directory;
    private String preferencePrefix;
    private Context target;

    private static final class OwnedContext extends ContextWrapper {
        private final Context storage;
        private final File directory;
        private final String prefix;

        OwnedContext(Context resources, Context storage, File directory, String prefix) {
            super(resources);
            this.storage = storage;
            this.directory = directory;
            this.prefix = prefix;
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

    @Before public void createOwnedFactoryWithoutStartingMainActivity() throws Exception {
        instrumentation = InstrumentationRegistry.getInstrumentation();
        target = instrumentation.getTargetContext();
        preferencePrefix = "owned-message-status-" + UUID.randomUUID() + "-";
        directory = new File(target.getCacheDir(), preferencePrefix);
        assertTrue(directory.mkdirs());
        onMain(() -> {
            Context context = new OwnedContext(target, target, directory, preferencePrefix);
            ActivityInfo info = target.getPackageManager().getActivityInfo(
                new ComponentName(target, MainActivity.class), 0);
            // newActivity attaches Context/resources only. Calling onCreate would
            // start the real account lifecycle and is deliberately excluded.
            host = (MainActivity) instrumentation.newActivity(MainActivity.class, context,
                new Binder(), null, new Intent(context, MainActivity.class), info,
                "Owned message status", null, null, null);
            host.setTheme(R.style.AppTheme);
            MaiChatTheme.configure(host);
            MaiChatTypography.configure(host);
            MarkdownRenderer.initialize(host);
            Field session = MainActivity.class.getDeclaredField("session");
            session.setAccessible(true);
            assertNull("The factory must never initialize an account or SDK session", session.get(host));
        });
        CountDownLatch prepared = new CountDownLatch(1);
        MarkdownRenderer.preparePresentations(Collections.singletonList(new MarkdownRenderer.Presentation(
            "Owned outbound message", CREATED_AT)), () -> true, prepared::countDown);
        assertTrue("Owned text is ready before native measurement and capture", prepared.await(10, TimeUnit.SECONDS));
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
    }

    @Test public void sentTextNeverCreatesAReceiptViewOrWidthSlot() {
        onMain(() -> {
            LinearLayout outer = outer(row(message(RemoteIMMessage.Status.SENT, null, null, null)));
            assertNoReceipt(outer, 1);
            layout(outer);
            assertEquals("No success slot may follow the text bubble", outer.getWidth(),
                outer.getChildAt(0).getRight());
            capture(outer, "message-status-sent-text-native.png");
        });
    }

    @Test public void sentAttachmentsKeepTheirDateWithoutCreatingAReceiptView() {
        onMain(() -> {
            String missing = new File(directory, "owned-missing-media").getAbsolutePath();
            RemoteIMMessage[] messages = {
                message(RemoteIMMessage.Status.SENT,
                    new RemoteIMImageAttachment(missing + ".png", 24, 24, 0), null, null),
                message(RemoteIMMessage.Status.SENT, null,
                    new RemoteIMFileAttachment(missing + ".txt", "owned.txt", "text/plain", 0), null),
                message(RemoteIMMessage.Status.SENT, null, null,
                    new RemoteIMVideoAttachment(missing + ".mp4", "", 1, 24, 24, 0))
            };
            for (RemoteIMMessage message : messages) {
                LinearLayout outer = outer(row(message));
                assertNoReceipt(outer, 2);
                TextView date = (TextView) outer.getChildAt(1);
                assertTrue("Attachment timestamp remains visible", date.getText().toString().startsWith("· "));
                layout(outer);
                assertEquals("No success slot may follow the attachment date", outer.getWidth(), date.getRight());
            }
        });
    }

    @Test public void pendingAndFailureKeepTheirOriginalVisibleIndicators() {
        onMain(() -> {
            assertStatus(outer(row(message(RemoteIMMessage.Status.PENDING, null, null, null))), "发送中", "◷");
            assertStatus(outer(row(message(RemoteIMMessage.Status.FAILED, null, null, null))), "发送失败", "!");
        });
    }

    @Test public void aPendingRowReboundToSentDropsItsIndicatorInsteadOfReservingIt() {
        onMain(() -> {
            RemoteIMMessage message = message(RemoteIMMessage.Status.PENDING, null, null, null);
            ChatMessageList list = new ChatMessageList(host, this::row);
            list.update(Collections.singletonList(message), null, 0);
            View pending = list.getAdapter().getView(0, null, list);
            assertStatus(outer(pending), "发送中", "◷");

            message.setStatus(RemoteIMMessage.Status.SENT);
            list.update(Collections.singletonList(message), null, 0);
            View sent = list.getAdapter().getView(0, pending, list);
            assertNoReceipt(outer(sent), 1);
            assertEquals("The model still records successful delivery", RemoteIMMessage.Status.SENT,
                ((RemoteIMMessage) list.getAdapter().getItem(0)).status());
        });
    }

    private RemoteIMMessage message(RemoteIMMessage.Status status, RemoteIMImageAttachment image,
            RemoteIMFileAttachment file, RemoteIMVideoAttachment video) {
        String text = image != null || file != null || video != null ? "" : "Owned outbound message";
        return new RemoteIMMessage("owned-status-id", "owned-owner", "owned-peer", text,
            RemoteIMMessage.Direction.OUTGOING, status, CREATED_AT, image, null, file, video);
    }

    private View row(RemoteIMMessage message) {
        try {
            Method method = MainActivity.class.getDeclaredMethod("messageBubble", RemoteIMMessage.class,
                RemoteIMContact.class, RemoteIMApprovalDisplayPolicy.State.class);
            method.setAccessible(true);
            return (View) method.invoke(host, message, null, RemoteIMApprovalDisplayPolicy.State.AVAILABLE);
        } catch (Exception error) { throw new AssertionError("Cannot invoke the production message row", error); }
    }

    private static LinearLayout outer(View row) {
        return (LinearLayout) ((ViewGroup) row).getChildAt(0);
    }

    private void assertNoReceipt(LinearLayout outer, int contentChildren) {
        assertNull("SENT must not create an accessibility receipt view", description(outer, "已发送"));
        assertNull(description(outer, "发送中"));
        assertNull(description(outer, "发送失败"));
        // Exact children catch GONE/INVISIBLE icons and empty width-preserving placeholders too.
        assertEquals("SENT must not create any receipt or reserved-width child", contentChildren,
            outer.getChildCount());
    }

    private void assertStatus(LinearLayout outer, String description, String glyph) {
        TextView status = (TextView) description(outer, description);
        assertNotNull("Pending/failure receipt remains available: " + description, status);
        assertEquals(View.VISIBLE, status.getVisibility());
        assertEquals(glyph, status.getText().toString());
        LinearLayout.LayoutParams params = (LinearLayout.LayoutParams) status.getLayoutParams();
        assertEquals(dp(18), params.width);
        assertEquals(dp(24), params.height);
        assertEquals(dp(8), params.leftMargin);
        assertEquals(dp(6), params.bottomMargin);
    }

    private static View description(View view, String text) {
        if (text.contentEquals(view.getContentDescription() == null ? "" : view.getContentDescription())) return view;
        if (view instanceof ViewGroup) {
            ViewGroup group = (ViewGroup) view;
            for (int index = 0; index < group.getChildCount(); index++) {
                View found = description(group.getChildAt(index), text);
                if (found != null) return found;
            }
        }
        return null;
    }

    private int dp(int value) { return Math.round(value * host.getResources().getDisplayMetrics().density); }

    private void layout(View view) {
        view.measure(View.MeasureSpec.makeMeasureSpec(dp(340), View.MeasureSpec.EXACTLY),
            View.MeasureSpec.makeMeasureSpec(0, View.MeasureSpec.UNSPECIFIED));
        view.layout(0, 0, view.getMeasuredWidth(), view.getMeasuredHeight());
    }

    private void capture(View view, String name) throws Exception {
        Bitmap bitmap = Bitmap.createBitmap(view.getWidth(), view.getHeight(), Bitmap.Config.ARGB_8888);
        try {
            Canvas canvas = new Canvas(bitmap);
            canvas.drawColor(Color.WHITE);
            view.draw(canvas);
            // Small evidence image contains only this owned row, never the device screen.
            try (FileOutputStream output = new FileOutputStream(new File(target.getCacheDir(), name))) {
                assertTrue(bitmap.compress(Bitmap.CompressFormat.PNG, 100, output));
            }
        } finally { bitmap.recycle(); }
    }

    private interface CheckedAction { void run() throws Exception; }
    private void onMain(CheckedAction action) {
        instrumentation.runOnMainSync(() -> {
            try { action.run(); }
            catch (Exception error) { throw new AssertionError(error); }
        });
    }
}

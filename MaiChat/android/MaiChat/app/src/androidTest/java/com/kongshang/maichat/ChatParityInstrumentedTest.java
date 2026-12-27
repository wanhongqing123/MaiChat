package com.kongshang.maichat;

import android.app.AlertDialog;
import android.app.Instrumentation;
import android.content.Intent;
import android.graphics.Bitmap;
import android.graphics.Canvas;
import android.os.SystemClock;
import android.view.View;
import android.view.ViewGroup;
import android.widget.TextView;
import androidx.test.ext.junit.runners.AndroidJUnit4;
import androidx.test.platform.app.InstrumentationRegistry;
import java.io.File;
import java.io.FileOutputStream;
import java.lang.reflect.Constructor;
import java.util.function.BooleanSupplier;
import org.json.JSONArray;
import org.json.JSONObject;
import org.junit.Test;
import org.junit.runner.RunWith;
import static org.junit.Assert.*;

// Run only on the dedicated offline host. No account, server, real storage
// roots or microphone. Capture only synthetic fixture views when requested.
@RunWith(AndroidJUnit4.class)
public class ChatParityInstrumentedTest {
    private final Instrumentation test = InstrumentationRegistry.getInstrumentation();
    private MarkdownPresentationTestActivity launch() {
        Intent intent = new Intent(test.getTargetContext(), MarkdownPresentationTestActivity.class)
            .addFlags(Intent.FLAG_ACTIVITY_NEW_TASK).putExtra("markdown_fixture", "测试");
        return (MarkdownPresentationTestActivity)test.startActivitySync(intent);
    }

    private View find(View view, String label) {
        if (label.contentEquals(view.getContentDescription() == null ? "" : view.getContentDescription())
                || view instanceof TextView && label.contentEquals(((TextView)view).getText())) return view;
        if (view instanceof ViewGroup) {
            ViewGroup parent = (ViewGroup)view;
            for (int i = 0; i < parent.getChildCount(); i++) {
                View child = find(parent.getChildAt(i), label);
                if (child != null) return child;
            }
        }
        return null;
    }
    private void capture(View view, String name) {
        if (!"1".equals(InstrumentationRegistry.getArguments().getString("capture"))) return;
        Bitmap bitmap = Bitmap.createBitmap(view.getWidth(), view.getHeight(), Bitmap.Config.ARGB_8888);
        bitmap.eraseColor(MaiChatTheme.GROUPED_PAGE);
        try (FileOutputStream out = new FileOutputStream(new File(test.getTargetContext().getCacheDir(), name + ".png"))) {
            view.draw(new Canvas(bitmap));
            assertTrue(bitmap.compress(Bitmap.CompressFormat.PNG, 100, out));
        } catch (Exception failure) { throw new AssertionError(failure); }
        finally { bitmap.recycle(); }
    }

    @Test public void cachedStudioOpensWithOrdinaryComposer() throws Exception {
        MarkdownPresentationTestActivity host = launch();
        StudioChannel[] channels = new StudioChannel[1];
        StudioDialog[] dialogs = new StudioDialog[1];
        try {
            test.runOnMainSync(() -> {
                try {
                    StudioChannel channel = channels[0] = new StudioChannel(null, "owner", "phone", () -> true,
                        (login,peer,data,file,frame,allowed,done) -> fail("Unexpected network"),
                        host.getCacheDir(), host.getCacheDir(), Runnable::run, (scope,provider,kind,legacy) -> StudioNative.TENCENT);
                    channel.inbox.install(new JSONObject().put("app_id","maistudio").put("owner_id","owner").put("human","phone")
                        .put("devices",new JSONArray().put(new JSONObject().put("device_id","pc").put("im_user_id","desktop")
                        .put("platform","windows").put("device_name","电脑").put("expires",System.currentTimeMillis()+60000))),
                        "owner", "phone");
                    StudioInbox.Device device = channel.inbox.devices.get("pc");
                    device.sessions.put("one", "项目周报");
                    StudioInbox.Room room = device.room("one");
                    StudioInbox.Turn turn = new StudioInbox.Turn(StudioFrame.input("pc", "one", "整理本周进度", null));
                    turn.response = "本周进度如下。\n\n```java\nint count = 42;\n```";
                    turn.answered = System.currentTimeMillis();
                    turn.responseId = "result";
                    turn.status = "已完成";
                    room.turns.add(turn);
                    room.unread = 1;
                    StudioDialog dialog = dialogs[0] = new StudioDialog(host, channel);
                    dialog.showRoom(device, room);
                    assertEquals(0, room.unread);
                } catch (Exception failure) { throw new AssertionError(failure); }
            });
            test.waitForIdleSync();
            SystemClock.sleep(500);
            test.runOnMainSync(() -> {
                View root = dialogs[0].getWindow().getDecorView();
                assertNotNull(find(root, "项目周报"));
                assertNull(find(root, "已完成"));
                assertFalse(find(root, "发送").isShown());
                assertTrue(find(root, "消息输入框，可按住转文字").isShown());
                capture(root, "studio");
                find(root, "添加附件").performClick();
            });
            test.waitForIdleSync();
            test.runOnMainSync(() -> {
                View root = dialogs[0].getWindow().getDecorView();
                assertTrue(find(root, "拍摄").isShown());
                capture(root, "studio-panel");
                dialogs[0].onBackPressed();
                assertTrue(dialogs[0].isShowing());
            });
        } finally {
            test.runOnMainSync(() -> {
                if (dialogs[0] != null) dialogs[0].dismiss();
                if (channels[0] != null) channels[0].close();
                host.finish();
            });
        }
    }

    @Test public void realTouchWaveformAndHorizontalRelease() {
        MarkdownPresentationTestActivity host = launch();
        try {
            java.util.List<VoiceHoldView.Action> events = new java.util.ArrayList<>();
            VoiceHoldView[] ref = new VoiceHoldView[1];
            test.runOnMainSync(() -> {
                VoiceHoldView hold = ref[0] = new VoiceHoldView(host, new VoiceHoldView.Listener() {
                    public boolean start(VoiceHoldView view) { return true; }
                    public void release(VoiceHoldView.Action action) { events.add(action); }
                });
                host.setContentView(hold, new ViewGroup.LayoutParams(-1, MaiChatTheme.dp(host,44)));
            });
            test.waitForIdleSync();
            test.runOnMainSync(() -> {
                VoiceHoldView hold = ref[0];
                for (int dx : new int[] {0, -80, 80, 0}) {
                    long time = SystemClock.uptimeMillis();
                    float center = hold.getWidth() / 2f;
                    android.view.MotionEvent down = android.view.MotionEvent.obtain(time, time, 0, center, 20, 0);
                    assertTrue(hold.dispatchTouchEvent(down));
                    down.recycle();
                    for (int n = 0; n < 23; n++) hold.amplitude(40 * (n % 8) * (n % 8) * (n % 8));
                    if (events.isEmpty()) capture(hold, "wave");
                    android.view.MotionEvent release = android.view.MotionEvent.obtain(time, time+400,
                        events.size() == 3 ? android.view.MotionEvent.ACTION_CANCEL : android.view.MotionEvent.ACTION_UP,
                        center + dx * host.getResources().getDisplayMetrics().density, 20, 0);
                    assertTrue(hold.dispatchTouchEvent(release));
                    release.recycle();
                }
            });
            assertEquals(java.util.Arrays.asList(VoiceHoldView.Action.SEND, VoiceHoldView.Action.CANCEL,
                VoiceHoldView.Action.DRAFT, VoiceHoldView.Action.CANCEL), events);
        } finally { test.runOnMainSync(host::finish); }
    }

    @Test public void syntheticStoragePreviewCanBeCancelled() throws Exception {
        MarkdownPresentationTestActivity host = launch();
        MaiChatStoragePanel[] panel = new MaiChatStoragePanel[1];
        File base = new File(host.getCacheDir(), "test-" + java.util.UUID.randomUUID());
        File cache = new File(base, "cache"), temp = new File(base, "temporary"), work = new File(base, "workspace");
        assertTrue(cache.mkdirs() && temp.mkdirs() && work.mkdirs());
        File sample = new File(cache, "demo.bin");
        try {
            try (FileOutputStream out = new FileOutputStream(sample)) { out.write(new byte[8192]); }
            assertTrue(sample.setLastModified(System.currentTimeMillis() - 3L * 86400000));
            Constructor<AIAssistantController.StorageRoots> ctor = AIAssistantController.StorageRoots.class
                .getDeclaredConstructor(File.class, File.class, File.class, BooleanSupplier.class);
            ctor.setAccessible(true);
            AIAssistantController.StorageRoots roots = ctor.newInstance(temp, cache, work, (BooleanSupplier)() -> true);
            test.runOnMainSync(() -> host.setContentView(panel[0] = new MaiChatStoragePanel(host, roots)));
            java.lang.reflect.Field field = MaiChatStoragePanel.class.getDeclaredField("confirmation");
            field.setAccessible(true);
            for (int i = 0; i < 80; i++) {
                SystemClock.sleep(100);
                boolean[] loaded = {false};
                test.runOnMainSync(() -> loaded[0] = find(panel[0], "预览清理") != null);
                if (loaded[0]) break;
            }
            test.runOnMainSync(() -> {
                assertNotNull(find(panel[0], "分类占用"));
                capture(panel[0], "storage");
                assertTrue(find(panel[0], "清理规则  ﹀").performClick());
                assertTrue(find(panel[0], "预览清理").performClick());
            });
            for (int i = 0; i < 80; i++) {
                SystemClock.sleep(100);
                test.waitForIdleSync();
                if (field.get(panel[0]) != null) break;
            }
            AlertDialog confirmation = (AlertDialog)field.get(panel[0]);
            assertNotNull(confirmation);
            test.runOnMainSync(() -> {
                assertTrue(confirmation.isShowing());
                confirmation.cancel();
            });
            test.waitForIdleSync();
            assertEquals(8192, sample.length());
        } finally {
            test.runOnMainSync(() -> {
                if (panel[0] != null) panel[0].close();
                host.finish();
            });
            sample.delete();
            cache.delete(); temp.delete(); work.delete(); base.delete();
        }
    }
}

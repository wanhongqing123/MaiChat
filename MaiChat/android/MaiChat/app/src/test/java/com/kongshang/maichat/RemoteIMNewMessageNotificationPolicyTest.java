// 文件作用：Android 本地测试；RemoteIMNewMessageNotificationPolicyTest
// 负责覆盖对应类的状态和数据行为，本文件给出其验证。 运行边界：仅供自动化验证使用，不作为正式 App 或 Agent
// 的用户功能入口。
// 覆盖场景：onlyNotifiesForFirstInsertionWhileInBackground、attachmentPreviewDoesNotExposeLocalPath、
// longTextIsTruncatedForLockScreenPrivacy。
package com.kongshang.maichat;

import static org.junit.Assert.assertEquals;
import static org.junit.Assert.assertFalse;
import static org.junit.Assert.assertTrue;

import org.junit.Test;

public class RemoteIMNewMessageNotificationPolicyTest {
    @Test
    public void messageQueuedWhileMutedDoesNotAlertAfterUnmuting() throws Exception {
        NotificationQueue queue = new NotificationQueue(true);
        queue.receive();
        queue.changeMode(false);
        queue.drain();
        assertEquals(0, queue.alerts);
        queue.receive();
        queue.drain();
        assertEquals(1, queue.alerts);
    }

    @Test
    public void modeRoundTripInvalidatesAnOlderQueuedAlert() throws Exception {
        NotificationQueue queue = new NotificationQueue(false);
        queue.receive();
        queue.changeMode(true);
        queue.changeMode(false);
        queue.drain();
        assertEquals(0, queue.alerts);
        queue.receive();
        queue.drain();
        assertEquals(1, queue.alerts);
    }

    private static final class NotificationQueue {
        final java.util.ArrayDeque<java.util.concurrent.Callable<Boolean>> pending = new java.util.ArrayDeque<>();
        boolean muted;
        long epoch;
        int alerts;
        NotificationQueue(boolean muted) { this.muted = muted; }
        void changeMode(boolean next) { if (muted != next) { muted = next; ++epoch; } }
        void receive() {
            boolean queuedMuted = muted;
            long queuedEpoch = epoch;
            pending.add(() -> deliveryAllowed(queuedMuted, queuedEpoch, muted, epoch));
        }
        void drain() throws Exception {
            while (!pending.isEmpty()) if (pending.remove().call()) ++alerts;
        }
    }

    private static boolean deliveryAllowed(boolean queuedMuted, long queuedEpoch,
                                          boolean currentMuted, long currentEpoch) throws Exception {
        return RemoteIMNewMessageNotificationPolicy.shouldNotify(
            true, false, queuedMuted, queuedEpoch, currentMuted, currentEpoch);
    }

    @Test
    public void doNotDisturbSuppressesNewMessagesWithoutChangingForegroundOrDuplicatePolicy() throws Exception {
        assertFalse(shouldNotify(true, false, true));
        assertFalse(shouldNotify(true, true, true));
        assertFalse(shouldNotify(false, false, true));
        assertFalse(shouldNotify(false, true, true));
    }

    @Test
    public void leavingDoNotDisturbAllowsOnlyTheNextNewBackgroundMessage() throws Exception {
        assertTrue(shouldNotify(true, false, false));
        assertFalse(shouldNotify(false, false, false));
        assertFalse(shouldNotify(true, true, false));
    }

    private static boolean shouldNotify(boolean inserted, boolean foreground, boolean dnd) throws Exception {
        return RemoteIMNewMessageNotificationPolicy.shouldNotify(inserted, foreground, dnd);
    }

    @Test
    public void onlyNotifiesForFirstInsertionWhileInBackground() {
        assertFalse(RemoteIMNewMessageNotificationPolicy.shouldNotify(false, false));
        assertFalse(RemoteIMNewMessageNotificationPolicy.shouldNotify(true, true));
        assertTrue(RemoteIMNewMessageNotificationPolicy.shouldNotify(true, false));
    }

    @Test
    public void attachmentPreviewDoesNotExposeLocalPath() {
        RemoteIMMessage image = new RemoteIMMessage(
            "peer", "android", "[图片消息] private.png",
            RemoteIMMessage.Direction.INCOMING,
            RemoteIMMessage.Status.RECEIVED,
            1,
            new RemoteIMImageAttachment("/private/token/private.png", 100, 80, 900),
            null
        );
        RemoteIMMessage captioned = new RemoteIMMessage(
            "peer", "android", "  请看这张图\n然后回复  ",
            RemoteIMMessage.Direction.INCOMING,
            RemoteIMMessage.Status.RECEIVED,
            2,
            new RemoteIMImageAttachment("/tmp/photo.png", 100, 80, 900),
            null
        );
        RemoteIMMessage sensitiveFile = new RemoteIMMessage(
            "peer", "android", "[文件消息] 2026年薪资表.xlsx",
            RemoteIMMessage.Direction.INCOMING,
            RemoteIMMessage.Status.RECEIVED,
            3,
            null,
            null,
            new RemoteIMFileAttachment(
                "/private/hr/2026年薪资表.xlsx",
                "2026年薪资表.xlsx",
                "application/vnd.openxmlformats-officedocument.spreadsheetml.sheet",
                1024
            )
        );

        assertEquals("图片消息", RemoteIMNewMessageNotificationPolicy.preview(image));
        assertFalse(RemoteIMNewMessageNotificationPolicy.preview(image).contains("/private"));
        assertEquals("请看这张图 然后回复", RemoteIMNewMessageNotificationPolicy.preview(captioned));
        assertEquals("文件消息", RemoteIMNewMessageNotificationPolicy.preview(sensitiveFile));
        assertFalse(RemoteIMNewMessageNotificationPolicy.preview(sensitiveFile).contains("薪资"));
        assertEquals(
            "3 条新消息：请看这张图 然后回复",
            RemoteIMNewMessageNotificationPolicy.aggregatedPreview(captioned, 3)
        );
    }

    @Test
    public void voiceAndVideoKeepTheirPlaceholdersAndOriginalText() {
        String caption = "**不是语音摘要**";
        RemoteIMMessage voice = new RemoteIMMessage("peer", "android", caption,
            RemoteIMMessage.Direction.INCOMING, RemoteIMMessage.Status.RECEIVED, 1, null,
            new RemoteIMVoiceAttachment("/private/clip.m4a", 8));
        assertEquals("2 条新消息：语音消息（8 秒）",
            RemoteIMNewMessageNotificationPolicy.aggregatedPreview(voice, 2));
        assertEquals(caption, voice.text());

        RemoteIMMessage video = new RemoteIMMessage("peer", "android", "[视频消息] private.mp4",
            RemoteIMMessage.Direction.INCOMING, RemoteIMMessage.Status.RECEIVED, 2, null, null)
            .withVideoAttachment(new RemoteIMVideoAttachment("/private/clip.mp4", "", 9, 10, 10, 100));
        assertEquals("视频消息", RemoteIMNewMessageNotificationPolicy.preview(video));
    }

    @Test
    public void longTextIsTruncatedForLockScreenPrivacy() {
        String longText = "x".repeat(200);
        RemoteIMMessage message = new RemoteIMMessage(
            "peer", "android", longText,
            RemoteIMMessage.Direction.INCOMING,
            RemoteIMMessage.Status.RECEIVED,
            4,
            null,
            null
        );

        String preview = RemoteIMNewMessageNotificationPolicy.preview(message);
        assertEquals(81, preview.length());
        assertTrue(preview.endsWith("…"));
    }
}

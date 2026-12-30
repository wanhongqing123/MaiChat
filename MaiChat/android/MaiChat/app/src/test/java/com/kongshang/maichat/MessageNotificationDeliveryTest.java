package com.kongshang.maichat;

import static org.junit.Assert.*;

import android.Manifest;
import android.app.Notification;
import android.app.NotificationManager;
import android.os.Looper;
import android.service.notification.StatusBarNotification;
import java.io.File;
import java.util.Map;
import java.util.concurrent.ExecutorService;
import java.util.concurrent.TimeUnit;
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

// Exercise the real background callbacks and both system notification styles without a login.
// The Android instrumented test covers the native parser itself.
@RunWith(RobolectricTestRunner.class)
@Config(sdk = 34, shadows = MessageNotificationDeliveryTest.Parser.class)
public class MessageNotificationDeliveryTest {
    @Implements(value = MaiNativeMarkdown.class, isInAndroidSdk = false)
    public static class Parser {
        @Implementation protected static MaiNativeMarkdown.Event[] parse(String source, boolean inline) {
            assertNotSame(Looper.getMainLooper(), Looper.myLooper());
            assertFalse(inline);
            assertEquals("**进度**", source);
            return new MaiNativeMarkdown.Event[]{new MaiNativeMarkdown.Event(
                MaiNativeMarkdown.TEXT, 0, 0, 0, 0, 0, 0, MaiNativeMarkdown.STRONG, false, "进度", "", "")};
        }
    }

    private MainActivity host;
    private RemoteIMSessionController session;
    private NotificationManager manager;
    private ExecutorService executor;

    @Before public void setUp() throws Exception {
        host = Robolectric.buildActivity(MainActivity.class).get();
        Shadows.shadowOf(host.getApplication()).grantPermissions(Manifest.permission.POST_NOTIFICATIONS);
        MaiChatPreferences.doNotDisturb(host, false);
        manager = host.getSystemService(NotificationManager.class);
        ReflectionHelpers.callInstanceMethod(host, "createMessageNotificationChannel");
        LocalSettingsStore settings = new LocalSettingsStore(new File(host.getCacheDir(), "settings"));
        settings.save(new RemoteIMSettings("owner"));
        session = new RemoteIMSessionController(settings, new LocalChatHistoryStore(new File(host.getCacheDir(), "history")));
        ReflectionHelpers.setField(host, "session", session);
        executor = ReflectionHelpers.getField(host, "mediaExecutor");
    }

    @After public void tearDown() {
        if (executor != null) executor.shutdownNow();
        manager.cancelAll();
    }

    private void drain() throws Exception {
        executor.submit(() -> {}).get(5, TimeUnit.SECONDS);
        Shadows.shadowOf(Looper.getMainLooper()).idle();
    }

    private RemoteIMMessage incoming() {
        return new RemoteIMMessage("peer", "owner", "**进度**", RemoteIMMessage.Direction.INCOMING,
                RemoteIMMessage.Status.RECEIVED, 1, null, null);
    }

    @Test public void privateAndGroupUseTheSamePreviewWithoutChangingCounts() throws Exception {
        Map<String, Integer> direct = ReflectionHelpers.getField(session, "unreadByUserId");
        Map<String, Integer> groups = ReflectionHelpers.getField(session, "unreadByGroupId");
        direct.put("peer", 2);
        groups.put("group", 3);
        RemoteIMMessage message = incoming();
        host.onNewIncomingMessage(message, false);
        host.onGroupArrival(new RemoteIMGroupMessage("id", "remote", "group", "peer", "**进度**", 1,
                RemoteIMGroupMessage.Status.RECEIVED));
        drain();
        assertEquals(2, manager.getActiveNotifications().length);
        for (StatusBarNotification item : manager.getActiveNotifications()) {
            Notification n = item.getNotification();
            String expected = n.number + " 条新消息：进度";
            assertTrue(n.number == 2 || n.number == 3);
            assertEquals(expected, n.extras.getCharSequence(Notification.EXTRA_TEXT).toString());
            assertEquals(expected, n.extras.getCharSequence(Notification.EXTRA_BIG_TEXT).toString());
        }
        assertEquals(2, session.unreadCount("peer"));
        assertEquals(3, session.groupUnreadCount("group"));
        assertEquals("**进度**", message.text());
    }

    @Test public void pendingPreviewCannotReplayAfterDoNotDisturb() throws Exception {
        host.onNewIncomingMessage(incoming(), false);
        MaiChatPreferences.doNotDisturb(host, true);
        MaiChatPreferences.doNotDisturb(host, false);
        drain();
        assertEquals(0, manager.getActiveNotifications().length);
    }

    @Test public void pendingPreviewDoesNotCrossAccounts() throws Exception {
        host.onNewIncomingMessage(incoming(), false);
        ReflectionHelpers.setField(session, "accountGeneration", session.accountGeneration() + 1);
        drain();
        assertEquals(0, manager.getActiveNotifications().length);
    }
}

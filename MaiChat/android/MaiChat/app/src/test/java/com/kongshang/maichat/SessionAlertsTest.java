package com.kongshang.maichat;

import static org.junit.Assert.*;
import android.Manifest;
import android.app.Application;
import android.app.Notification;
import android.app.NotificationChannel;
import android.app.NotificationManager;
import android.content.Intent;
import android.service.notification.StatusBarNotification;
import androidx.test.core.app.ApplicationProvider;
import org.json.JSONArray;
import org.json.JSONObject;
import org.junit.Before;
import org.junit.Test;
import org.junit.runner.RunWith;
import org.robolectric.RobolectricTestRunner;
import org.robolectric.Shadows;
import org.robolectric.annotation.Config;

@RunWith(RobolectricTestRunner.class)
@Config(sdk = 34)
public class SessionAlertsTest {
    private static final String CHANNEL = "owned";
    static final String A = "aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa";
    static final String B = "bbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbb";
    private Application app;
    private NotificationManager manager;

    @Before public void setup() {
        app = ApplicationProvider.getApplicationContext();
        Shadows.shadowOf(app).grantPermissions(Manifest.permission.POST_NOTIFICATIONS);
        MaiChatPreferences.doNotDisturb(app, false);
        manager = app.getSystemService(NotificationManager.class);
        manager.createNotificationChannel(new NotificationChannel(CHANNEL, CHANNEL, NotificationManager.IMPORTANCE_DEFAULT));
    }

    static JSONObject room(String route, String id, int count) throws Exception {
        return new JSONObject().put("id", id).put("title", "**same title**").put("online", true)
                .put("device_slot", "desktop").put("login_session_id", "login")
                .put("session_epoch", "epoch").put("notification_route", route).put("unread_count", count);
    }

    private SessionAlerts.Badge post(int a, int b, String key) throws Exception {
        JSONArray catalog = new JSONArray().put(room(A, "one", a)).put(room(B, "two", b));
        SessionAlerts.Badge badge = new SessionAlerts.Badge(catalog, true, key);
        SessionAlerts.update(app, CHANNEL, badge, true);
        return badge;
    }

    private Notification find(String route) {
        for (StatusBarNotification item : manager.getActiveNotifications())
            if (item.getTag().equals(SessionAlerts.ACTION + "/" + route)) return item.getNotification();
        return null;
    }

    @Test public void independentIntentsFoldOnlyTheirOwnRoomAndCleanByRoute() throws Exception {
        post(1, 0, A);
        post(1, 2, B);
        assertEquals(5, post(3, 2, A).total);
        assertEquals(2, manager.getActiveNotifications().length);
        assertEquals(3, find(A).number);
        // Creator alerts remain count-only, including for sessions with rich text titles.
        assertEquals("远端会话有 3 条未读消息", find(A).extras.getCharSequence(Notification.EXTRA_TEXT).toString());
        assertEquals(2, find(B).number);
        assertNotEquals(find(A).contentIntent, find(B).contentIntent);
        for (String route : new String[]{A, B}) {
            Intent open = new Intent(Shadows.shadowOf(find(route).contentIntent).getSavedIntent());
            assertEquals(MainActivity.class.getName(), open.getComponent().getClassName());
            assertEquals(route, SessionAlerts.consume(open, 1).key);
            assertNull(SessionAlerts.consume(open, 1));
        }
        SessionAlerts.update(app, CHANNEL, new SessionAlerts.Badge(new JSONArray(), false, ""), false);
        assertEquals(2, manager.getActiveNotifications().length);
        assertEquals(2, post(0, 2, "").total);
        assertNull(find(A));
        assertNotNull(find(B));
        post(0, 0, "");
        assertEquals(0, manager.getActiveNotifications().length);
    }

    @Test public void badAndAmbiguousRoutesNeverBecomeTargetsButKeepTheirUnread() throws Exception {
        JSONArray rows = new JSONArray().put(room(A, "one", 1)).put(room(A, "two", 2))
                .put(room(B.toUpperCase(java.util.Locale.ROOT), "bad", 4)).put(room("aa", "short", 8));
        SessionAlerts.Badge badge = new SessionAlerts.Badge(rows, true, A);
        assertEquals(15, badge.total);
        assertNull(SessionAlerts.resolve(rows, A));
        assertNull(SessionAlerts.resolve(rows, "aa"));
        assertNull(SessionAlerts.consume(new Intent(SessionAlerts.ACTION), 1));
        SessionAlerts.update(app, CHANNEL, badge, true);
        assertEquals(0, manager.getActiveNotifications().length);
    }

    @Test public void permissionForegroundAndDndNeverReplayOldAlerts() throws Exception {
        MaiChatPreferences.doNotDisturb(app, true);
        SessionAlerts.Badge badge = post(1, 0, A);
        MaiChatPreferences.doNotDisturb(app, false);
        SessionAlerts.update(app, CHANNEL, badge, false);
        assertNull(find(A));
        Shadows.shadowOf(app).denyPermissions(Manifest.permission.POST_NOTIFICATIONS);
        post(1, 2, B);
        assertNull(find(B));
        Shadows.shadowOf(app).grantPermissions(Manifest.permission.POST_NOTIFICATIONS);
        post(1, 2, "");
        assertEquals(0, manager.getActiveNotifications().length);
    }
}

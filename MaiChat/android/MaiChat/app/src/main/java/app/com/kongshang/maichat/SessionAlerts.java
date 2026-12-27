package com.kongshang.maichat;

import android.Manifest;
import android.app.NotificationManager;
import android.app.PendingIntent;
import android.content.Context;
import android.content.Intent;
import android.content.pm.PackageManager;
import android.net.Uri;
import android.os.Build;
import android.os.SystemClock;
import android.service.notification.StatusBarNotification;
import androidx.core.app.NotificationCompat;
import java.util.HashMap;
import java.util.HashSet;
import java.util.Map;
import java.util.Set;
import java.util.regex.Pattern;
import org.json.JSONArray;
import org.json.JSONObject;

// A route identifies one directory entry, never an authorization or a title.
// No account, message content or remote command is carried in the launch intent.
final class SessionAlerts {
    static final String ACTION = "maichat-session-summary";
    private static final String PREFIX = ACTION + "/";
    private static final String SCHEME = "maichat-session";
    private static final Pattern ROUTE = Pattern.compile("[0-9a-f]{64}");

    static String route(JSONObject row) {
        Object value = row == null ? null : row.opt("notification_route");
        return value instanceof String && ROUTE.matcher((String) value).matches() ? (String) value : "";
    }

    private static boolean present(JSONObject row, String name) {
        Object value = row.opt(name);
        return value instanceof String && !((String) value).trim().isEmpty();
    }

    private static boolean hasOwner(JSONObject row) {
        return present(row, "device_slot") && present(row, "login_session_id") && present(row, "id")
                && (present(row, "session_epoch") || present(row, "invoke_epoch"));
    }

    static JSONObject resolve(JSONArray catalog, String key) {
        if (key == null || !ROUTE.matcher(key).matches()) return null;
        JSONObject result = null;
        for (int i = 0; i < catalog.length(); i++) {
            JSONObject row = catalog.optJSONObject(i);
            if (!key.equals(route(row))) continue;
            if (result != null || !hasOwner(row)) return null;
            result = row;
        }
        return result;
    }

    // Published by the controller worker. Missing or ambiguous routes still
    // contribute to the global badge but cannot create actionable alerts.
    static final class Badge {
        final int total;
        final boolean catalogReady;
        final String notifyRoute;
        final Map<String, Integer> rooms = new HashMap<>();

        Badge(JSONArray rows, boolean ready, String notifyRoute) {
            long sum = 0;
            Set<String> duplicates = new HashSet<>();
            for (int i = 0; i < rows.length(); i++) {
                JSONObject room = rows.optJSONObject(i);
                if (room == null) continue;
                int count = Math.max(0, room.optInt("unread_count"));
                sum += count;
                String key = route(room);
                if (!key.isEmpty() && (!hasOwner(room) || rooms.put(key, count) != null)) duplicates.add(key);
            }
            for (String key : duplicates) rooms.remove(key);
            total = (int) Math.min(Integer.MAX_VALUE, sum);
            catalogReady = ready;
            this.notifyRoute = notifyRoute;
        }
    }

    static final class Tap {
        final String key;
        final int generation;
        final long deadline = SystemClock.elapsedRealtime() + 20000;
        volatile boolean canceled;
        boolean submitted;

        Tap(String key, int generation) {
            this.key = key;
            this.generation = generation;
        }

        boolean live() { return !canceled && SystemClock.elapsedRealtime() < deadline; }
    }

    static Tap consume(Intent intent, int generation) {
        if (!ACTION.equals(intent.getAction())) return null;
        Uri uri = intent.getData();
        intent.setAction(null).setData(null);
        if (uri == null || !SCHEME.equals(uri.getScheme())) return null;
        String key = uri.getEncodedSchemeSpecificPart();
        return key != null && ROUTE.matcher(key).matches() && uri.getFragment() == null
                ? new Tap(key, generation) : null;
    }

    // Reconcile against the OS so a process restart does not strand a prior
    // alert. Never treat the startup placeholder as an empty directory.
    static void update(Context context, String channel, Badge badge, boolean allowPost) {
        if (!badge.catalogReady) return;
        NotificationManager manager = context.getSystemService(NotificationManager.class);
        if (manager == null) return;
        for (StatusBarNotification item : manager.getActiveNotifications()) {
            String tag = item.getTag();
            if (item.getId() != 1 || tag == null) continue;
            if (ACTION.equals(tag) || (tag.startsWith(PREFIX)
                    && badge.rooms.getOrDefault(tag.substring(PREFIX.length()), 0) == 0))
                manager.cancel(tag, 1);
        }
        String key = badge.notifyRoute;
        int count = badge.rooms.getOrDefault(key, 0);
        if (!allowPost || count == 0 || MaiChatPreferences.doNotDisturb(context)
                || (Build.VERSION.SDK_INT >= 33 && context.checkSelfPermission(Manifest.permission.POST_NOTIFICATIONS)
                    != PackageManager.PERMISSION_GRANTED)) return;
        // PendingIntent equality ignores extras. Use the complete validated
        // identifier for both Android intent matching and notification folding.
        Intent open = new Intent(context, MainActivity.class).setAction(ACTION)
                .setData(Uri.fromParts(SCHEME, key, null))
                .addFlags(Intent.FLAG_ACTIVITY_CLEAR_TOP | Intent.FLAG_ACTIVITY_SINGLE_TOP);
        PendingIntent tap = PendingIntent.getActivity(context, 0, open,
                PendingIntent.FLAG_UPDATE_CURRENT | PendingIntent.FLAG_IMMUTABLE);
        try {
            manager.notify(PREFIX + key, 1, new NotificationCompat.Builder(context, channel)
                    .setSmallIcon(R.drawable.ic_notification).setContentTitle("创作中心")
                    .setContentText("远端会话有 " + count + " 条未读消息").setContentIntent(tap)
                    .setAutoCancel(true).setOnlyAlertOnce(true).setNumber(count).build());
        } catch (SecurityException denied) { /* Permission was revoked after the check. */ }
    }
}

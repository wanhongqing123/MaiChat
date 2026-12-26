package com.kongshang.maichat;

import android.content.Context;
import android.content.SharedPreferences;
import java.util.function.BooleanSupplier;

// Composition only. No credentials or installation grants are preferences.
final class ChatStartup {
    private static final String KEY = "next_chat_route";
    private static final String[] KEYS = {"tencent", "maiim"};
    private static final String[] LABELS = {"腾讯 IM", "MaiIM"};
    private static volatile int active = StudioNative.UNSUPPORTED;

    static void initialize(Context context) {
        String override = System.getenv("MAICHAT_IM_TRANSPORT");
        active = StudioNative.startupRoute(override == null || override.isEmpty() ? KEYS[next(context)] : override);
    }

    private static SharedPreferences store(Context context) {
        return context.getSharedPreferences("chat_startup", Context.MODE_PRIVATE);
    }

    static String[] options() { return new String[]{"腾讯 IM（默认）", "MaiIM"}; }
    static int next(Context context) { return KEYS[1].equals(store(context).getString(KEY, KEYS[0])) ? 1 : 0; }
    static void save(Context context, int option) {
        store(context).edit().putString(KEY, KEYS[option]).apply();
    }
    static String summary(Context context) {
        int index = active == StudioNative.TENCENT ? 0 : active == StudioNative.MAIIM ? 1 : -1;
        String label = index < 0 ? "不可用" : LABELS[index];
        int pending = next(context);
        return pending == index ? label : label + "（重启后 " + LABELS[pending] + "）";
    }

    static String relayTransport() {
        if (!"1".equals(System.getenv("MAICHAT_SESSION_RELAY"))) return "";
        return active == StudioNative.MAIIM ? KEYS[1] : active == StudioNative.TENCENT ? KEYS[0] : "";
    }

    static ChatTransport bind(Context context, RemoteIMClient account, String login, StudioPhone.Mail mail,
                              ChatTransport.Receiver events, BooleanSupplier current) {
        switch (active) {
            case StudioNative.TENCENT: return account;
            case StudioNative.MAIIM: return new MaiIMChat(login, mail, events, current, StudioNative::chatStep,
                new MaiIMAttachments(RemoteIMMediaPaths.forApp(context), StudioObjects::transfer, current));
            default: return ChatTransport.UNAVAILABLE;
        }
    }
}

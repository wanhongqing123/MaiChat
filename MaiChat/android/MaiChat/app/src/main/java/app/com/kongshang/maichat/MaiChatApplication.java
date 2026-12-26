package com.kongshang.maichat;

import android.app.Application;

// Resolve the ordinary route before any Activity, login or background service.
// The handset may edit the next preference without rebinding a live account.
public final class MaiChatApplication extends Application {
    @Override public void onCreate() {
        super.onCreate();
        ChatStartup.initialize(this);
    }
}

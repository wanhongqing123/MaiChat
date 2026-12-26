package com.kongshang.maichat;

import android.content.Context;

// Bind the ordinary and legacy Studio adapter only at the composition root.
final class IMClients {
    private IMClients() {}

    static boolean supportsOrdinary(String scope, String kind) {
        return StudioNative.route(scope, "tencent", kind, false) == StudioNative.TENCENT;
    }

    static RemoteIMClient ordinary(Context context, RemoteIMClient.Listener listener) {
        return new TencentIMClient(context, listener);
    }
}

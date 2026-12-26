package com.kongshang.maichat;

import android.content.Context;

// The production composition root is immutable. A controller may supply a
// different factory without replacing the transports of another login.
interface IMClients {
    IMClients DEFAULT = new IMClients() {};

    static boolean supportsOrdinary(String scope, String kind) {
        return StudioNative.route(scope, "tencent", kind, false) == StudioNative.TENCENT;
    }

    default RemoteIMClient ordinary(Context context, RemoteIMClient.Listener listener) {
        return new TencentIMClient(context, listener);
    }

    default ChatTransport chat(Context context, RemoteIMClient account, String login, StudioPhone.Mail api,
                               ChatTransport.Receiver receiver, java.util.function.BooleanSupplier current) {
        return ChatStartup.bind(context, account, login, api, receiver, current);
    }

    default StudioChannel.Policy studioPolicy() { return StudioNative::route; }

    default SessionTransport sessions(Context context, AIAssistantController host, MaiChatAuthClient auth) {
        return new AndroidSessionSyncCoordinator(context, host, auth);
    }

    default StudioTransport studio(StudioTransport.Receiver receiver, android.os.Handler main, StudioPhone phone,
            org.json.JSONObject roster, java.util.Collection<StudioInbox.Device> devices, java.io.File directory,
            String account, String login, String lifetime, java.util.function.BooleanSupplier current,
            StudioChannel.Transport push, StudioChannel.Policy policy) {
        StudioMailbox mail = null;
        if (devices.stream().anyMatch(StudioInbox.Device::journaled)) {
            mail = new StudioMailbox(receiver, main, phone, roster, devices, directory, account, login, lifetime, current);
            receiver.enqueueMail(mail::open);
        }
        return new StudioRoutes(policy, new TencentStudio(receiver, login, main, current, push), mail);
    }
}

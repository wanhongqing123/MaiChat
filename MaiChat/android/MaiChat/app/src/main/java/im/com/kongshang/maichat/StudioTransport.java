package com.kongshang.maichat;

import android.os.Handler;
import java.io.File;
import java.io.IOException;
import java.util.Collection;
import java.util.List;
import java.util.function.BooleanSupplier;
import java.util.function.Consumer;
import org.json.JSONObject;

// Both adapters belong to one validated roster. Only the selected adapter may
// consume an operation, even if delivery is uncertain or the roster expires.
public interface StudioTransport extends AutoCloseable {
    interface Receiver {
        void received(String login, String peer, StudioFrame frame, StudioInbox.Download download);
        void committed(StudioInbox.Device device, StudioStore.Entry entry);
        void restore(StudioInbox.Device device, List<StudioStore.Entry> history);
        void filePending(StudioInbox.Device device, StudioFrame frame);
        void mailError(String message);
        void enqueueMail(Runnable task);
        boolean foreground();
        void refresh();
    }
    interface Factory {
        StudioTransport open(Receiver receiver, Handler main, StudioPhone phone, JSONObject roster,
            Collection<StudioInbox.Device> devices, File directory, String account, String login,
            String lifetime, BooleanSupplier current, StudioChannel.Transport push, StudioChannel.Policy policy);
    }
    void send(StudioInbox.Device device, StudioFrame frame, StudioFiles file, Consumer<String> done) throws Exception;
    // Push belongs only to the chat SDK. Native mail has a separate committed
    // event after the original and its journal entry are both durable.
    default void push(String login, String peer, StudioFrame frame, StudioInbox.Download download) {}
    default boolean resume() { return false; }
    @Override default void close() {}
}

final class StudioRoutes implements StudioTransport {
    // Diagnostic installation restriction is independent of ordinary IM.
    // Never rewrite the authenticated transport to satisfy a preference.
    private static final String REQUIRED = System.getenv("MAICHAT_STUDIO_TRANSPORT");

    static boolean journaled(String channel) { return "maiim".equals(channel); }

    static void verifyInstallation(JSONObject roster, String id, String peer, String channel,
                                   String grant, boolean legacy) throws Exception {
        if (journaled(channel)) {
            if (legacy || !peer.equals(roster.getJSONObject("peers").opt(id))
                || (roster.optInt("delivery_version") >= 2 && !StudioFrame.validId(grant))
                || (!grant.isEmpty() && !grant.equals(roster.getJSONObject("grants").opt(id))))
                throw new IOException("设备通道或授权不匹配");
        } else if (!"tencent".equals(channel) && !(legacy && channel.isEmpty())) {
            throw new IOException("不支持该设备的消息通道");
        } else if (!legacy && roster.getJSONObject("peers").has(id)) {
            throw new IOException("设备通道冲突");
        }
    }

    // Validate every record before filtering. A mixed roster must retain
    // authorized peers on the requested route without rewriting a grant.
    static boolean selected(String channel, String required) {
        return required == null || required.isEmpty() || "auto".equals(required)
            || required.equals(channel.isEmpty() ? "tencent" : channel);
    }

    static boolean selected(String channel) {
        return selected(channel, REQUIRED);
    }

    private final StudioChannel.Policy policy;
    private final StudioTransport tencent, maiim;

    StudioRoutes(StudioChannel.Policy policy, StudioTransport tencent, StudioTransport maiim) {
        this.policy = policy;
        this.tencent = tencent;
        this.maiim = maiim;
    }

    @Override public void send(StudioInbox.Device device, StudioFrame frame, StudioFiles file,
                               Consumer<String> done) throws Exception {
        // A decision cannot fall back to a chat message on an old route.
        if (frame.approval != null && (frame.approval.device != device || !device.journaled() || file != null))
            throw new IOException("审批授权已变更");
        String kind = file == null ? "custom" : file.info.kind;
        int route = policy.route("studio", device.transport, kind, device.legacy);
        StudioTransport selected = device.journaled()
            ? (route == StudioNative.MAIIM ? maiim : null)
            : (route == StudioNative.TENCENT ? tencent : null);
        if (selected == null) throw new IOException("当前设备不支持此消息，请升级应用或重新授权");
        selected.send(device, frame, file, done);
    }

    @Override public void push(String login, String peer, StudioFrame frame, StudioInbox.Download download) {
        tencent.push(login, peer, frame, download);
    }

    @Override public boolean resume() { return maiim != null && maiim.resume(); }
    @Override public void close() {
        tencent.close();
        if (maiim != null) maiim.close();
    }
}

final class TencentStudio implements StudioTransport {
    private final Receiver receiver;
    private final String login;
    private final Handler main;
    private final BooleanSupplier current;
    private final StudioChannel.Transport push;

    TencentStudio(Receiver receiver, String login, Handler main, BooleanSupplier current, StudioChannel.Transport push) {
        this.receiver = receiver;
        this.login = login;
        this.main = main;
        this.current = current;
        this.push = push;
    }

    @Override public void send(StudioInbox.Device device, StudioFrame frame, StudioFiles file,
                               Consumer<String> done) throws Exception {
        push.send(login, device.peer, frame.encode(), file == null ? null : file.original, frame,
            () -> current.getAsBoolean() && device.active(),
            success -> main.post(() -> {
                if (current.getAsBoolean() && device.active()) done.accept(success ? "已发送，等待回执" : "未确认送达");
            }));
    }

    @Override public void push(String sdkLogin, String sender, StudioFrame frame, StudioInbox.Download download) {
        if (current.getAsBoolean() && login.equals(sdkLogin)) receiver.received(sdkLogin, sender, frame, download);
    }
}

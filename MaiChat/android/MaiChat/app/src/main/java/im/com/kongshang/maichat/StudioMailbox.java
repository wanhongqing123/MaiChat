package com.kongshang.maichat;

import android.os.Handler;
import java.io.File;
import java.io.IOException;
import java.nio.file.Files;
import java.nio.file.StandardCopyOption;
import java.util.LinkedHashMap;
import java.util.Map;
import java.util.function.BooleanSupplier;
import java.util.function.Consumer;
import org.json.JSONArray;
import org.json.JSONObject;

// Worker-owned mailbox for one validated roster. Never dispatch an input
// projection to an Agent. The only consumer is the existing StudioInbox.
final class StudioMailbox implements StudioTransport {
    private final StudioPhone phone;
    private final JSONObject roster;
    private final String account, login;
    private final File directory;
    private final Map<String,StudioInbox.Device> devices = new LinkedHashMap<>();
    private final BooleanSupplier current;
    private final Handler main;
    private final StudioTransport.Receiver channel;
    private final String lifetime;
    private StudioStore store;
    private MaiIMAdapter adapter;
    private int failures;
    private volatile boolean unavailable;
    // Scheduled only from the main thread; never issue a second concurrent poll.
    private boolean paused;
    @Override public boolean resume() {
        if (paused && current.getAsBoolean()) {
            paused = false;
            channel.enqueueMail(this::poll);
        }
        return true;
    }

    StudioMailbox(StudioTransport.Receiver channel, Handler main, StudioPhone phone, JSONObject roster,
                  java.util.Collection<StudioInbox.Device> rosterDevices, File directory, String account, String login,
                  String lifetime, BooleanSupplier current) {
        this.channel = channel;
        this.main = main;
        this.phone = phone;
        this.roster = roster;
        this.directory = directory;
        this.account = account;
        this.login = login;
        this.lifetime = lifetime;
        this.current = current;
        for (StudioInbox.Device d : rosterDevices)
            if (d.journaled()) devices.put(d.id, d);
    }

    private String scope(StudioInbox.Device device) throws IOException {
        return StudioStore.scope(account, device, lifetime);
    }

    private void publish(StudioInbox.Device device, StudioStore.Entry entry) {
        main.post(() -> {
            if (current.getAsBoolean() && device.active())
                channel.committed(device, entry);
        });
    }

    void open() {
        if (!current.getAsBoolean()) return;
        try {
            store = new StudioStore(directory, login);
            store.open();
            adapter = new MaiIMAdapter(roster, phone.mail, phone.objects, current);
            for (StudioInbox.Device d : devices.values()) {
                java.util.List<StudioStore.Entry> entries = store.history(scope(d));
                main.post(() -> { if (current.getAsBoolean()) channel.restore(d, entries); });
            }
        } catch (Exception | LinkageError e) {
            unavailable = true;
            close();
            main.post(() -> { if (current.getAsBoolean()) channel.mailError("无法启用 MaiIM，请检查授权、存储或应用版本"); });
            return;
        }
        poll();
    }

    private void poll() {
        if (!current.getAsBoolean() || adapter == null) return;
        long delay = 3000;
        boolean refresh = false;
        try {
            JSONObject page = adapter.poll();
            JSONArray messages = page.getJSONArray("messages");
            JSONArray committed = new JSONArray(), deferred = new JSONArray();
            for (int i = 0; i < messages.length(); i++) {
                if (!current.getAsBoolean()) return;
                JSONObject item = messages.getJSONObject(i);
                try {
                    if (accept(item)) committed.put(item.getString("id"));
                    else refresh = true;
                } catch (Exception failure) {
                    // A broken attachment cannot acknowledge or block its neighbours.
                    deferred.put(item.getString("id"));
                }
            }
            adapter.settle(committed, false);
            if (page.optInt("delivery_version") >= 2) adapter.settle(deferred, true);
            refresh |= page.optBoolean("needs_roster");
            if (page.optBoolean("more")) delay = 50;
            failures = 0;
        } catch (Exception failure) {
            if (failure instanceof MaiIMAdapter.Failure) {
                MaiIMAdapter.Failure error = (MaiIMAdapter.Failure)failure;
                refresh = error.status == 401 || error.status == 403 || "expired".equals(error.reason);
            }
            delay = Math.min(30000, 1500L << Math.min(5, ++failures));
        }
        boolean reload = refresh;
        main.postDelayed(() -> {
            if (!current.getAsBoolean()) return;
            if (!channel.foreground()) { paused = true; return; }
            if (reload) channel.refresh();
            else channel.enqueueMail(this::poll);
        }, reload ? 3000 : delay);
    }

    private boolean accept(JSONObject item) throws Exception {
        boolean projection = item.optBoolean("projection");
        JSONObject data = item.getJSONObject("frame");
        StudioFrame.Attachment info = item.has("attachment") ? StudioFrame.metadata(item.getJSONObject("attachment")) : null;
        StudioFrame frame = StudioFrame.decode(data, info, projection);
        StudioInbox.Device device = devices.get(frame.device);
        if (device == null || !device.active() || !(projection ? login : device.peer).equals(item.getString("sender"))
            || (!device.grant.isEmpty() && !device.grant.equals(item.optString(projection ? "target_grant" : "source_grant"))))
            return false;
        String scope = scope(device);
        if (store.committed(scope, frame, projection)) return true;
        StudioFiles file = null;
        try {
            if (info != null) {
                file = store.allocate(info);
                adapter.download(item, file, device::active);
            }
            if (!current.getAsBoolean() || !device.active()) throw new IOException("设备授权已失效");
            StudioStore.Entry entry = new StudioStore.Entry(frame, projection, file, "已发送，等待回执");
            store.save(scope, device.expires, data, entry);
            file = null; // The committed row now owns its verified private original.
            publish(device, entry);
            return true;
        } catch (Exception failure) {
            if (info != null) main.post(() -> {
                if (current.getAsBoolean()) channel.filePending(device, frame);
            });
            throw failure;
        } finally {
            if (file != null) file.remove();
        }
    }

    @Override public void send(StudioInbox.Device device, StudioFrame frame, StudioFiles upload,
                               Consumer<String> complete) throws Exception {
        if (unavailable) throw new IOException("MaiIM 不可用，请刷新设备列表");
        frame.outgoing();
        channel.enqueueMail(() -> sendOnWorker(device, frame, upload, complete));
    }

    private void sendOnWorker(StudioInbox.Device device, StudioFrame frame, StudioFiles upload, Consumer<String> complete) {
        boolean input = "input".equals(frame.kind);
        String state = "发送失败";
        StudioFiles file = null;
        boolean stored = false;
        try {
            if (!current.getAsBoolean() || adapter == null || devices.get(device.id) != device || !device.active())
                throw new IOException("设备授权已失效");
            String scope = scope(device);
            if (input) {
                if (upload != null) {
                    file = store.allocate(upload.info);
                    Files.copy(upload.original.toPath(), file.original.toPath(), StandardCopyOption.REPLACE_EXISTING);
                }
                store.save(scope, device.expires, frame.outgoing(),
                    new StudioStore.Entry(frame, true, file, "未确认送达"));
                stored = true;
            }
            adapter.send(frame, file, () -> device.active() && (frame.approval == null ||
                (frame.approval.device == device && frame.approval.active())));
            state = "已发送，等待回执";
        } catch (MaiIMAdapter.Failure failure) {
            if (failure.uncertain) state = "未确认送达";
            else if ("unsupported".equals(failure.reason)) state = "此设备不支持该消息";
        } catch (Exception failure) {
            if (stored) state = "未确认送达";
        } finally {
            if (stored) {
                try { store.sent(scope(device), frame, state); }
                catch (Exception ignored) { /* Never resubmit an uncertain operation. */ }
            } else if (file != null) file.remove();
        }
        String result = state;
        main.post(() -> {
            if (current.getAsBoolean() && device.active()) complete.accept(result);
        });
    }

    @Override public void close() {
        if (adapter != null) adapter.close();
        if (store != null) store.close();
        adapter = null;
        store = null;
    }
}

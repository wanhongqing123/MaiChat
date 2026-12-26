package com.kongshang.maichat;

import android.os.Handler;
import android.os.Looper;
import java.io.File;
import java.io.IOException;
import java.util.ArrayList;
import java.util.List;
import java.util.UUID;
import java.util.concurrent.Executor;
import java.util.function.Consumer;
import java.util.function.BooleanSupplier;
import org.json.JSONObject;

// One UI inbox per phone login. MaiIM deliveries commit to the private journal
// before projection. SDK workers never access the UI's mutable maps.
final class StudioChannel {
    interface Policy {
        int route(String scope, String transport, String kind, boolean legacy);
    }
    interface Transport {
        void send(String login, String peer, byte[] bytes, File file, StudioFrame frame,
                  BooleanSupplier authorized, Consumer<Boolean> done);
    }
    final StudioInbox inbox = new StudioInbox();
    final File folder;
    private final String login, account;
    private final BooleanSupplier sessionCurrent;
    private final StudioPhone phone;
    private final Transport transport;
    private final Policy policy;
    final Executor io;
    private final Handler main = new Handler(Looper.getMainLooper());
    private final String lifetime = UUID.randomUUID().toString();
    private final File privateRoot;
    private final java.util.concurrent.ExecutorService mailWorker;
    private StudioMailbox mailbox;
    private boolean foreground = true;
    boolean foreground() { return foreground; }
    private int loadErrors;

    void enqueueMail(Runnable task) {
        if (!closed) mailWorker.execute(task);
    }

    void mailError(String message) {
        error = message;
        for (StudioInbox.Device device : inbox.devices.values())
            if (device.nativeDelivery()) device.error = message;
        update();
    }

    void filePending(StudioInbox.Device device, StudioFrame frame) {
        if (!inbox.current(device)) return;
        StudioInbox.Room room = device.room(frame.session);
        if (!room.seen.contains(frame.id) && room.pendingFiles.put(frame.id, frame.file.name) == null) update();
    }

    void restore(StudioInbox.Device device, List<StudioStore.Entry> entries) {
        if (!inbox.current(device)) return;
        for (StudioStore.Entry entry : entries) {
            String kind = entry.frame.kind;
            if (!"changed".equals(kind) && !"session".equals(kind) && !"end".equals(kind))
                inbox.project(device, entry, true);
        }
        if (!entries.isEmpty()) update();
    }

    void committed(StudioInbox.Device device, StudioStore.Entry entry) {
        StudioFrame f = entry.frame;
        if ("changed".equals(f.kind) || "session".equals(f.kind) || "end".equals(f.kind)) {
            if (inbox.apply(device, f, null) && "changed".equals(f.kind)) list(device);
        } else inbox.project(device, entry, false);
        update();
    }

    private void retireMailbox() {
        ++rosterEpoch;
        canSend = false;
        if (mailbox != null) {
            // A directory refresh may retire an in-flight upload before its
            // callback. Never leave a permanent spinner or repeat the send.
            for (StudioInbox.Device d : inbox.devices.values()) if (d.nativeDelivery())
                for (StudioInbox.Room r : d.rooms.values()) for (StudioInbox.Turn t : r.turns)
                    if ("发送中".equals(t.status)) t.status = "未确认送达";
            mailWorker.execute(mailbox::close);
            mailbox = null;
        }
    }

    void foreground(boolean active) {
        if (foreground == active || closed) return;
        foreground = active;
        if (active && !loading) {
            if (mailbox != null) mailbox.resume();
            else refresh();
        }
    }
    private final List<Runnable> pendingShares = new ArrayList<>();
    private volatile long rosterEpoch;
    private volatile boolean closed;
    private volatile boolean canSend;
    boolean loading;
    String error;
    Runnable changed;
    // Contacts stays mounted behind the session dialog. Give it an independent
    // observer, removed on detach, so closing a dialog cannot lose badge updates.
    Runnable contactsChanged;
    boolean rosterRequested;

    StudioChannel(StudioPhone phone, String account, String login, BooleanSupplier sessionCurrent,
                  Transport transport, File cache, Executor io) {
        this(phone, account, login, sessionCurrent, transport, cache, cache, io);
    }

    StudioChannel(StudioPhone phone, String account, String login, BooleanSupplier sessionCurrent,
                  Transport transport, File cache, File privateRoot, Executor io) {
        this(phone, account, login, sessionCurrent, transport, cache, privateRoot, io, StudioNative::route);
    }

    StudioChannel(StudioPhone phone, String account, String login, BooleanSupplier sessionCurrent,
                  Transport transport, File cache, File privateRoot, Executor io, Policy policy) {
        this.privateRoot = privateRoot;
        this.policy = policy;
        mailWorker = java.util.concurrent.Executors.newSingleThreadExecutor();
        this.phone = phone;
        this.account = account;
        this.login = login;
        this.sessionCurrent = sessionCurrent;
        this.transport = transport;
        this.io = io;
        folder = new File(cache, "studio-" + UUID.randomUUID());
    }

    boolean current() {
        return !closed && sessionCurrent.getAsBoolean();
    }

    void close() {
        if (closed) return;
        closed = true;
        retireMailbox();
        mailWorker.shutdown();
        main.removeCallbacksAndMessages(null);
        inbox.reset();
        pendingShares.clear();
        update();
        changed = null;
        contactsChanged = null;
        io.execute(() -> {
            File[] directories = folder.listFiles();
            if (directories != null) for (File directory : directories) {
                File[] files = directory.listFiles();
                if (files != null) for (File file : files) file.delete();
                directory.delete();
            }
            folder.delete();
        });
    }

    private void update() {
        if (changed != null) changed.run();
        if (contactsChanged != null) contactsChanged.run();
    }

    void refresh() {
        if (loading || !current()) return;
        rosterRequested = true;
        loading = true;
        error = null;
        update();
        io.execute(() -> {
            StudioPhone.Reply data;
            try { data = phone.roster(); } catch (Exception unavailable) { data = null; }
            StudioPhone.Reply result = data;
            main.post(() -> {
                if (!current()) return;
                loading = false;
                retireMailbox();
                // A transport failure must not erase completed work. Keep the old rows
                // inaccessible to new sends until a fresh roster confirms their identities.
                if (result == null) {
                    pendingShares.clear();
                    error = "设备列表加载失败，请刷新重试";
                    if (phone.mail != null) {
                        long failedEpoch = rosterEpoch;
                        main.postDelayed(() -> {
                            if (foreground && current() && failedEpoch == rosterEpoch) refresh();
                        }, Math.min(60000, 2000L << Math.min(5, ++loadErrors)));
                    }
                    update();
                    return;
                }
                try {
                    inbox.install(result.body, account, login, result.status == 404);
                    if (inbox.mock) throw new IOException();
                    loadErrors = 0;
                    canSend = true;
                    if (inbox.devices.values().stream().anyMatch(StudioInbox.Device::nativeDelivery)) {
                        long epoch = rosterEpoch;
                        mailbox = new StudioMailbox(this, main, phone, result.body, privateRoot, account, login,
                            lifetime, () -> current() && canSend && epoch == rosterEpoch);
                        enqueueMail(mailbox::open);
                    }
                } catch (Exception invalid) {
                    inbox.reset();
                    error = "设备列表加载失败，请刷新重试";
                }
                List<Runnable> waiting = new ArrayList<>(pendingShares);
                pendingShares.clear();
                if (canSend) for (Runnable deliver : waiting) deliver.run();
                update();
            });
        });
    }

    private void transmit(StudioInbox.Device device, StudioFrame frame, StudioFiles file,
                          Consumer<String> done) throws Exception {
        if (!current() || !inbox.current(device) || !canSend || loading)
            throw new IOException("设备授权已失效或正在刷新，请稍后重试");
        String kind = file == null ? "custom" : file.info.kind;
        int route = policy.route("studio", device.transport, kind, device.legacy);
        if (route == StudioNative.MAIIM && mailbox != null && device.nativeDelivery()) {
            if (mailbox.unavailable()) throw new IOException("MaiIM 不可用，请刷新设备列表");
            frame.outgoing();
            StudioMailbox active = mailbox;
            enqueueMail(() -> active.send(device, frame, file, done));
            return;
        }
        if (route != StudioNative.TENCENT || device.nativeDelivery())
            throw new IOException("当前设备不支持此消息，请升级应用或重新授权");
        byte[] bytes = frame.encode();
        long epoch = rosterEpoch;
        transport.send(login, device.peer, bytes, file == null ? null : file.original, frame,
            () -> current() && canSend && epoch == rosterEpoch && device.active(),
            success -> main.post(() -> {
                if (current() && inbox.current(device)) done.accept(success && epoch == rosterEpoch ? "已发送，等待回执" : "未确认送达");
            }));
    }

    void list(StudioInbox.Device device) {
        if (!current() || !inbox.current(device) || device.listing != null) return;
        try {
            StudioFrame f = device.list();
            Runnable timeout = () -> {
                if (!current() || !inbox.current(device) || !f.id.equals(device.listing)) return;
                device.timeout(f.id);
                update();
            };
            transmit(device, f, null, ok -> { if (!"已发送，等待回执".equals(ok)) timeout.run(); });
            main.postDelayed(timeout, 12000);
        } catch (Exception failure) {
            device.listing = null;
            device.error = "无法获取会话，请刷新重试";
        }
        update();
    }

    void submit(StudioInbox.Device d, StudioInbox.Room room, String text, StudioFiles file) throws Exception {
        if (!current() || !inbox.current(d) || !d.sessions.containsKey(room.id)
            || d.rooms.get(room.id) != room) throw new IOException("请重新选择会话");
        StudioFrame f = StudioFrame.input(d.id, room.id, text, file == null ? null : file.info);
        StudioInbox.Turn turn = new StudioInbox.Turn(f);
        turn.upload = file;
        transmit(d, f, file, ok -> {
            if ("发送中".equals(turn.status)) turn.status = ok;
            update();
        });
        room.turns.add(turn);
        update();
    }

    void receive(String sdkLogin, String sender, StudioFrame frame, StudioInbox.Download download) {
        if (!current() || !login.equals(sdkLogin)) return;
        StudioInbox.Device device = inbox.devices.get(frame.device);
        // A previously unseen proactive share may precede opening Contacts. Resolve the
        // grant once, before invoking the SDK download closure. Never refresh on unknown text.
        if ((download != null && frame.replyTo == null && !inbox.current(device)) || loading) {
            if (pendingShares.size() >= 32) return;
            pendingShares.add(() -> accept(sdkLogin, sender, frame, download));
            refresh();
        } else accept(sdkLogin, sender, frame, download);
    }

    private void accept(String sdkLogin, String sender, StudioFrame frame, StudioInbox.Download download) {
        if (!current() || !canSend || !inbox.receive(sdkLogin, sender, frame, download)) return;
        StudioInbox.Device d = inbox.devices.get(frame.device);
        if ("changed".equals(frame.kind)) { list(d); return; }
        if (download != null) {
            StudioInbox.Room room = d.room(frame.session);
            StudioInbox.Turn turn = frame.replyTo == null ? room.turns.get(room.turns.size()-1) : room.find(frame.replyTo);
            fetch(d, turn.files.get(turn.files.size()-1));
        }
        update();
    }

    void fetch(StudioInbox.Device device, StudioInbox.Shared entry) {
        if (!current() || !inbox.current(device) || entry.download == null) return;
        StudioInbox.Download download = entry.download;
        StudioFiles target;
        try { target = new StudioFiles(folder, entry.frame.file); }
        catch (IOException failure) { entry.error = "无法准备下载"; update(); return; }
        entry.download = null;
        entry.error = null;
        update();
        download.start(target.original, ok ->
            main.post(() -> verifyDownload(device, entry, target, download, ok)));
    }

    private void verifyDownload(StudioInbox.Device device, StudioInbox.Shared entry,
                                StudioFiles target, StudioInbox.Download download, boolean ok) {
        if (!current() || !inbox.current(device)) { target.remove(); return; }
        io.execute(() -> {
            boolean verified = false;
            if (ok) try { target.verify(); verified = true; } catch (IOException ignored) {}
            boolean success = verified;
            main.post(() -> {
                if (!current() || !inbox.current(device)) { target.remove(); return; }
                if (success) entry.local = target;
                else {
                    target.remove();
                    entry.error = "附件下载失败";
                    entry.download = download;
                }
                update();
            });
        });
    }
}

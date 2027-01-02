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
final class StudioChannel implements WorkstationChannel, StudioTransport.Receiver {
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
    private StudioTransport routes;
    private final StudioTransport.Factory factory;
    private boolean foreground = true;
    @Override public boolean foreground() { return foreground; }
    private int loadErrors;

    @Override public void enqueueMail(Runnable task) {
        if (!closed) mailWorker.execute(task);
    }

    @Override public void mailError(String message) {
        error = message;
        for (StudioInbox.Device device : inbox.devices.values())
            if (device.journaled()) device.error = message;
        update();
    }

    @Override public void filePending(StudioInbox.Device device, StudioFrame frame) {
        if (!inbox.current(device)) return;
        StudioInbox.Room room = device.room(frame.session);
        if (!room.seen.contains(frame.id) && room.pendingFiles.put(frame.id, frame.file.name) == null) {
            room.timelineChanged();
            update();
        }
    }

    @Override public void restore(StudioInbox.Device device, List<StudioStore.Entry> entries) {
        if (!inbox.current(device)) return;
        for (StudioStore.Entry entry : entries) {
            String kind = entry.frame.kind;
            if (!"changed".equals(kind) && !"session".equals(kind) && !"end".equals(kind))
                inbox.project(device, entry, true);
        }
        if (!entries.isEmpty()) {
            queueTitlesIfMissing(device);
            update();
        }
    }

    @Override public void committed(StudioInbox.Device device, StudioStore.Entry entry) {
        if (!current() || !inbox.current(device) || !device.journaled()) return;
        StudioFrame f = entry.frame;
        if ("changed".equals(f.kind) || "session".equals(f.kind) || "end".equals(f.kind)) {
            if (inbox.apply(device, f, null) && "changed".equals(f.kind)) listSessions(device);
        } else {
            StudioInbox.Room before = device.rooms.get(f.session);
            boolean first = before == null || before.turns.isEmpty();
            inbox.project(device, entry, false);
            StudioInbox.Room room = device.rooms.get(f.session);
            StudioInbox.Turn turn = room == null ? null : room.fileTurn(entry.outgoing ? f.id : f.replyTo);
            if (turn != null && (entry.outgoing || f.commentary != null)) {
                for (StudioCommentary.Paragraph step : turn.commentary.complete()) {
                    if (!entry.outgoing && !step.key.equals(f.commentary.item)) continue;
                    // FC1 archives on the source. Only disclosure reads the private body.
                    if (step.received == null && step.tool != null && step.tool.command
                            && StudioToolDetail.allowed(device,step))
                        fetchCommand(new StudioToolDetail(device,room,turn,step,""),null);
                }
            }
            if (first && device.missingTitle(f.session)) queueTitlesIfMissing(device);
        }
        update();
    }

    // Input copies and files may precede the directory. Batch a burst into
    // one read of server metadata, without sending a list frame to a peer.
    private boolean titlesQueued;
    private final Runnable titleRefresh = this::refreshTitles;
    private void refreshTitles() {
        titlesQueued = false;
        if (!current() || !canSend || phone.mail == null) return;
        boolean needed = false;
        for (StudioInbox.Device device : devices())
            if (device.journaled() && needsTitles(device)) { needed = true; break; }
        if (!needed) return;
        long epoch = rosterEpoch;
        BooleanSupplier valid = () -> current() && epoch == rosterEpoch;
        io.execute(() -> {
            try {
                StudioPhone.Reply reply = phone.mail.postWhileCurrent("directory",new JSONObject(),valid);
                if (reply.status != 200 || reply.body == null || !account.equals(reply.body.opt("ownerId"))) return;
                org.json.JSONArray entries = reply.body.optJSONArray("studios");
                if (entries == null) return;
                main.post(() -> {
                    if (!valid.getAsBoolean()) return;
                    boolean changed = false;
                    for (int i = 0; i < entries.length(); ++i) changed |= applyTitles(entries.optJSONObject(i));
                    if (changed) update();
                });
            } catch (Exception unavailable) {
                // A later catalog push or explicit directory refresh can still supply titles.
            }
        });
    }
    private static boolean needsTitles(StudioInbox.Device device) {
        for (StudioInbox.Room room : device.rooms.values())
            if ((!room.turns.isEmpty() || !room.history.isEmpty()) && device.missingTitle(room.id)) return true;
        return false;
    }
    private void queueTitlesIfMissing(StudioInbox.Device device) {
        if (titlesQueued || !device.journaled() || !needsTitles(device)) return;
        titlesQueued = main.postDelayed(titleRefresh,150);
    }
    private boolean applyTitles(JSONObject entry) {
        if (entry == null) return false;
        StudioInbox.Device device = inbox.devices.get(entry.optString("deviceId"));
        if (device == null || !device.active()) device = inbox.history.sources.get(entry.optString("deviceId"));
        return device != null && device.acceptTitles(entry,inbox.history.readable(device));
    }
    private SessionTransport directorySource;
    private Runnable unsubscribeDirectory;
    void bindDirectory(SessionTransport source) {
        if (directorySource == source) return;
        if (unsubscribeDirectory != null) unsubscribeDirectory.run();
        directorySource = source;
        unsubscribeDirectory = source == null ? null : source.subscribeStudioDirectory(this::acceptDirectory);
    }
    void acceptDirectory(String owner, JSONObject entry) {
        long epoch = rosterEpoch;
        main.post(() -> {
            if (current() && epoch == rosterEpoch && account.equals(owner) && applyTitles(entry)) update();
        });
    }

    private void retireRoutes() {
        main.removeCallbacks(historyRead);
        historyInFlight = false;
        smallHistoryPage = false;
        nextHistoryPreview = 0;
        main.removeCallbacks(titleRefresh);
        titlesQueued = false;
        ++rosterEpoch;
        commandReads.clear();
        canSend = false;
        if (routes != null) {
            // A directory refresh may retire an in-flight upload before its
            // callback. Never leave a permanent spinner or repeat the send.
            for (StudioInbox.Device d : inbox.devices.values())
                for (StudioInbox.Room r : d.rooms.values()) for (StudioInbox.Turn t : r.turns)
                    if ("发送中".equals(t.status)) {
                        t.status = "未确认送达";
                        r.timelineChanged();
                    }
            mailWorker.execute(routes::close);
            routes = null;
        }
    }

    void foreground(boolean active) {
        if (foreground == active || closed) return;
        foreground = active;
        if (active && !loading) {
            if (routes == null || !routes.resume()) refresh();
            else if (historyEnabled) { main.removeCallbacks(historyRead); main.post(historyRead); }
        }
    }
    private final List<Runnable> pendingShares = new ArrayList<>();
    private volatile long rosterEpoch;
    private volatile boolean closed;
    private volatile boolean canSend;
    boolean loading;
    String error;
    private final java.util.Set<Runnable> observers = new java.util.LinkedHashSet<>();
    @Override public Runnable subscribe(Runnable observer) {
        if (current()) observers.add(observer);
        return () -> observers.remove(observer);
    }
    @Override public boolean current(StudioInbox.Device device) { return current() && inbox.current(device); }
    @Override public java.util.Collection<StudioInbox.Device> devices() {
        return inbox.history.visible(inbox.devices);
    }
    @Override public boolean readable(StudioInbox.Device d) {
        return current(d) || (current() && inbox.history.readable(d));
    }
    @Override public String persistentGrant(StudioInbox.Device d) {
        return readable(d) ? inbox.history.persistent(d) : null;
    }
    @Override public void revoke(StudioInbox.Device d, String grant, Consumer<Boolean> done) {
        if (grant == null || !grant.equals(persistentGrant(d))) { done.accept(false); return; }
        io.execute(() -> {
            boolean revoked = false;
            try {
                if (current()) { phone.revoke(account,d.id,grant); revoked = true; }
            } catch (Exception ignored) {}
            boolean success = revoked;
            main.post(() -> {
                if (!current()) return;
                if (success && grant.equals(persistentGrant(d))) {
                    d.clearActivity();
                    d.expires = 0;
                    inbox.history.clear();
                    refresh();
                }
                done.accept(success);
            });
        });
    }

    private boolean historyInFlight;
    private boolean smallHistoryPage;
    private long nextHistoryPreview;
    private final Runnable historyRead = this::readHistory;

    private void readHistory() {
        if (historyInFlight || !current() || !foreground || phone.mail == null) return;
        historyInFlight = true;
        long epoch = rosterEpoch, after = inbox.history.cursor;
        boolean batch = !smallHistoryPage;
        boolean preview = android.os.SystemClock.elapsedRealtime() >= nextHistoryPreview;
        io.execute(() -> {
            StudioHistory.Page data = null;
            int status = 0;
            try {
                // Only the forward cursor advances. A recent preview can reappear on a later page.
                JSONObject request = new JSONObject().put("after",after).put("chat_version",1);
                if (batch) request.put("history_batch",1);
                if (preview) request.put("recent_desktop",true);
                StudioPhone.Reply reply = phone.mail.postWhileCurrent("history",request,
                    () -> current() && epoch == rosterEpoch);
                status = reply.status;
                if (reply.ok() && current() && epoch == rosterEpoch) data = new StudioHistory.Page(reply.body);
            } catch (MaiChatAuthClient.SessionTerminatedException expired) {
                status = 401;
            } catch (Exception ignored) { /* Retry below without moving the cursor. */ }
            StudioHistory.Page page = data;
            boolean retrySmall = batch && status != 401 && status != 403 && status != 429;
            main.post(() -> {
                if (!current() || epoch != rosterEpoch) return;
                historyInFlight = false;
                long delay = 30000;
                boolean accepted = false;
                try {
                    if (page != null) {
                        boolean changed = inbox.history.accept(page,account,login,inbox.devices);
                        // A duplicate-only page is also a success and may have a new next cursor.
                        accepted = true;
                        smallHistoryPage = false;
                        if (preview) nextHistoryPreview = android.os.SystemClock.elapsedRealtime() + 15000;
                        boolean more = page.body.getBoolean("more");
                        delay = more ? 0 : page.body.getJSONArray("sources").length()==0 ? 30000 : 5000;
                        if (changed) {
                            for (StudioInbox.Device d : devices()) queueTitlesIfMissing(d);
                            update();
                        }
                        if (!more && current() && epoch == rosterEpoch) fetchHistoryFiles(epoch);
                    }
                } catch (Exception ignored) { /* Invalid pages keep the existing backoff. */ }
                if (!accepted && retrySmall && inbox.history.cursor == after) {
                    // Retry only this read with the legacy budget, never a send or acknowledgement.
                    smallHistoryPage = true;
                    delay = 1000;
                }
                if (foreground && current() && epoch == rosterEpoch) main.postDelayed(historyRead,delay);
            });
        });
    }

    // Use the existing private object transfer. Never pass the account
    // bearer to the object host or settle an SDK receipt for history.
    private final java.util.Set<String> fetching = new java.util.HashSet<>();
    private void fetchHistoryFiles(long epoch) {
        for (java.util.Map.Entry<String,JSONObject> entry:inbox.history.missing().entrySet()) {
            String id=entry.getKey();
            JSONObject row=entry.getValue();
            if (fetching.size()>=4) break;
            if (!fetching.add(id)) continue;
            io.execute(() -> {
                StudioFiles target=null;
                try {
                    BooleanSupplier valid=() -> current() && epoch==rosterEpoch;
                    StudioPhone.Reply link=phone.mail.postWhileCurrent("download",
                        new JSONObject().put("file_id",id).put("history",true),valid);
                    if (!link.ok()) throw new IOException();
                    StudioFrame.Attachment info=StudioFrame.metadata(row.getJSONObject("attachment"));
                    StudioFrame.Attachment actual=StudioFrame.metadata(link.body.getJSONObject("attachment"));
                    if (!info.kind.equals(actual.kind) || !info.name.equals(actual.name) || info.size!=actual.size)
                        throw new IOException();
                    target=new StudioFiles(folder,info);
                    JSONObject get=new JSONObject().put("method","GET").put("headers",new JSONObject())
                        .put("size",info.size).put("url",link.body.getString("read_url"));
                    if (phone.objects.transfer(get,target.original,valid)!=200) throw new IOException();
                    target.verify();
                } catch (Exception | LinkageError failure) {
                    if (target!=null) target.remove();
                    target=null;
                }
                StudioFiles local=target;
                main.post(() -> {
                    fetching.remove(id);
                    if (local==null) return;
                    if (!current() || epoch!=rosterEpoch) local.remove();
                    else if (inbox.history.downloaded(id,row,local)) update();
                });
            });
        }
    }

    @Override public boolean loading() { return loading; }
    @Override public boolean rosterRequested() { return rosterRequested; }
    @Override public String error() { return error; }
    @Override public void reading(StudioInbox.Room room) { inbox.reading(room); }

    @Override public void prepareVoice(StudioInbox.Device device, File recording, int seconds,
                                       java.util.function.Consumer<StudioFiles> completion) {
        long epoch = rosterEpoch;
        io.execute(() -> {
            StudioFiles voice = null;
            try {
                if (current() && device.active() && epoch == rosterEpoch)
                    voice = StudioFiles.voice(folder, recording, seconds);
            } catch (Exception ignored) {
                // A failed conversion must never send a nameless recording as text.
            } finally { recording.delete(); }
            StudioFiles ready = voice;
            main.post(() -> {
                if (!current(device) || epoch != rosterEpoch) {
                    if (ready != null) ready.remove();
                    completion.accept(null);
                } else completion.accept(ready);
            });
        });
    }

    @Override public void transfer(StudioInbox.Device device, android.content.ContentResolver resolver,
            android.net.Uri uri, StudioFiles export, boolean photo,
            java.util.function.BiConsumer<Boolean, StudioFiles> completion) {
        long epoch = rosterEpoch;
        if (!current(device)) { completion.accept(false, null); return; }
        io.execute(() -> {
            StudioFiles imported = null;
            boolean ok = false;
            try {
                if (!current() || epoch != rosterEpoch || !device.active()) throw new IOException();
                if (export != null) export.export(resolver, uri);
                else imported = StudioFiles.pick(folder, resolver, uri, photo);
                ok = true;
            } catch (Exception ignored) {}
            boolean success = ok;
            StudioFiles result = imported;
            main.post(() -> {
                if (!current(device) || epoch != rosterEpoch) {
                    if (result != null) result.remove();
                    completion.accept(false, null);
                } else completion.accept(success, result);
            });
        });
    }
    private boolean historyEnabled;
    boolean rosterRequested;

    StudioChannel(StudioPhone phone, String account, String login, BooleanSupplier sessionCurrent,
                  Transport transport, File cache, Executor io) {
        this(phone, account, login, sessionCurrent, transport, cache, cache, io);
    }

    StudioChannel(StudioPhone phone, String account, String login, BooleanSupplier sessionCurrent,
                  Transport transport, File cache, File privateRoot, Executor io) {
        this(phone, account, login, sessionCurrent, transport, cache, privateRoot, io, IMClients.DEFAULT.studioPolicy());
    }

    StudioChannel(StudioPhone phone, String account, String login, BooleanSupplier sessionCurrent,
                  Transport transport, File cache, File privateRoot, Executor io, Policy policy) {
        this(phone, account, login, sessionCurrent, transport, cache, privateRoot, io, policy, IMClients.DEFAULT::studio);
    }

    StudioChannel(StudioPhone phone, String account, String login, BooleanSupplier sessionCurrent,
                  Transport transport, File cache, File privateRoot, Executor io, Policy policy,
                  StudioTransport.Factory factory) {
        this.factory = factory;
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

    @Override public boolean current() {
        return !closed && sessionCurrent.getAsBoolean();
    }

    void close() {
        if (closed) return;
        closed = true;
        bindDirectory(null);
        retireRoutes();
        mailWorker.shutdown();
        main.removeCallbacksAndMessages(null);
        inbox.reset();
        pendingShares.clear();
        update();
        observers.clear();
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
        for (Runnable observer : new ArrayList<>(observers))
            if (observers.contains(observer)) observer.run();
    }

    @Override public void refresh() {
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
                retireRoutes();
                // A transport failure must not erase completed work. Keep the old rows
                // inaccessible to new sends until a fresh roster confirms their identities.
                if (result == null) {
                    // Keep saved messages but do not resume stale phases on reconnect.
                    for (StudioInbox.Device d : inbox.devices.values()) d.clearActivity();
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
                    long epoch = rosterEpoch;
                    routes = java.util.Objects.requireNonNull(factory.open(this, main, phone, result.body,
                        inbox.devices.values(), privateRoot, account, login, lifetime,
                        () -> current() && epoch == rosterEpoch, transport, policy));
                    canSend = true;
                    historyEnabled = result.body.optInt("history_version") == 1 && StudioRoutes.selected("maiim");
                    inbox.history.reconcile(inbox.devices);
                    if (historyEnabled) main.post(historyRead);
                    else inbox.history.clear();
                    for (StudioInbox.Device device : inbox.devices.values()) queueTitlesIfMissing(device);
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
        routes.send(device, frame, file, done);
    }

    @Override public void detail(StudioToolDetail request, Consumer<StudioToolDetail.Result> done) {
        StudioInbox.Device device = request.device;
        if (!current(device) || !canSend || phone.mail == null || !request.visible(device, request.room)
                || !StudioToolDetail.allowed(device, request.step)) {
            done.accept(StudioToolDetail.Result.unavailable(""));
            return;
        }
        fetchCommand(request,done);
    }

    private final java.util.Map<StudioCommentary.Paragraph,List<Consumer<StudioToolDetail.Result>>> commandReads =
        new java.util.HashMap<>();

    private void fetchCommand(StudioToolDetail request, Consumer<StudioToolDetail.Result> done) {
        StudioInbox.Device device = request.device;
        if (request.step.received != null) {
            if (done != null) main.post(() -> { if (current(device)) done.accept(request.step.received); });
            return;
        }
        List<Consumer<StudioToolDetail.Result>> waiters = commandReads.get(request.step);
        if (waiters != null) {
            if (done != null) waiters.add(done);
            return;
        }
        List<Consumer<StudioToolDetail.Result>> callbacks = new ArrayList<>();
        if (done != null) callbacks.add(done);
        commandReads.put(request.step,callbacks);
        // Card collapse cancels the view, never an accepted delivery.
        long epoch = rosterEpoch;
        BooleanSupplier valid = () -> current() && epoch == rosterEpoch && device.active();
        io.execute(() -> {
            StudioToolDetail.Result response;
            try {
                response = request.parse(phone.mail.postWhileCurrent("detail",request.request(),valid));
                if (response.available() && valid.getAsBoolean()) {
                    JSONObject saved = request.request().put("ok",true).put("truncated",response.truncated);
                    if (response.content != null) saved.put("content",response.content);
                    else saved.put("command",response.command).put("output",response.output);
                    try (StudioStore local = new StudioStore(privateRoot,login)) {
                        local.open();
                        if (valid.getAsBoolean()) local.saveCommand(StudioStore.scope(account,device,lifetime),
                            request.room.id,request.turn.turnId(),request.step.key,saved.toString());
                    } catch (Exception unavailable) { /* Still render the validated in-memory result. */ }
                }
            } catch (Exception unavailable) {
                response = StudioToolDetail.Result.retry();
            }
            StudioToolDetail.Result result = response;
            main.post(() -> {
                if (commandReads.get(request.step) != callbacks) return;
                commandReads.remove(request.step);
                request.step.reading = false;
                if (!valid.getAsBoolean() || !current(device) || device.rooms.get(request.room.id) != request.room ||
                    !request.room.turns.contains(request.turn) && !request.room.history.contains(request.turn)) return;
                if (result.available()) {
                    request.step.received = result;
                    request.room.timelineChanged();
                    if (result.content != null) inbox.history.remember(request, result);
                }
                for (Consumer<StudioToolDetail.Result> callback : callbacks) callback.accept(result);
                if (request.step.received != null) update();
            });
        });
    }

    @Override public void decide(StudioInbox.Room room, StudioApproval prompt, boolean allow) throws Exception {
        StudioInbox.Device device = prompt.device;
        if (!current(device) || !prompt.active() || prompt.submitted || device.rooms.get(room.id) != room
                || room.find(prompt.turn.input.id) != prompt.turn || !device.journaled())
            throw new IOException("审批已失效");
        // Direct native control only: no input, draft consumption, share queue
        // or automatic retry. A receipt cannot resolve the host's prompt.
        StudioFrame decision = StudioFrame.decision(prompt, allow);
        prompt.submitted = true;
        prompt.feedback = "等待电脑确认";
        try {
            transmit(device, decision, null, result -> {
                if (!current(device) || !prompt.active()) return;
                if ("已发送，等待回执".equals(result)) return;
                boolean uncertain = "未确认送达".equals(result);
                prompt.submitted = uncertain;
                prompt.feedback = uncertain ? "送达未确认，请在电脑上核实" : "审批发送失败，请重试";
                room.timelineChanged();
                update();
            });
        } catch (Exception failure) {
            prompt.submitted = false;
            prompt.feedback = "";
            throw failure;
        }
        room.timelineChanged();
        update();
    }

    @Override public void listSessions(StudioInbox.Device device) {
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

    @Override public void send(StudioInbox.Device d, StudioInbox.Room room, String text, StudioFiles file) throws Exception {
        if (!current() || !inbox.current(d) || !d.sessions.containsKey(room.id)
            || d.rooms.get(room.id) != room) throw new IOException("请重新选择会话");
        StudioFrame f = StudioFrame.input(d.id, room.id, text, file == null ? null : file.info);
        StudioInbox.Turn turn = new StudioInbox.Turn(f);
        turn.upload = file;
        transmit(d, f, file, ok -> {
            if ("发送中".equals(turn.status)) {
                turn.status = ok;
                room.timelineChanged();
                update();
            }
        });
        room.turns.add(turn);
        room.timelineChanged();
        update();
    }

    void receive(String sdkLogin, String sender, StudioFrame frame, StudioInbox.Download download) {
        if (!current() || !login.equals(sdkLogin)) return;
        StudioInbox.Device device = inbox.devices.get(frame.device);
        // A previously unseen proactive share may precede opening Contacts. Resolve the
        // grant once, before invoking the SDK download closure. Never refresh on unknown text.
        if ((download != null && frame.standaloneShare() && !inbox.current(device)) || loading) {
            if (pendingShares.size() >= 32) return;
            pendingShares.add(() -> accept(sdkLogin, sender, frame, download));
            refresh();
        } else accept(sdkLogin, sender, frame, download);
    }

    private void accept(String sdkLogin, String sender, StudioFrame frame, StudioInbox.Download download) {
        if (current() && canSend) routes.push(sdkLogin, sender, frame, download);
    }

    @Override public void received(String sdkLogin, String sender, StudioFrame frame, StudioInbox.Download download) {
        if (!current() || !canSend || !inbox.receive(sdkLogin, sender, frame, download)) return;
        StudioInbox.Device d = inbox.devices.get(frame.device);
        if ("changed".equals(frame.kind)) { listSessions(d); return; }
        if (download != null) {
            StudioInbox.Room room = d.room(frame.session);
            StudioInbox.Turn turn = frame.standaloneShare() ? room.turns.get(room.turns.size()-1) : room.find(frame.replyTo);
            download(d, turn.files.get(turn.files.size()-1));
        }
        update();
    }

    @Override public void download(StudioInbox.Device device, StudioInbox.Shared entry) {
        if (!current() || !inbox.current(device) || entry.download == null) return;
        StudioInbox.Room room = device.room(entry.frame.session);
        room.timelineChanged();
        StudioInbox.Download download = entry.download;
        StudioFiles target;
        try { target = new StudioFiles(folder, entry.frame.file); }
        catch (IOException failure) { entry.error = "无法准备下载"; update(); return; }
        entry.download = null;
        entry.error = null;
        update();
        long epoch = rosterEpoch;
        download.start(target.original, ok ->
            main.post(() -> verifyDownload(device, entry, target, download, ok, epoch)));
    }

    private void verifyDownload(StudioInbox.Device device, StudioInbox.Shared entry,
                                StudioFiles target, StudioInbox.Download download, boolean ok, long epoch) {
        if (!current(device) || epoch != rosterEpoch) { target.remove(); return; }
        io.execute(() -> {
            boolean verified = false;
            if (ok) try { target.verify(); verified = true; } catch (IOException ignored) {}
            boolean success = verified;
            main.post(() -> {
                if (!current(device) || epoch != rosterEpoch) { target.remove(); return; }
                device.room(entry.frame.session).timelineChanged();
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

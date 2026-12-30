package com.kongshang.maichat;

import java.io.IOException;
import java.util.*;
import java.util.concurrent.CompletableFuture;
import java.util.concurrent.ScheduledThreadPoolExecutor;
import java.util.concurrent.TimeUnit;
import java.util.function.BooleanSupplier;
import org.json.JSONArray;
import org.json.JSONObject;

// Ordinary MaiIM is opt-in. A single queue owns the login cursor and journal
// acknowledgements. It has no access to Tencent, Studio, or a command executor.
final class MaiIMChat implements ChatTransport, ChatRooms {
    interface Steps { JSONObject call(JSONObject request) throws Exception; }
    private final Steps steps;
    private final MaiIMAttachments attachments;
    private final String login;
    private final StudioPhone.Mail api;
    private final Receiver receiver;
    private final BooleanSupplier current;
    private final ScheduledThreadPoolExecutor worker = new ScheduledThreadPoolExecutor(1);
    private String cursor = "";
    private boolean warned;

    MaiIMChat(String login, StudioPhone.Mail api, Receiver receiver, BooleanSupplier current, Steps steps) {
        this(login, api, receiver, current, steps, null);
    }

    MaiIMChat(String login, StudioPhone.Mail api, Receiver receiver, BooleanSupplier current, Steps steps,
              MaiIMAttachments attachments) {
        this.attachments = attachments;
        this.steps = steps;
        this.login = login;
        this.api = api;
        this.receiver = receiver;
        this.current = () -> !closed && current.getAsBoolean();
        worker.setExecuteExistingDelayedTasksAfterShutdownPolicy(false);
    }

    private volatile boolean connected, closed, started;
    private boolean established;
    private final ScheduledThreadPoolExecutor observer = new ScheduledThreadPoolExecutor(1);
    private volatile Map<String,Flags> preferences = Collections.emptyMap();
    private volatile List<String> users = Collections.emptyList();
    private final java.util.concurrent.atomic.AtomicLong watchEpoch = new java.util.concurrent.atomic.AtomicLong();
    private java.util.concurrent.ScheduledFuture<?> pollTask;

    @Override public ChatRooms rooms() { return this; }
    @Override public boolean ready() { return connected && current.getAsBoolean(); }
    @Override public synchronized void start() {
        if (started || closed) return;
        started = true;
        schedule(0);
    }
    private synchronized void schedule(long delay) {
        if (closed || !current.getAsBoolean()) return;
        if (pollTask != null) pollTask.cancel(false);
        pollTask = worker.schedule(this::poll, delay, TimeUnit.MILLISECONDS);
    }
    @Override public void reconnect() { if (started && !ready()) schedule(0); }
    @Override public synchronized void stop() {
        if (closed) return;
        closed = true;
        connected = false;
        watchEpoch.incrementAndGet();
        observer.shutdownNow();
        // The HTTP client still checks the original account generation. A retired
        // account must not sign a disconnect using a replacement login.
        worker.execute(() -> {
            if (established) try { api.post("disconnect", new JSONObject()); } catch (Exception ignored) { }
        });
        worker.shutdown();
    }

    @Override public boolean acceptsReadId(String remoteId) {
        return remoteId != null && remoteId.startsWith("mi_") && remoteId.length() > 3;
    }

    @Override public CompletableFuture<Void> markRead(boolean group, String id, String through,
                                                       BooleanSupplier visible) {
        return submit(() -> {
            // A poll or attachment download may have kept this request queued
            // past a pause, room change or logout. Never use a delivery_id here.
            if (id.isEmpty() || !acceptsReadId(through) || !visible.getAsBoolean()) throw new IOException();
            JSONObject request = new JSONObject().put(group ? "group_id" : "receiver", id).put("through", through);
            StudioPhone.Reply reply = api.postWhileCurrent("mark-read", request, () -> ready() && visible.getAsBoolean());
            if (reply.status != 200 || !Boolean.TRUE.equals(reply.body.opt("ok"))) throw new IOException();
            return null;
        });
    }

    private void connect() throws Exception {
        JSONObject response = post("connect", new JSONObject());
        if (!response.optBoolean("ok") || !login.equals(required(response, "user_id"))) throw new IOException();
        established = true;
        JSONArray rows = post("preferences", new JSONObject()).getJSONArray("rooms");
        Map<String,Flags> loaded = new HashMap<>();
        for (int i = 0; i < rows.length(); ++i) {
            JSONObject item = rows.getJSONObject(i);
            String key = required(item, "room");
            if (!key.matches("(direct|group):.+") || !(item.opt("pinned") instanceof Boolean)
                    || !(item.opt("muted") instanceof Boolean)) throw new IOException();
            loaded.put(key, new Flags(item.getBoolean("pinned"), item.getBoolean("muted")));
        }
        if (!current.getAsBoolean()) return;
        preferences = Collections.unmodifiableMap(loaded);
        connected = true;
        receiver.onChatConnection(this, true);
        watchUsers();
    }

    private interface Task<T> { T perform() throws Exception; }
    private <T> CompletableFuture<T> submit(Task<T> task) {
        CompletableFuture<T> result = new CompletableFuture<>();
        try {
            worker.execute(() -> {
                try {
                    if (!ready()) throw new IOException("消息服务未连接");
                    T value = task.perform();
                    if (!ready()) throw new IOException("登录已改变");
                    result.complete(value);
                } catch (Exception error) { result.completeExceptionally(error); }
            });
        } catch (java.util.concurrent.RejectedExecutionException stopped) { result.completeExceptionally(stopped); }
        return result;
    }
    private void confirmed(String op, JSONObject request) throws Exception {
        if (!Boolean.TRUE.equals(post(op, request).opt("ok"))) throw new IOException("操作未确认");
    }
    private static String key(boolean group, String id) { return (group ? "group:" : "direct:") + id; }
    @Override public Flags flags(boolean group, String id) { return preferences.getOrDefault(key(group, id), Flags.NONE); }
    @Override public CompletableFuture<Void> preference(boolean group, String id, boolean pin, boolean value) {
        return submit(() -> {
            confirmed("set-preferences", new JSONObject().put(group ? "group_id" : "receiver", id)
                .put(pin ? "pinned" : "muted", value));
            Flags old = flags(group, id);
            Map<String,Flags> copy = new HashMap<>(preferences);
            copy.put(key(group, id), new Flags(pin ? value : old.pinned, pin ? old.muted : value));
            preferences = Collections.unmodifiableMap(copy);
            receiver.onRoomChanges(this);
            return null;
        });
    }
    @Override public CompletableFuture<Void> avatar(String url, BooleanSupplier authorized) {
        return submit(() -> {
            if (!authorized.getAsBoolean()) throw new IOException();
            confirmed("set-avatar", new JSONObject().put("avatar_url", url));
            watchUsers();
            return null;
        });
    }
    private static RemoteIMGroup group(JSONObject data) throws Exception {
        int count = data.getInt("member_count");
        if (count < 1 || count > 256) throw new IOException();
        return new RemoteIMGroup(required(data, "group_id"), required(data, "name"), count);
    }
    @Override public CompletableFuture<List<RemoteIMGroup>> groups() {
        return submit(() -> {
            JSONArray rows = post("groups", new JSONObject()).getJSONArray("groups");
            List<RemoteIMGroup> result = new ArrayList<>();
            for (int i = 0; i < rows.length(); i++) result.add(group(rows.getJSONObject(i)));
            return result;
        });
    }
    @Override public CompletableFuture<RemoteIMGroup> create(String name, List<String> members) {
        JSONArray ids = new JSONArray(members);
        return submit(() -> group(post("create-group", new JSONObject().put("name", name)
            .put("members", ids).put("operation", java.util.UUID.randomUUID().toString()))));
    }
    @Override public CompletableFuture<List<String>> members(String group) {
        return submit(() -> {
            JSONObject data = post("group-members", new JSONObject().put("group_id", group));
            if (!group.equals(required(data, "group_id"))) throw new IOException();
            JSONArray members = data.getJSONArray("members");
            if (members.length() == 0 || members.length() > 256) throw new IOException();
            List<String> result = new ArrayList<>();
            for (int i = 0; i < members.length(); ++i) {
                Object id = members.get(i);
                if (!(id instanceof String) || ((String)id).trim().isEmpty() || result.contains(id)) throw new IOException();
                result.add((String)id);
            }
            return result;
        });
    }
    @Override public CompletableFuture<Void> invite(String group, List<String> members) {
        JSONArray ids = new JSONArray(members);
        return submit(() -> { confirmed("invite-members", new JSONObject().put("group_id", group).put("members", ids)); return null; });
    }
    @Override public CompletableFuture<Void> dismiss(String group) {
        return submit(() -> { confirmed("dismiss-group", new JSONObject().put("group_id", group)); return null; });
    }
    @Override public CompletableFuture<Void> mute(String group, String member, int seconds) {
        return submit(() -> {
            if (seconds < 0 || member.trim().isEmpty()) throw new IOException();
            confirmed("mute-member", new JSONObject().put("group_id", group).put("member", member).put("seconds", seconds));
            return null;
        });
    }
    @Override public CompletableFuture<Void> recall(String id) {
        return submit(() -> { confirmed("recall", new JSONObject().put("id", id)); return null; });
    }

    // Long polling has its own worker, so waiting for a profile event cannot
    // stall send, the delivery cursor or persistence receipts.
    @Override public synchronized void observe(List<String> ids) {
        java.util.LinkedHashSet<String> unique = new java.util.LinkedHashSet<>();
        unique.add(login);
        for (String id : ids) if (id != null && !id.trim().isEmpty()) unique.add(id);
        List<String> next = new ArrayList<>(unique);
        if (next.equals(users)) return;
        users = Collections.unmodifiableList(next);
        watchUsers();
    }
    private synchronized void watchUsers() {
        long epoch = watchEpoch.incrementAndGet();
        if (!ready() || users.isEmpty()) return;
        List<String> watched = users;
        for (int from = 0; from < watched.size(); from += 100) {
            List<String> batch = watched.subList(from, Math.min(from + 100, watched.size()));
            observer.execute(() -> watch(batch, epoch, ""));
        }
    }
    private void watch(List<String> batch, long epoch, String cursor) {
        if (!ready() || epoch != watchEpoch.get()) return;
        String after = cursor;
        long delay = 5000;
        try {
            JSONObject query = new JSONObject().put("users", new JSONArray(batch));
            boolean first = cursor.isEmpty();
            if (!first) query.put("after", cursor);
            query.put("wait_ms", first || users.size() > 100 ? 0 : 8000);
            // Some servers provide only the non-blocking snapshots. Only an
            // explicit unsupported response allows this read-only alternative.
            StudioPhone.Reply watch = api.post("watch", query);
            if (!ready() || epoch != watchEpoch.get()) return;
            JSONObject profiles, status;
            String next;
            boolean snapshots = watch.status == 404 || watch.status == 405;
            if (snapshots) {
                JSONObject usersOnly = new JSONObject().put("users",new JSONArray(batch));
                profiles = post("profiles",usersOnly).getJSONObject("profiles");
                status = post("user-status",usersOnly).getJSONObject("status");
                next = "";
            } else {
                if (watch.status != 200) throw new IOException();
                next = required(watch.body,"cursor");
                profiles = watch.body.getJSONObject("profiles");
                status = watch.body.getJSONObject("status");
            }
            Map<String,String> avatars = new HashMap<>();
            Map<String,RemoteIMClient.PresenceStatus> states = new HashMap<>();
            for (String id : batch) {
                if (profiles.opt(id) instanceof String) {
                    String avatar = profiles.getString(id);
                    if (avatar.isEmpty() || avatar.startsWith("https://")) avatars.put(id, avatar);
                }
                String state = status.optString(id);
                if ("online".equals(state)) states.put(id, RemoteIMClient.PresenceStatus.ONLINE);
                if ("offline".equals(state)) states.put(id, RemoteIMClient.PresenceStatus.OFFLINE);
            }
            if (!ready() || epoch != watchEpoch.get()) return;
            receiver.onDirectory(this, avatars, states);
            after = next;
            delay = snapshots ? 10000 : users.size() > 100 ? 3000 : 500;
        } catch (Exception ignored) { /* Keep the last confirmed directory and retry this cursor only. */ }
        String saved = after;
        if (ready() && epoch == watchEpoch.get()) try {
            observer.schedule(() -> watch(batch, epoch, saved), delay, TimeUnit.MILLISECONDS);
        } catch (java.util.concurrent.RejectedExecutionException stopped) { /* login closed */ }
    }

    // Read-only reconciliation shares the directory worker. A slow page must
    // never hold the send/poll/ACK queue. Cursors are opaque, even on empty pages.
    @Override public CompletableFuture<Map<Unread, Integer>> unreadCounts(List<Unread> targets,
                                                                          BooleanSupplier active) {
        CompletableFuture<Map<Unread, Integer>> result = new CompletableFuture<>();
        try {
            observer.execute(() -> {
                try {
                    Map<String, Unread> pending = new HashMap<>();
                    for (Unread target : targets) pending.put(key(target.group, target.id), target);
                    Map<Unread, Integer> lower = new HashMap<>();
                    Set<String> cursors = new HashSet<>();
                    String before = "";
                    BooleanSupplier live = () -> ready() && active.getAsBoolean();
                    while (!pending.isEmpty()) {
                        if (!live.getAsBoolean()) throw new IOException();
                        JSONObject request = new JSONObject().put("count", 100);
                        if (!before.isEmpty()) request.put("before", before);
                        StudioPhone.Reply reply = api.postWhileCurrent("conversations", request, live);
                        if (reply.status != 200 || !live.getAsBoolean()) throw new IOException();
                        JSONArray rows = reply.body.getJSONArray("conversations");
                        if (rows.length() > 100) throw new IOException();
                        for (int i = 0; i < rows.length(); i++) {
                            JSONObject row = rows.getJSONObject(i);
                            Unread target = pending.remove(row.opt("room"));
                            if (target == null) continue;
                            JSONObject last = row.optJSONObject("last");
                            if (last == null || !target.lastId.equals(last.opt("id"))) continue;
                            // Missing/invalid counts must not be interpreted as a zero.
                            Object value = row.opt("unread");
                            if (!(value instanceof Integer || value instanceof Long)) continue;
                            long count = ((Number) value).longValue();
                            if (count >= 0 && count < target.count) lower.put(target, (int) count);
                        }
                        if (pending.isEmpty() || !reply.body.getBoolean("more")) break;
                        before = required(reply.body, "next_cursor");
                        if (!cursors.add(before)) throw new IOException();
                    }
                    result.complete(lower);
                } catch (Exception failure) { result.completeExceptionally(failure); }
            });
        } catch (java.util.concurrent.RejectedExecutionException stopped) { result.completeExceptionally(stopped); }
        return result;
    }

    @Override public CompletableFuture<Page> history(String group, String before, BooleanSupplier valid) {
        return submit(() -> {
            if (!valid.getAsBoolean()) throw new IOException();
            JSONObject request = new JSONObject().put("group_id",group).put("count", 20);
            if (!before.isEmpty()) request.put("before",before);
            JSONObject result = post("history", request);
            JSONArray rows = result.getJSONArray("messages");
            if (rows.length() > 20) throw new IOException();
            List<RemoteIMGroupMessage> messages = new ArrayList<>();
            for (int i = rows.length()-1; i >= 0; --i) {
                JSONObject row = rows.getJSONObject(i);
                if (!valid.getAsBoolean() || !group.equals(row.opt("group_id"))
                        || !"".equals(row.opt("receiver")) || row.has("delivery_id")) throw new IOException();
                messages.add(groupRow(row));
            }
            String next = result.optBoolean("more") ? required(result, "next_cursor") : "";
            if (!next.isEmpty() && next.equals(before)) throw new IOException();
            return new Page(messages, next);
        });
    }
    private RemoteIMMessage download(JSONObject item, String sender) throws Exception {
        if (attachments == null) throw new IOException();
        JSONObject ticket = post("download", new JSONObject().put("file_id", required(item, "file_id")));
        JSONObject step = steps.call(new JSONObject().put("action", "download").put("message", item).put("reply", ticket));
        return attachments.incoming(item, step, login, sender);
    }
    private RemoteIMGroupMessage groupRow(JSONObject item) throws Exception {
        String kind = required(item, "kind"), sender = required(item, "sender");
        boolean media = kind.matches("image|file|voice|video");
        if ((!media && !"text".equals(kind)) || media != item.has("attachment") || item.has("quote")
                || !(item.opt("content") instanceof String) || item.getLong("created") <= 0) throw new IOException();
        RemoteIMGroupMessage row = new RemoteIMGroupMessage(null, required(item, "id"), required(item, "group_id"),
            sender, item.getString("content"), item.getLong("created"), login.equals(sender)
                ? RemoteIMGroupMessage.Status.SENT : RemoteIMGroupMessage.Status.RECEIVED);
        if (item.optBoolean("recalled")) {
            if (media) throw new IOException();
            return row.recalledCopy();
        }
        if (media) {
            RemoteIMMessage ready = download(item, sender);
            return new RemoteIMGroupMessage(row.id(), row.remoteId(), row.groupId(), sender, ready.text(),
                row.createdAtMillis(), row.status()).withMedia(ready);
        }
        return row;
    }

    @Override public void sendMessage(RemoteIMMessage m, RemoteIMClient.SendCompletion done) {
        if (!login.equals(m.fromUserId()) || m.direction() != RemoteIMMessage.Direction.OUTGOING
                || m.approvalRequest() != null || m.approvalDecision() != null
                || !m.toolCardJson().isEmpty()) {
            done.onError(-1, "MaiIM 不支持此消息类型");
            return;
        }
        String kind = MaiIMAttachments.kind(m);
        boolean media = !"text".equals(kind);
        if (media && (attachments == null || m.quote() != null)) {
            done.onError(-1, "当前线路不支持此附件或带引用的附件");
            return;
        }
        send(m.id(), m.toUserId(), "", kind, media ? RemoteIMAttachmentCaptionPolicy.caption(m) : m.text(),
            m.snapshot(), done);
    }

    @Override public void sendMessage(RemoteIMGroupMessage m, RemoteIMClient.SendCompletion done) {
        if (!login.equals(m.senderId()) || m.groupId().isEmpty()) {
            done.onError(-1, "群消息身份不匹配");
            return;
        }
        RemoteIMMessage media = m.media();
        send(m.id(), "", m.groupId(), media == null ? "text" : MaiIMAttachments.kind(media),
            media == null ? m.text() : RemoteIMAttachmentCaptionPolicy.caption(media), media, done);
    }

    private JSONObject post(String op, JSONObject body) throws Exception {
        if (!current.getAsBoolean()) throw new IOException();
        StudioPhone.Reply reply = api.post(op, body);
        if (!current.getAsBoolean() || reply.status != 200) throw new IOException();
        return reply.body;
    }

    @Override public void sendRelay(String owner, String peer, String id, String payload,
                                    BooleanSupplier valid, RemoteIMClient.SendCompletion done) {
        if (!valid.getAsBoolean() || !login.equals(owner) || !SessionRelay.validPacket(payload, id)) {
            done.onError(-1, "转交消息无效");
            return;
        }
        send(id, peer, "", "custom", payload, null, done);
    }

    private void send(String id, String peer, String group, String kind, String text,
                      RemoteIMMessage draft, RemoteIMClient.SendCompletion done) {
        boolean media = draft != null && !"text".equals(kind);
        if ((started && !ready()) || id.isEmpty() || peer.isEmpty() == group.isEmpty() || (!media && text.trim().isEmpty()) || !current.getAsBoolean()) {
            done.onError(-1, "MaiIM 消息或接收方无效");
            return;
        }
        try {
            worker.execute(() -> {
                String remote;
                long created;
                boolean dispatched = false;
                try {
                    JSONObject message = new JSONObject().put("operation", id).put("receiver", peer)
                        .put("group_id", group).put("kind", kind).put("content", text);
                    if (draft != null && draft.quote() != null) {
                        RemoteIMQuote quote = draft.quote();
                        message.put("quote", new JSONObject().put("messageID", quote.messageId())
                            .put("senderID", quote.senderId()).put("digest", quote.digest()).put("kind", quote.kind()));
                    }
                    java.io.File file = media ? attachments.attach(message, draft) : null;
                    JSONObject step = steps.call(new JSONObject().put("action", "start").put("message", message));
                    if ("upload".equals(step.optString("action"))) {
                        if (file == null) throw new IOException();
                        JSONObject body = step.getJSONObject("body");
                        JSONObject ticket = post("upload", body);
                        step = steps.call(new JSONObject().put("action", "upload").put("message", body).put("reply", ticket));
                        if ("PUT".equals(step.optString("action"))) {
                            attachments.upload(step, file);
                            step = new JSONObject().put("action", "send").put("body", step.getJSONObject("body"));
                        }
                    }
                    // An accepted operation may be returned directly by upload.
                    // Never issue a second send when the prior outcome is unknown.
                    if ("send".equals(step.optString("action"))) {
                        JSONObject body = step.getJSONObject("body");
                        dispatched = true;
                        JSONObject result = post("send", body);
                        step = steps.call(new JSONObject().put("action", "send").put("message", body).put("reply", result));
                    }
                    if (!"accepted".equals(step.optString("action"))) throw new IOException();
                    remote = required(step, "id");
                    created = step.getLong("created");
                } catch (Exception failure) {
                    done.onError(-1, dispatched ? "MaiIM 未确认送达，未重发"
                        : media ? "MaiIM 附件准备或上传失败，图片、语音上限 28 MB，文件、短视频上限 100 MB" : "MaiIM 消息格式不受支持");
                    return;
                }
                done.onSuccess(remote, created);
            });
        } catch (java.util.concurrent.RejectedExecutionException closedLogin) {
            done.onError(-1, "账号已切换");
        }
    }

    private static String required(JSONObject item, String key) throws Exception {
        Object value = item.get(key);
        if (!(value instanceof String) || ((String)value).trim().isEmpty()) throw new IOException();
        return (String)value;
    }

    private boolean store(JSONObject item) throws Exception {
        // A custom frame requires an authorized protocol handler. Do not
        // display it as text, dispatch it to tools or acknowledge it as saved.
        String kind = required(item, "kind");
        boolean custom = "custom".equals(kind);
        boolean media = kind.matches("image|file|voice|video");
        if (!media && !custom && !"text".equals(kind)) return false;
        if (media != item.has("attachment") || (media || custom) && item.has("quote")) return false;
        String id = required(item, "id"), sender = required(item, "sender");
        if (!(item.opt("content") instanceof String)) return false;
        String text = media ? item.getString("content") : required(item, "content");
        long created = item.getLong("created");
        if (created <= 0 || !(item.opt("receiver") instanceof String)
                || !(item.opt("group_id") instanceof String)) return false;
        String peer = item.getString("receiver"), group = item.getString("group_id");
        if (peer.isEmpty() == group.isEmpty()) return false;
        if (item.optBoolean("recalled")) {
            if (!"text".equals(kind) || item.has("quote") ||
                    (group.isEmpty() && !login.equals(peer) && !sender.equals(login))) return false;
            String direct = group.isEmpty() ? (sender.equals(login) ? peer : sender) : "";
            return receiver.recall(login, direct, group, id, sender, created, current).get(15, TimeUnit.SECONDS);
        }
        if (sender.equals(login)) return false;
        if (custom) {
            if (!group.isEmpty() || !login.equals(peer) || !SessionRelay.owns(text)) return false;
            return receiver.receiveRelay(login, sender, text, created).get(15, TimeUnit.SECONDS);
        }
        if (!group.isEmpty()) {
            RemoteIMGroupMessage incoming = groupRow(item);
            return receiver.persist(login, incoming, current).get(15, TimeUnit.SECONDS);
        }
        if (!login.equals(peer) || RemoteDesktopSignal.isSignal(text)) return false;
        if (media) {
            RemoteIMMessage ready = download(item, sender);
            return current.getAsBoolean() && receiver.persist(ready, current).get(15, TimeUnit.SECONDS);
        }
        RemoteIMMessage incoming = new RemoteIMMessage(java.util.UUID.randomUUID().toString(), id,
            sender, login, text, RemoteIMMessage.Direction.INCOMING, RemoteIMMessage.Status.RECEIVED,
            created, null, null, null, null, RemoteIMOrigin.HUMAN);
        if (item.has("quote")) {
            JSONObject q = item.getJSONObject("quote");
            String author = required(q, "senderID");
            if (!author.equals(sender) && !author.equals(login)) return false;
            incoming.setQuote(new RemoteIMQuote(q.getString("messageID"), author, required(q, "digest"), required(q, "kind")));
        }
        return receiver.persist(incoming, current).get(15, TimeUnit.SECONDS);
    }

    private void settle(String operation, JSONArray ids) throws Exception {
        if (ids.length() > 0 && !post(operation, new JSONObject().put("ids", ids)).optBoolean("ok"))
            throw new IOException();
    }

    private void poll() {
        if (!current.getAsBoolean()) return;
        long delay = 3000;
        try {
            if (!connected) connect();
            if (!ready()) return;
            JSONObject request = new JSONObject();
            if (!cursor.isEmpty()) request.put("after", cursor);
            JSONObject page = post("poll", request);
            JSONArray items = page.getJSONArray("messages"), saved = new JSONArray(), deferred = new JSONArray();
            for (int i = 0; i < items.length(); i++) {
                if (!current.getAsBoolean()) return;
                JSONObject item = items.getJSONObject(i);
                String delivery = required(item, "delivery_id");
                boolean ok;
                try { ok = store(item); } catch (Exception failure) { ok = false; }
                (ok ? saved : deferred).put(delivery);
            }
            settle("ack", saved);
            settle("defer", deferred);
            boolean more = page.optBoolean("more");
            String next = page.optString("next_cursor", "");
            if (more && !next.isEmpty() && !next.equals(cursor)) delay = 50;
            cursor = more ? next : "";
            if (deferred.length() > 0 && !warned) receiver.unavailable("部分 MaiIM 消息暂不支持或未能保存，已延后处理");
            warned = deferred.length() > 0;
        } catch (Exception failure) {
            connected = false;
            if (current.getAsBoolean()) receiver.onChatConnection(this, false);
            watchEpoch.incrementAndGet();
            if (!warned && current.getAsBoolean()) receiver.unavailable("MaiIM 收件暂不可用，请检查连接或服务版本");
            warned = true;
            delay = 10000;
        }
        schedule(delay);
    }
}

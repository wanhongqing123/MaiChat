package com.kongshang.maichat;

import android.content.SharedPreferences;
import java.io.IOException;
import java.nio.charset.StandardCharsets;
import java.util.UUID;
import java.util.concurrent.CompletableFuture;
import java.util.concurrent.ScheduledThreadPoolExecutor;
import java.util.concurrent.TimeUnit;
import java.util.function.BooleanSupplier;
import org.json.JSONArray;
import org.json.JSONObject;

// One login, one frozen C2C transport. Only the account service resolves
// grants and delivers input. This client has no local execution callback.
final class SessionRelay implements AutoCloseable {
    private static final String NS = "maichat.session.relay";
    private final String owner, transport;
    private final ChatTransport chat;
    private final ChatTransport.Receiver events;
    private final StudioPhone.Mail api;
    private final BooleanSupplier current;
    private final SharedPreferences journal;
    private final java.util.function.Predicate<String> accepted;
    private final ScheduledThreadPoolExecutor queue = new ScheduledThreadPoolExecutor(1);
    // An inbound poll may be waiting on persistence on the very SDK
    // thread used for a send. Do not queue that receipt behind a pending send.
    private final java.util.concurrent.ExecutorService incoming = java.util.concurrent.Executors.newSingleThreadExecutor();
    private volatile boolean closed;

    SessionRelay(String owner, String transport, ChatTransport chat, ChatTransport.Receiver events,
                 StudioPhone.Mail api, BooleanSupplier current, SharedPreferences journal,
                 java.util.function.Predicate<String> accepted) {
        this.owner = owner;
        this.transport = transport;
        this.chat = chat;
        this.events = events;
        this.api = api;
        this.current = current;
        this.journal = journal;
        this.accepted = accepted;
        queue.setExecuteExistingDelayedTasksAfterShutdownPolicy(false);
        queue.setContinueExistingPeriodicTasksAfterShutdownPolicy(false);
    }

    boolean live() { return !closed && current.getAsBoolean(); }

    static boolean owns(String raw) {
        if (raw == null || raw.isEmpty()) return false;
        try { return NS.equals(new JSONObject(raw).opt("ns")); }
        catch (Exception malformed) { return raw.contains(NS); }
    }

    private static String value(JSONObject data, String key) throws Exception {
        Object raw = data.get(key);
        if (!(raw instanceof String) || ((String)raw).trim().isEmpty()) throw new IOException();
        return (String)raw;
    }

    private static JSONObject parse(String raw) throws Exception {
        JSONObject frame = new JSONObject(raw);
        String kind = value(frame, "kind");
        boolean input = "input".equals(kind);
        if (!NS.equals(frame.opt("ns")) || !Integer.valueOf(1).equals(frame.opt("v"))
                || !kind.matches("input|receipt|result|error") || frame.length() != (input ? 6 : 7)
                || value(frame, "text").getBytes(StandardCharsets.UTF_8).length > 10000
                || value(frame, "id").length() > 128 || value(frame, "share").length() > 128
                || (!input && value(frame, "replyTo").length() > 128)) throw new IOException();
        return frame;
    }

    static boolean validPacket(String raw, String id) {
        try { return id.equals(parse(raw).getString("id")); }
        catch (Exception invalid) { return false; }
    }

    private String key(String type, String peer, JSONObject frame, String id) throws Exception {
        // Keep opaque correlation keys only. Do not persist payloads, bearer
        // credentials or grant tokens in a second history store.
        String scope = new JSONArray().put(owner).put(transport).put(type).put(peer)
            .put(frame.getString("share")).put(id).toString();
        byte[] digest = java.security.MessageDigest.getInstance("SHA-256")
            .digest(scope.getBytes(StandardCharsets.UTF_8));
        return android.util.Base64.encodeToString(digest, android.util.Base64.NO_WRAP);
    }

    private JSONObject call(String op, JSONObject body) throws Exception {
        if (!live()) throw new IOException();
        StudioPhone.Reply reply = api.post(op, body.put("transport", transport));
        if (!live() || reply.status != 200 || reply.body == null || !reply.body.optBoolean("ok", true))
            throw new IOException();
        return reply.body;
    }

    private interface Operation<T> { T run() throws Exception; }

    private <T> CompletableFuture<T> submit(Operation<T> op) {
        return submit(queue, op);
    }

    private <T> CompletableFuture<T> submit(java.util.concurrent.Executor executor, Operation<T> op) {
        CompletableFuture<T> result = new CompletableFuture<>();
        try {
            executor.execute(() -> {
                try {
                    if (!live()) throw new IOException();
                    T value = op.run();
                    if (!live()) throw new IOException();
                    result.complete(value);
                } catch (Exception failure) { result.completeExceptionally(new IOException("转交未确认，请检查授权和连接")); }
            });
        } catch (java.util.concurrent.RejectedExecutionException retired) { result.completeExceptionally(retired); }
        return result;
    }

    private JSONObject peer(String peer) throws Exception {
        if (peer == null || peer.trim().isEmpty() || peer.equals(owner) || !accepted.test(peer)) throw new IOException();
        return new JSONObject().put("peer", peer);
    }

    CompletableFuture<JSONObject> list(String peer) {
        return submit(() -> call("list", peer(peer)));
    }

    CompletableFuture<JSONObject> grant(String peer, String label, JSONObject remote) {
        return submit(() -> {
            if (remote == null || !remote.optBoolean("online") || label.trim().isEmpty()) throw new IOException();
            String session = value(remote, "id");
            JSONObject target = new JSONObject().put("slot", value(remote, "device_slot"))
                .put("login", value(remote, "login_session_id")).put("session", session)
                .put("epoch", value(remote, session.startsWith("hcx_") ? "invoke_epoch" : "session_epoch"));
            return call("grant", peer(peer).put("label", label.trim()).put("allow_text_result", true).put("target", target));
        });
    }

    CompletableFuture<JSONObject> revoke(String peer, String share) {
        return submit(() -> call("revoke", peer(peer).put("share", share)));
    }

    CompletableFuture<Boolean> prepare(String peer, String share, UUID operation, String text) {
        return submit(() -> {
            String id = operation.toString();
            if (text.trim().isEmpty()) throw new IOException();
            JSONObject reply = call("prepare", peer(peer).put("share", share).put("id", id).put("text", text));
            if (!reply.has("frame")) return false;
            JSONObject frame = parse(reply.getJSONObject("frame").toString());
            if (!"input".equals(frame.getString("kind")) || !id.equals(frame.getString("id"))
                    || !share.equals(frame.getString("share")) || !text.equals(frame.getString("text"))) throw new IOException();
            String tag = key("input", peer, frame, id);
            if (journal.contains(tag)) return false;
            mark(tag, "prepared");
            return send(peer, frame);
        });
    }

    private void mark(String key, String state) throws IOException {
        if (!live() || !journal.edit().putString(key, state).commit()) throw new IOException();
    }

    private boolean send(String peer, JSONObject frame) throws Exception {
        if (!live() || !chat.ready() || !accepted.test(peer)) throw new IOException();
        CompletableFuture<Boolean> sent = new CompletableFuture<>();
        chat.sendRelay(owner, peer, frame.getString("id"), frame.toString(), this::live,
            new RemoteIMClient.SendCompletion() {
                @Override public void onSuccess(String id, long created) { sent.complete(true); }
                @Override public void onError(int code, String message) { sent.complete(false); }
            });
        return sent.get(15, TimeUnit.SECONDS);
    }

    CompletableFuture<Boolean> receive(String login, String sender, String raw, long created) {
        return submit(incoming, () -> {
            if (!owner.equals(login) || created <= 0) return false;
            JSONObject frame = parse(raw);
            JSONObject result = call("receive", peer(sender).put("share", frame.getString("share")).put("frame", frame));
            if ("input".equals(frame.getString("kind"))) return Boolean.TRUE.equals(result.opt("accepted"));
            // The verifier's correlation is authoritative even if another
            // installation originally prepared the input.
            if (!Boolean.TRUE.equals(result.opt("display")) || !accepted.test(sender)
                    || !frame.getString("replyTo").equals(result.opt("replyTo"))) return false;
            String id = "relay-" + frame.getString("id");
            String label = "result".equals(frame.getString("kind")) ? "会话回复\n" + frame.getString("text")
                : "receipt".equals(frame.getString("kind")) ? "对方会话已接收" : "会话未返回结果，请核对原请求";
            RemoteIMMessage row = new RemoteIMMessage(id, id, sender, owner, label,
                RemoteIMMessage.Direction.INCOMING, RemoteIMMessage.Status.RECEIVED, created,
                null, null, null, null, RemoteIMOrigin.MACHINE);
            return events.persist(row, this::live).get(10, TimeUnit.SECONDS);
        }).exceptionally(failure -> false);
    }

    void start() {
        queue.scheduleWithFixedDelay(this::poll, 0, 4, TimeUnit.SECONDS);
    }

    private void poll() {
        if (!live() || !chat.ready()) return;
        try {
            JSONArray items = call("pending", new JSONObject()).getJSONArray("pending");
            for (int i = 0; i < items.length() && live(); i++) {
                try {
                    JSONObject item = items.getJSONObject(i);
                    String dest = value(item, "peer");
                    JSONObject confirm = peer(dest);
                    JSONObject frame = parse(item.getJSONObject("frame").toString());
                    if ("input".equals(frame.getString("kind"))) continue;
                    String id = frame.getString("id"), tag = key("out", dest, frame, id);
                    String status = journal.getString(tag, "");
                    if (status.isEmpty()) {
                        // An uncertain send cannot authorize another delivery.
                        mark(tag, "attempted");
                        if (!send(dest, frame)) continue;
                        mark(tag, "sent");
                    } else if (!"sent".equals(status)) continue;
                    call("confirm", confirm.put("share", frame.getString("share")).put("id", id));
                    mark(tag, "confirmed");
                } catch (Exception ignored) { /* One item cannot settle its neighbours. */ }
            }
        } catch (Exception ignored) { /* Refresh pending only on this route. */ }
    }

    @Override public void close() {
        closed = true;
        queue.shutdown();
        incoming.shutdown();
    }
}

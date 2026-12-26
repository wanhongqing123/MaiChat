package com.kongshang.maichat;

import java.io.IOException;
import java.util.concurrent.ScheduledThreadPoolExecutor;
import java.util.concurrent.TimeUnit;
import java.util.function.BooleanSupplier;
import org.json.JSONArray;
import org.json.JSONObject;

// Ordinary MaiIM is opt-in. A single queue owns the login cursor and journal
// acknowledgements. It has no access to Tencent, Studio, or a command executor.
final class MaiIMChat implements ChatTransport {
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
        this.current = current;
        worker.setExecuteExistingDelayedTasksAfterShutdownPolicy(false);
    }

    @Override public void start() { worker.execute(this::poll); }
    @Override public void stop() { worker.shutdown(); }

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
        send(m.id(), "", m.groupId(), "text", m.text(), null, done);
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
        if (id.isEmpty() || peer.isEmpty() == group.isEmpty() || (!media && text.trim().isEmpty()) || !current.getAsBoolean()) {
            done.onError(-1, "MaiIM 消息或接收方无效");
            return;
        }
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
                    : media ? "MaiIM 附件准备或上传失败，请检查文件和 20 MiB 大小限制" : "MaiIM 消息格式不受支持");
                return;
            }
            done.onSuccess(remote, created);
        });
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
        if (peer.isEmpty() == group.isEmpty() || sender.equals(login)) return false;
        if (custom) {
            if (!group.isEmpty() || !login.equals(peer) || !SessionRelay.owns(text)) return false;
            return receiver.receiveRelay(login, sender, text, created).get(15, TimeUnit.SECONDS);
        }
        if (!group.isEmpty()) {
            if (media || item.has("quote")) return false;
            RemoteIMGroupMessage incoming = new RemoteIMGroupMessage(null, id, group, sender,
                text, created, RemoteIMGroupMessage.Status.RECEIVED);
            return receiver.persist(login, incoming, current).get(15, TimeUnit.SECONDS);
        }
        if (!login.equals(peer) || RemoteDesktopSignal.isSignal(text)) return false;
        if (media) {
            if (attachments == null) return false;
            JSONObject ticket = post("download", new JSONObject().put("file_id", required(item, "file_id")));
            JSONObject step = steps.call(new JSONObject().put("action", "download").put("message", item).put("reply", ticket));
            RemoteIMMessage ready = attachments.incoming(item, step, login, sender);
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
            if (!warned && current.getAsBoolean()) receiver.unavailable("MaiIM 收件暂不可用，请检查连接或服务版本");
            warned = true;
            delay = 10000;
        }
        if (current.getAsBoolean() && !worker.isShutdown()) {
            try { worker.schedule(this::poll, delay, TimeUnit.MILLISECONDS); }
            catch (java.util.concurrent.RejectedExecutionException closed) { /* login retired */ }
        }
    }
}

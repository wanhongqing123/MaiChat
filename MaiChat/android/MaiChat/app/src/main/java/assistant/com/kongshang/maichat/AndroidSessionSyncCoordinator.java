// 文件作用：Android 创作 Session 的设备目录、消息路由与所属设备操作分发。
// 同步服务只转发同账号设备消息；模型、工具和文件操作仍在本机 MaiAgent 执行。
package com.kongshang.maichat;

import android.content.Context;
import android.content.SharedPreferences;
import android.os.Build;
import android.util.Log;
import java.io.IOException;
import java.net.InetSocketAddress;
import java.net.Proxy;
import java.net.ProxySelector;
import java.net.URI;
import java.nio.charset.StandardCharsets;
import java.nio.file.Files;
import java.security.MessageDigest;
import java.util.Arrays;
import java.util.Base64;
import java.util.Set;
import java.util.Map;
import java.util.UUID;
import java.util.concurrent.BlockingQueue;
import java.util.concurrent.ConcurrentHashMap;
import java.util.concurrent.CompletableFuture;
import java.util.concurrent.ExecutorService;
import java.util.concurrent.Executors;
import java.util.concurrent.RejectedExecutionException;
import java.util.concurrent.LinkedBlockingQueue;
import java.util.concurrent.ScheduledExecutorService;
import java.util.concurrent.TimeUnit;
import java.util.function.BiConsumer;
import java.util.function.Consumer;
import org.json.JSONArray;
import org.json.JSONObject;

final class AndroidSessionSyncCoordinator {
    private static final String TAG = "MaiChatSessionSync";
    private static final String LIFECYCLE_SESSION = "session_lifecycle";
    // 所属设备回传与本机队列消费同一明确收据；保留原 id，但不能把它冒充 user_message_id。
    static JSONObject commandReceipt(JSONObject action, JSONObject accepted) throws Exception {
        String name = action.optString("action");
        return AIAssistantSubmission.receipt(accepted, name,
            action.optString(name.equals("answer") ? "id" : "turnId"));
    }
    private static final class PendingLifecycle {
        final String slot;
        final String login;
        boolean recoverable;
        final BiConsumer<JSONObject, String> completion;
        PendingLifecycle(String slot, String login, BiConsumer<JSONObject, String> completion) {
            this.slot = slot;
            this.login = login;
            this.completion = completion;
        }
    }
    private final Context context;
    private final AIAssistantController controller;
    private final MaiChatAuthClient auth;
    private final String slot;
    private final String deviceId;
    private final String deviceName;
    private final ExecutorService outbound = Executors.newSingleThreadExecutor();
    private final ScheduledExecutorService lifecycleTimeouts =
        Executors.newSingleThreadScheduledExecutor();
    // Host replies and acknowledgements cannot wait behind background history.
    private final ExecutorService feedback = Executors.newSingleThreadExecutor();
    private final Map<String, AndroidMaiIM.Pending> waiting = new ConcurrentHashMap<>();
    private final Map<String, BiConsumer<String,String>> controlCallbacks = new ConcurrentHashMap<>();
    private final Map<Long, JSONObject> commits = new ConcurrentHashMap<>();
    private volatile String receiptLogin = "";
    private volatile boolean recovering;
    private String presenceOrder = "";
    private long presenceStamp;
    private final SessionSyncPayloadAssembler incoming = new SessionSyncPayloadAssembler();
    // Local wakeups are compared by identity and never put on the wire.
    private final JSONObject wake = new JSONObject();
    private final BlockingQueue<JSONObject> mailbox = new LinkedBlockingQueue<>(1000);
    private final Map<String, CompletableFuture<JSONObject>> responses = new ConcurrentHashMap<>();
    private final Map<String, PendingLifecycle> pendingLifecycle = new ConcurrentHashMap<>();
    private final Map<String, String> retryIdByFingerprint = new ConcurrentHashMap<>();
    private final Map<String, String> fingerprintByCommandId = new ConcurrentHashMap<>();
    private final Set<String> dirtySessions = ConcurrentHashMap.newKeySet();
    private final Set<Long> receivingCommands = ConcurrentHashMap.newKeySet();
    private final Set<String> initiallyPublishedSessions = ConcurrentHashMap.newKeySet();
    private final Map<String, String> publishedMessageDigests = new ConcurrentHashMap<>();
    private final Map<String, String> publishedStateDigests = new ConcurrentHashMap<>();
    private final AIAssistantPublishPages pendingPublishPages = new AIAssistantPublishPages();
    private final Object socketLock = new Object();
    private final SessionAuthorization authorization = new SessionAuthorization();

    // Updating the native dial configuration only affects subsequent dials.
    // Serialize the live reauth ACK across presence, feedback and user sends.
    static final class SessionAuthorization {
        interface Renew { void send(String token) throws Exception; }
        private String accepted = "";
        synchronized void started(String token) { accepted = token; }
        synchronized void ensure(java.util.function.Supplier<String> current, Renew renew) throws Exception {
            String token = current.get();
            if (token.isEmpty()) throw new IOException("账号凭据暂不可用");
            if (token.equals(accepted)) return;
            renew.send(token);
            accepted = token;
        }
    }
    private volatile boolean closed;
    private volatile boolean connected;
    private volatile CompletableFuture<Void> presenceReady = new CompletableFuture<>();
    private volatile long socketHandle;
    private Thread listener;
    private volatile long lastPresence;
    private volatile String localLoginSessionId = "";

    // A call belongs to one presence and login. Never replay an invitation
    // after roster recovery, even if the next login uses the same account.
    interface DesktopReceiver {
        void receive(String from, JSONObject signal);
        void disconnected();
    }
    private volatile DesktopReceiver desktop;
    String desktopDevice() { return deviceId; }
    String desktopLogin() {
        return connected && !closed && presenceReady.isDone() && !presenceReady.isCompletedExceptionally()
            ? localLoginSessionId : "";
    }
    void attachDesktop(DesktopReceiver listener) { desktop = listener; }
    void detachDesktop(DesktopReceiver listener) { if (desktop == listener) desktop = null; }
    private void endDesktop() {
        DesktopReceiver receiver = desktop;
        if (receiver != null) receiver.disconnected();
    }
    void sendDesktop(DesktopReceiver source, String login, String peer, JSONObject signal) {
        CompletableFuture<Void> connection = presenceReady;
        try {
            outbound.execute(() -> {
                try {
                    boolean stop = "stop".equals(signal.optString("type"));
                    if (desktop != source && !stop) return;
                    if (connection != presenceReady || login.isEmpty() || !login.equals(desktopLogin()))
                        throw new IOException("Desktop connection changed");
                    request("desktop.signal", new JSONObject().put("peer", peer).put("signal", signal),
                        8000, connection, login);
                } catch (Exception failed) { source.disconnected(); }
            });
        } catch (java.util.concurrent.RejectedExecutionException closed) { source.disconnected(); }
    }

    private native long nativeCreate();
    private native void nativeSetNodes(long handle, String nodes);
    private native void nativeSetCache(long handle, String path);
    private native boolean nativeStart(long handle, String url, String bearer,
                                       String caPem, String proxyUrl);
    private native boolean nativeSend(long handle, byte[] frame);
    private native boolean nativeUpdateBearer(long handle, String bearer);
    private native void nativeDestroy(long handle);

    AndroidSessionSyncCoordinator(Context context, AIAssistantController controller,
                                  MaiChatAuthClient auth) {
        this.context = context.getApplicationContext();
        this.controller = controller;
        this.auth = auth;
        slot = this.context.getResources().getConfiguration().smallestScreenWidthDp >= 600
            ? "tablet" : "android_phone";
        SharedPreferences settings = this.context.getSharedPreferences(
            "maichat-session-sync", Context.MODE_PRIVATE);
        String saved = settings.getString("device-id", "");
        if (!saved.matches("[a-f0-9]{32}")) {
            saved = UUID.randomUUID().toString().replace("-", "");
            settings.edit().putString("device-id", saved).apply();
        }
        deviceId = saved;
        String cleanName = (Build.MANUFACTURER + " " + Build.MODEL).trim()
            .replaceAll("[\\p{Cntrl}]", "");
        deviceName = cleanName.substring(0, Math.min(40, cleanName.length()));
    }

    void start() {
        listener = new Thread(this::listen, "MaiChat-SessionSync");
        listener.start();
    }

    void close() {
        closed = true;
        endDesktop();
        presenceReady.completeExceptionally(new IOException("设备同步连接已关闭"));
        if (listener != null) listener.interrupt();
        outbound.shutdownNow();
        feedback.shutdownNow();
        waiting.clear();
        commits.clear();
        controlCallbacks.clear();
        lifecycleTimeouts.shutdownNow();
        long handle;
        synchronized (socketLock) {
            handle = socketHandle;
            socketHandle = 0;
        }
        if (handle != 0) nativeDestroy(handle);
        failResponses("设备同步连接已关闭");
        failLifecycle("设备同步连接已关闭");
    }

    private static String newId() { return UUID.randomUUID().toString().replace("-", ""); }

    private static String hex(byte[] bytes) {
        StringBuilder result = new StringBuilder(bytes.length * 2);
        for (byte value : bytes) result.append(String.format("%02x", value & 0xff));
        return result.toString();
    }

    private void failResponses(String message) {
        for (CompletableFuture<JSONObject> response : responses.values())
            response.completeExceptionally(new IOException(message));
        responses.clear();
    }

    private void finishLifecycle(String id, PendingLifecycle pending, JSONObject result, String error) {
        // A timed-out attempt may have been retried with the same id.
        if (pendingLifecycle.remove(id, pending)) pending.completion.accept(result, error);
    }

    private void failLifecycle(String error) {
        pendingLifecycle.forEach((id, pending) -> finishLifecycle(id, pending, null, error));
    }

    private void onNativeSocketEvent(int event, byte[] bytes) {
        if (closed) return;
        if (event == 1) {
            endDesktop();
            lastPresence = 0;
            localLoginSessionId = "";
            presenceReady = new CompletableFuture<>();
            connected = true;
            return;
        }
        if (event == 2 || event == 4) {
            connected = false;
            endDesktop();
            recovering = true;
            lastPresence = 0;
            localLoginSessionId = "";
            presenceReady.completeExceptionally(new IOException("设备同步连接中断"));
            initiallyPublishedSessions.clear();
            publishedMessageDigests.clear();
            publishedStateDigests.clear();
            failResponses("设备同步连接中断");
            // Negotiated lifecycle requests survive until lookup or timeout.
            for (Map.Entry<String,PendingLifecycle> item : pendingLifecycle.entrySet())
                if (!item.getValue().recoverable) finishLifecycle(item.getKey(), item.getValue(), null, "同步中断，请核对会话列表");
            if (controller != null) controller.markRemoteCatalogOffline();
            return;
        }
        if (event != 3 || bytes == null) return;
        try {
            JSONObject frame = new JSONObject(new String(bytes, StandardCharsets.UTF_8));
            String kind = frame.optString("type");
            if (kind.equals("desktop.signal")) {
                DesktopReceiver receiver = desktop;
                if (receiver != null && !desktopLogin().isEmpty())
                    receiver.receive(frame.getString("from"), frame.getJSONObject("signal"));
            } else if (kind.equals("response")) {
                CompletableFuture<JSONObject> response = responses.remove(frame.optString("id"));
                if (response != null) response.complete(frame);
            } else if (kind.equals("catalog")) {
                if (controller != null) controller.acceptRemoteCatalog(frame.optJSONArray("sessions"),
                    frame.optJSONArray("devices"), slot);
            } else if (kind.equals("room.unread")) {
                if (controller != null) controller.acceptRemoteUnread(frame.getJSONObject("owner"),
                    frame.optInt("count"),frame.optBoolean("notify"));
            } else if (kind.equals("room.update")) {
                JSONObject owner = frame.getJSONObject("owner");
                if (controller != null) controller.acceptRemotePayload(new JSONObject()
                    .put("session_id", owner.getString("id")).put("from_slot", owner.getString("device_slot"))
                    .put("from_login_session_id", owner.getString("login_session_id"))
                    .put("session_epoch", owner.getString("session_epoch")), frame.getJSONObject("body"));
            } else if (kind.equals("inbox")) {
                JSONArray messages = frame.optJSONArray("messages");
                if (messages != null) for (int i = 0; i < messages.length(); i++) {
                    JSONObject message = messages.optJSONObject(i);
                    if (message != null && LIFECYCLE_SESSION.equals(
                        message.optString("session_id")) &&
                        message.optString("kind").equals("event"))
                        acceptLifecycleResult(message);
                    if (message != null && message.optString("kind").equals("session.receipt")) {
                        receiveReceipt(message, message.getJSONObject("payload"));
                        acknowledge(message.optLong("id"));
                        continue;
                    }
                    if (message != null && !mailbox.offer(message))
                        Log.w(TAG, "Device sync inbox is full");
                }
            }
        } catch (Exception failure) { Log.w(TAG, "Invalid device sync frame"); }
    }

    private static final class RequestFailure extends IOException {
        final int status;
        RequestFailure(int status, String message) { super(message); this.status = status; }
    }

    private JSONObject request(String operation, JSONObject body, int timeoutMs) throws Exception {
        return request(operation, body, timeoutMs, null, "");
    }

    private JSONObject request(String operation, JSONObject body, int timeoutMs,
            CompletableFuture<Void> pinned, String login) throws Exception {
        if (!connected) throw new IOException("所属设备同步连接尚未建立");
        if (!operation.equals("presence")) {
            try { presenceReady.get(timeoutMs, TimeUnit.MILLISECONDS); }
            catch (InterruptedException interrupted) {
                Thread.currentThread().interrupt();
                throw interrupted;
            }
            catch (Exception failure) {
                throw new IOException("所属设备同步正在重新登记，请稍后重试", failure);
            }
        }
        CompletableFuture<Void> connection = presenceReady;
        if (pinned != null && pinned != connection) throw new IOException("Desktop connection changed");
        authorization.ensure(auth::sessionSyncBearerSnapshot, token -> {
            String routes = auth.sessionSyncRoutes(token);
            synchronized (socketLock) {
                if (!connected || connection != presenceReady || socketHandle == 0 ||
                    !nativeUpdateBearer(socketHandle, token))
                    throw new IOException("设备同步连接已变更");
                nativeSetNodes(socketHandle, routes);
            }
            // The native receive callback completes this future independently.
            // Do not hold socketLock while waiting for the server.
            exchange("reauth", new JSONObject().put("access_token", token), timeoutMs);
            if (!connected || connection != presenceReady)
                throw new IOException("设备同步连接已变更");
        });
        if (!connected || connection != presenceReady) throw new IOException("设备同步连接已变更");
        return exchange(operation, body, timeoutMs, pinned, login);
    }

    private JSONObject exchange(String operation, JSONObject body, int timeoutMs) throws Exception {
        return exchange(operation, body, timeoutMs, null, "");
    }

    private JSONObject exchange(String operation, JSONObject body, int timeoutMs,
            CompletableFuture<Void> pinned, String login) throws Exception {
        String id = newId();
        CompletableFuture<JSONObject> future = new CompletableFuture<>();
        responses.put(id, future);
        JSONObject frame = new JSONObject().put("id", id).put("op", operation)
            .put("body", body == null ? new JSONObject() : body);
        byte[] bytes = frame.toString().getBytes(StandardCharsets.UTF_8);
        boolean sent;
        synchronized (socketLock) {
            sent = (pinned == null || (pinned == presenceReady && login.equals(desktopLogin())))
                && socketHandle != 0 && nativeSend(socketHandle, bytes);
        }
        if (!sent) {
            responses.remove(id);
            throw new IOException("设备同步连接中断");
        }
        try {
            JSONObject response = future.get(timeoutMs, TimeUnit.MILLISECONDS);
            if (response.optInt("status") != 200) {
                JSONObject result = response.optJSONObject("body");
                throw new RequestFailure(response.optInt("status"), result == null ? "设备同步请求失败" :
                    result.optString("error", "设备同步请求失败"));
            }
            JSONObject result = response.optJSONObject("body");
            return result == null ? new JSONObject() : result;
        } finally { responses.remove(id); }
    }

    private String systemProxy() throws IOException {
        ProxySelector selector = ProxySelector.getDefault();
        if (selector == null) return "";
        java.util.List<Proxy> proxies = selector.select(URI.create("https://ichat.life/"));
        if (proxies == null || proxies.isEmpty() || proxies.get(0).type() == Proxy.Type.DIRECT)
            return "";
        Proxy proxy = proxies.get(0);
        if (proxy.type() != Proxy.Type.HTTP || !(proxy.address() instanceof InetSocketAddress))
            throw new IOException("当前网络代理不支持设备同步");
        InetSocketAddress address = (InetSocketAddress) proxy.address();
        String host = address.getHostString();
        if (host.contains(":")) host = "[" + host + "]";
        return "http://" + host + ":" + address.getPort() + "/";
    }

    private void listen() {
        while (!closed) {
            try {
                if (!controller.state.ready) {
                    Thread.sleep(2000);
                    continue;
                }
                if (socketHandle == 0) {
                    String token = auth.sessionSyncAccessToken();
                    authorization.started(token);
                    String certificate = controller.sessionSyncCertificatePem();
                    String proxy = systemProxy();
                    synchronized (socketLock) {
                        if (closed) return;
                        long handle = nativeCreate();
                        if (handle == 0) throw new IOException("设备同步连接初始化失败");
                        nativeSetNodes(handle, auth.sessionSyncRoutes(token));
                        nativeSetCache(handle, new java.io.File(context.getNoBackupFilesDir(), "session-local.sqlite").getPath());
                        if (!nativeStart(handle, auth.sessionSyncWebSocketUrl(),
                            token, certificate, proxy)) {
                            nativeDestroy(handle);
                            throw new IOException("设备同步连接启动失败");
                        }
                        socketHandle = handle;
                    }
                }
                if (!connected) {
                    String refreshed = auth.sessionSyncAccessToken();
                    synchronized (socketLock) {
                        if (socketHandle != 0) {
                            nativeSetNodes(socketHandle, auth.sessionSyncRoutes(refreshed));
                            nativeUpdateBearer(socketHandle, refreshed);
                        }
                    }
                    Thread.sleep(1500);
                    continue;
                }
                if (System.currentTimeMillis() - lastPresence >= 15000) {
                    JSONArray sessions = controller.localSessionsForSync();
                    // Preserve the synthetic rank when nothing changed so the
                    // shared worker can renew a lease with a small heartbeat.
                    JSONArray order = new JSONArray();
                    for (int i=0; i<Math.min(200, sessions.length()); i++)
                        if (sessions.optJSONObject(i) != null) order.put(sessions.optJSONObject(i).optString("id"));
                    if (!presenceOrder.equals(order.toString())) {
                        presenceOrder = order.toString();
                        presenceStamp = System.currentTimeMillis();
                    }
                    JSONArray entries = new JSONArray();
                    for (int i = 0; i < Math.min(200, sessions.length()); i++) {
                        JSONObject session = sessions.optJSONObject(i);
                        if (session == null) continue;
                        entries.put(new JSONObject().put("id", session.optString("id"))
                            .put("title", session.optString("title").replaceAll("[\\p{Cntrl}]", ""))
                            .put("busy", session.optBoolean("busy"))
                            .put("turnId", session.optString("turnId"))
                            .put("updated_at", presenceStamp - i));
                    }
                    // Enter the early renewal window even on an idle connection.
                    auth.sessionSyncAccessToken();
                    CompletableFuture<Void> current = presenceReady;
                    JSONObject presence = request("presence", AndroidMaiIM.advertise(new JSONObject().put("device_id", deviceId)
                        .put("remote_desktop", 1)
                        .put("name", deviceName.isEmpty() ? "Android" : deviceName)
                        .put("sessions", entries)), 15000);
                    if (!connected || current != presenceReady) continue;
                    registered(presence, current);
                    Set<String> currentIds = new java.util.HashSet<>();
                    for (int i = 0; i < entries.length(); i++) {
                        String id = entries.getJSONObject(i).optString("id");
                        currentIds.add(id);
                        if (initiallyPublishedSessions.add(id)) {
                            dirtySessions.add(id);
                        }
                    }
                    for (String removed : new java.util.HashSet<>(initiallyPublishedSessions)) {
                        if (currentIds.contains(removed)) continue;
                        request("room-delete", new JSONObject().put("session_id", removed), 15000);
                        try {
                            new MaiSessionAttachments(context).cleanupRoom(
                                new MaiSessionAttachments.Room(slot,localLoginSessionId,removed));
                        } catch (Exception failure) {
                            Log.w(TAG,"Session attachment cleanup will retry");
                            continue;
                        }
                        initiallyPublishedSessions.remove(removed);
                        dirtySessions.remove(removed);
                        publishedStateDigests.remove(removed);
                        pendingPublishPages.discard(removed);
                        publishedMessageDigests.keySet().removeIf(
                            key -> key.startsWith(removed + ":"));
                    }
                    lastPresence = System.currentTimeMillis();
                }
                JSONObject envelope = dirtySessions.isEmpty() ? mailbox.poll(1000, TimeUnit.MILLISECONDS) : mailbox.poll();
                if (envelope != null && envelope != wake) handle(envelope);
                for (String session : new java.util.HashSet<>(dirtySessions)) {
                    // 先移除再发布，发布中产生的 callback/hasMore 才能留下下一批，不能被末尾 remove 吞掉。
                    dirtySessions.remove(session);
                    try { publishSession(session); }
                    catch (Exception failure) { dirtySessions.add(session); throw failure; }
                }
            } catch (InterruptedException interrupted) {
                Thread.currentThread().interrupt();
                return;
            } catch (Exception failure) {
                if (!closed) {
                    Log.w(TAG, "Device sync temporarily unavailable");
                    if (System.currentTimeMillis() - lastPresence > 45000)
                        controller.markRemoteCatalogOffline();
                    try { Thread.sleep(2000); }
                    catch (InterruptedException interrupted) {
                        Thread.currentThread().interrupt();
                        return;
                    }
                }
            }
        }
    }

    private void registered(JSONObject presence, CompletableFuture<Void> current) {
        String login = presence.optString("login_session_id");
        if (!receiptLogin.equals(login) || presence.optInt("maiim_version") != 1) {
            waiting.clear();
            controlCallbacks.forEach((id, callback) -> {
                if (controlCallbacks.remove(id, callback)) callback.accept(id, "设备登录或同步能力已更换");
            });
            commits.clear();
            if (!receiptLogin.isEmpty() && !receiptLogin.equals(login)) failLifecycle("设备登录已更换");
        }
        if (!localLoginSessionId.isEmpty() && !localLoginSessionId.equals(login)) endDesktop();
        localLoginSessionId = login;
        receiptLogin = presence.optInt("maiim_version") == 1 ? login : "";
        current.complete(null);
        for (Long id : commits.keySet()) feedback.execute(() -> flushCommit(id));
        if (recovering) {
            recovering = false;
            for (AndroidMaiIM.Pending pending : waiting.values()) feedback.execute(() -> lookup(pending));
        }
    }

    private void acknowledge(long id) {
        if (id <= 0 || closed) return;
        feedback.execute(() -> {
            try { request("ack", new JSONObject().put("ids", new JSONArray().put(id)), 15000); }
            catch (Exception lost) { /* An unacknowledged notification can be delivered again. */ }
        });
    }

    private void flushCommit(long id) {
        JSONObject body = commits.get(id);
        if (body == null || closed || !connected || receiptLogin.isEmpty() ||
            !receiptLogin.equals(localLoginSessionId)) return;
        try {
            request("session.commit", body, 15000);
            commits.remove(id, body);
        } catch (RequestFailure failure) {
            if (failure.status == 409 || failure.status == 400) commits.remove(id, body);
        } catch (Exception offline) { /* Next registration retries only the result. */ }
    }

    private void lookup(AndroidMaiIM.Pending pending) {
        if (closed || !connected || waiting.get(pending.id) != pending ||
            !pending.senderLogin.equals(localLoginSessionId)) return;
        try {
            JSONObject reply = request("session.query", pending.query(), 15000);
            receiveReceipt(null, reply.getJSONArray("receipts").getJSONObject(0));
        } catch (Exception missing) { /* Never redispatch the original operation here. */ }
    }

    private void receiveReceipt(JSONObject envelope, JSONObject packet) throws Exception {
        AndroidMaiIM.Pending pending = waiting.get(packet.optString("request_id"));
        if (pending == null) return;
        JSONObject value = pending.verified(envelope, packet, localLoginSessionId);
        if (value == null || !waiting.remove(pending.id, pending)) return;
        deliver(pending.source(), value);
        BiConsumer<String,String> callback = controlCallbacks.remove(pending.callback);
        if (callback != null) callback.accept(pending.callback, "");
    }

    private void deliver(JSONObject envelope, JSONObject completed) {
        if (completed.optString("type").equals("command_result")) {
            String id = completed.optString("command_id");
            forget(id);
        }
        controller.acceptRemotePayload(envelope, completed);
    }

    void watch(JSONObject room, boolean visible) {
        if (room == null || closed || !connected) return;
        String epoch = room.optString("session_epoch",room.optString("invoke_epoch"));
        if (epoch.isEmpty()) return;
        outbound.execute(() -> {
            try { request("local.watch", new JSONObject(room.toString()).put("session_epoch",epoch).put("visible", visible), 3000); }
            catch (Exception disconnected) { /* The next history selection binds the active room. */ }
        });
    }

    private void handle(JSONObject envelope) throws Exception {
        String kind = envelope.optString("kind");
        boolean nativeInput = kind.equals("session.input") || kind.equals("session.control");
        boolean invoked = !envelope.optString("invoke_epoch").isEmpty();
        if (kind.equals("command") || nativeInput) {
            final String login = localLoginSessionId;
            if ((nativeInput || invoked) && (login.isEmpty() ||
                !login.equals(envelope.optString("to_login_session_id")))) return;
            final long envelopeId = envelope.optLong("id");
            final boolean lifecycle = LIFECYCLE_SESSION.equals(envelope.optString("session_id"));
            JSONObject action = nativeInput ? AndroidMaiIM.ownerAction(envelope, login) : envelope.optJSONObject("payload");
            if (action != null) {
                action = new JSONObject(action.toString());
                if (action.optString("action").equals("prompt") && action.optString("requestId").isEmpty())
                    action.put("requestId", envelope.optString("client_message_id"));
            }
            if (!receivingCommands.add(envelopeId)) return;
            // 所属端按 Handler 顺序导入和接收，socket 信箱不等待模型、附件或界面操作。
            // 原命令仅在落库接收/明确拒绝后 ACK；重送中的同一 envelope 不重复排入 Handler。
            final boolean detailRead = action != null && action.optString("action").equals("get_tool_detail");
            final boolean taskRead = action != null && (action.optString("action").equals("session_task_list")
                || action.optString("action").equals("session_task_get"));
            final JSONObject received = action;
            Consumer<JSONObject> complete = result -> feedback.execute(() -> {
                try {
                    if (closed) return;
                    if (nativeInput || invoked) {
                        if (!login.equals(receiptLogin)) return;
                        if (lifecycle) requestPresenceRefresh();
                        else if (!detailRead && !taskRead) schedulePublish(envelope.optString("session_id"));
                        if (nativeInput) {
                            JSONObject body = AndroidMaiIM.commit(envelope, received, result);
                            commits.put(envelopeId, body);
                            lifecycleTimeouts.schedule(() -> commits.remove(envelopeId, body), 10, TimeUnit.MINUTES);
                            flushCommit(envelopeId);
                        } else {
                            request("session.resolve", new JSONObject().put("input_id", envelopeId)
                                .put("invoke_epoch", envelope.getString("invoke_epoch"))
                                .put("request_id", envelope.getString("client_message_id"))
                                .put("result", result), 15000);
                        }
                        return;
                    }
                    JSONObject response = new JSONObject().put("type", "command_result")
                        .put("command_id", envelope.optString("client_message_id")).put("result", result);
                    if (lifecycle) {
                        send(envelope.optString("from_slot"), envelope.optString("from_login_session_id"),
                            LIFECYCLE_SESSION, "event", response);
                        requestPresenceRefresh();
                    } else {
                        sendPayload(envelope, "event", response);
                        if (!detailRead && !taskRead) schedulePublish(envelope.optString("session_id"));
                    }
                    request("ack", new JSONObject().put("ids", new JSONArray().put(envelopeId)), 15000);
                } catch (Exception failure) {
                    if (!closed) Log.w(TAG, "Owner input receipt will be retried");
                } finally { receivingCommands.remove(envelopeId); }
            });
            if (lifecycle) controller.lifecycleForSync(action, complete);
            else controller.commandForSync(envelope.optString("session_id"), action, complete);
            return;
        } else if (kind.equals("event") && LIFECYCLE_SESSION.equals(envelope.optString("session_id"))) {
            acceptLifecycleResult(envelope);
        } else if (kind.equals("event")) {
            if (invoked) deliver(envelope, envelope.getJSONObject("payload"));
            else acceptChunk(envelope);
        }
        acknowledge(envelope.optLong("id"));
    }

    private void sendPayload(JSONObject envelope, String kind, JSONObject value) throws Exception {
        byte[] data = value.toString().getBytes(StandardCharsets.UTF_8);
        int count = Math.max(1, (data.length + 24 * 1024 - 1) / (24 * 1024));
        if (count > 128) throw new IllegalArgumentException("Session payload is too large");
        String transferId = newId();
        String digest = hex(MessageDigest.getInstance("SHA-256").digest(data));
        for (int index = 0; index < count; index++) {
            byte[] part = Arrays.copyOfRange(data, index * 24 * 1024,
                Math.min(data.length, (index + 1) * 24 * 1024));
            JSONObject chunk = new JSONObject().put("transfer_id", transferId)
                .put("chunk_index", index).put("chunk_count", count)
                .put("sha256", digest)
                .put("data_base64", Base64.getEncoder().encodeToString(part));
            send(envelope.optString("from_slot"), envelope.optString("from_login_session_id"),
                envelope.optString("session_id"), kind, chunk);
        }
    }

    private void acceptChunk(JSONObject envelope) throws Exception {
        JSONObject completed = incoming.accept(envelope);
        if (completed == null) return;
        deliver(envelope, completed);
    }

    void schedulePublish(String sessionId) {
        // Wake the idle publisher as soon as the controller coalesces a change.
        // A full mailbox already guarantees work on the next iteration.
        if (!closed && sessionId != null && !sessionId.isEmpty() && dirtySessions.add(sessionId))
            mailbox.offer(wake);
    }

    void requestPresenceRefresh() {
        lastPresence = 0;
        mailbox.offer(wake);
    }

    private void acceptLifecycleResult(JSONObject envelope) {
        JSONObject completed = envelope.optJSONObject("payload");
        if (completed == null || !completed.optString("type").equals("command_result")) return;
        String id = completed.optString("command_id");
        PendingLifecycle pending = pendingLifecycle.get(id);
        if (pending == null || !pending.slot.equals(envelope.optString("from_slot")) ||
            !pending.login.equals(envelope.optString("from_login_session_id"))) return;
        JSONObject result = completed.optJSONObject("result");
        if (pending.recoverable && envelope.optString("invoke_epoch").isEmpty()) return;
        if (result != null && !result.optBoolean("delivery_unknown") && !result.optBoolean("unknown"))
            forget(id);
        finishLifecycle(id, pending, result, result == null ? "所属设备未返回执行结果" : "");
    }

    void sendLifecycle(JSONObject device, JSONObject action,
                       BiConsumer<JSONObject, String> completion) {
        String toSlot = device.optString("device_slot");
        String toLogin = device.optString("login_session_id");
        if (closed || !device.optBoolean("online") || toSlot.isEmpty() || toLogin.isEmpty()) {
            completion.accept(null, "所属设备离线或同步服务不可用");
            return;
        }
        boolean typed = !device.optString("invoke_epoch").isEmpty();
        String key = new JSONArray().put(toSlot).put(toLogin).put(device.optString("invoke_epoch"))
            .put(action.optString("action")).put(action.optString("target_session_id"))
            .put(action.optString("workspace_path")).put(action.optString("backend")).toString();
        String id = typed ? retryIdByFingerprint.computeIfAbsent(key, ignored -> newId()) : newId();
        if (typed) fingerprintByCommandId.put(id, key);
        PendingLifecycle pending = new PendingLifecycle(toSlot, toLogin, completion);
        pending.recoverable = typed;
        if (pendingLifecycle.putIfAbsent(id, pending) != null) {
            completion.accept(null, "正在等待所属设备确认该操作");
            return;
        }
        try {
            lifecycleTimeouts.schedule(() -> finishLifecycle(id, pending, null,
                "所属设备执行状态未知，请先查看会话列表，避免重复操作"), 30, TimeUnit.SECONDS);
            outbound.execute(() -> {
                try {
                    if (pendingLifecycle.get(id) != pending) return;
                    AndroidMaiIM.Request command = new AndroidMaiIM.Request(device, LIFECYCLE_SESSION, action, id);
                    request(command.op, command.body, 15000);
                } catch (Exception failure) {
                    finishLifecycle(id, pending, null, failure.getMessage() == null
                        ? "设备同步请求失败" : failure.getMessage());
                }
            });
        } catch (RejectedExecutionException stopped) {
            finishLifecycle(id, pending, null, "设备同步服务已停止");
        }
    }

    static JSONArray publicationMessages(JSONObject page) {
        // Only the native event queue is eligible. The snapshot page is
        // local context and must not become a backfill after reconnect.
        java.util.Map<String, JSONObject> unique = new java.util.LinkedHashMap<>();
        JSONArray source = page.optJSONArray("messageUpdates");
        if (source != null) for (int i = 0; i < source.length(); i++) {
            JSONObject message = source.optJSONObject(i);
            if (message != null && !message.optString("id").isEmpty()) unique.put(message.optString("id"), message);
        }
        JSONArray result = new JSONArray();
        // Preserve the order of any active rows shared with the visible page.
        JSONArray window = page.optJSONArray("messages");
        if (window != null) for (int i = 0; i < window.length(); i++) {
            JSONObject row = window.optJSONObject(i);
            JSONObject event = row == null ? null : unique.remove(row.optString("id"));
            if (event != null) result.put(event);
        }
        for (JSONObject message : unique.values()) result.put(message);
        return result;
    }

    // 所有发布入口共用状态字段；后代问答只传独立 questionMessages，不能混进根历史分页。
    static JSONObject publishPayload(String session, JSONArray messages, JSONObject page) throws org.json.JSONException {
        JSONObject request = new JSONObject().put("session_id", session)
            .put("messages", messages == null ? new JSONArray() : messages)
            .put("busy", page.optBoolean("busy")).put("turnId", page.optString("turnId"));
        for (String name : new String[] {"permissions", "questions", "questionMessages"}) {
            JSONArray values = page.optJSONArray(name);
            request.put(name, values == null ? new JSONArray() : values);
        }
        JSONArray projections = new JSONArray(request.getJSONArray("questionMessages").toString());
        while (projections.length() > 0 && request.toString().getBytes(StandardCharsets.UTF_8).length > 95 * 1024) {
            projections.remove(0);
            request.put("questionMessages", projections);
        }
        return request;
    }
    private static String publishedStateDigest(JSONObject payload) throws Exception {
        return hex(MessageDigest.getInstance("SHA-256").digest(
            publishPayload(payload.optString("session_id"), new JSONArray(), payload).toString().getBytes(StandardCharsets.UTF_8)));
    }

    private void publishSession(String sessionId) throws Exception {
        final String before = "";
        JSONObject page = pendingPublishPages.page(sessionId, before);
        boolean retrying = page != null;
        if (page == null) {
            CompletableFuture<JSONObject> state = new CompletableFuture<>();
            controller.historyForSync(sessionId, before, 1, true, state::complete);
            page = state.get(15, TimeUnit.SECONDS);
            if (!page.optBoolean("ok")) return;
            // Native 远端队列已被消费；全部原 ID 发布成功前，重试必须使用同一份捕获页。
            pendingPublishPages.remember(sessionId, before, page);
        }
        JSONArray messages = publicationMessages(page);
        String stateDigest = publishedStateDigest(publishPayload(sessionId, new JSONArray(), page));
        for (int i = 0; i < messages.length(); i++) {
            JSONObject message = messages.optJSONObject(i);
            if (message == null) continue;
            String key = sessionId + ":" + message.optString("id");
            String digest = hex(MessageDigest.getInstance("SHA-256").digest(
                message.toString().getBytes(StandardCharsets.UTF_8)));
            if (digest.equals(publishedMessageDigests.get(key))) continue;
            JSONObject publication = publishPayload(sessionId, new JSONArray().put(message), page);
            request("publish", publication, 15000);
            publishedMessageDigests.put(key, digest);
            publishedStateDigests.put(sessionId, publishedStateDigest(publication));
        }
        // 若大正文裁掉显示投影，紧接着用独立小状态帧恢复全集；不能把裁剪误记成完整状态。
        if (!stateDigest.equals(publishedStateDigests.get(sessionId))) {
            request("publish", publishPayload(sessionId, new JSONArray(), page), 15000);
            publishedStateDigests.put(sessionId, stateDigest);
        }
        pendingPublishPages.complete(sessionId, before);
        if (retrying || page.optBoolean("hasMessageUpdates")) schedulePublish(sessionId);
    }

    String localSlot() { return slot; }
    String localLoginSessionId() { return localLoginSessionId; }

    void publishAttachedMessage(String sessionId, JSONObject message,
                                JSONArray permissions, JSONArray questions, JSONArray questionMessages,
                                boolean busy, String turnId) {
        if (closed) return;
        outbound.execute(() -> {
            for (int attempt = 0; attempt < 5 && !closed; attempt++) {
                try {
                    JSONObject page = new JSONObject().put("permissions", permissions).put("questions", questions)
                        .put("questionMessages", questionMessages).put("busy", busy).put("turnId", turnId);
                    request("publish", publishPayload(sessionId, new JSONArray().put(message), page), 15000);
                    publishedStateDigests.remove(sessionId);
                    schedulePublish(sessionId);
                    return;
                } catch (Exception failure) {
                    if (attempt == 4) Log.w(TAG,"Session attachment history sync failed");
                    else try { Thread.sleep(2000); }
                    catch (InterruptedException stopped) { Thread.currentThread().interrupt(); return; }
                }
            }
        });
    }

    void readRemoteHistory(JSONObject remote, String before, int limit,
                           BiConsumer<JSONObject, String> completion) {
        try {
            outbound.execute(() -> {
                JSONObject page = null;
                String error = "";
                try {
                    page = request("history", new JSONObject()
                        .put("owner_slot", remote.optString("device_slot"))
                        .put("session_id", remote.optString("id"))
                        .put("before", before).put("limit", limit), 15000);
                } catch (Exception failure) { error = failure.getMessage(); }
                completion.accept(page, error == null ? "设备同步失败" : error);
            });
        } catch (RejectedExecutionException stopped) {
            completion.accept(null, "设备同步服务已停止");
        }
    }

    private JSONObject send(String toSlot, String toLogin, String session, String kind,
                            JSONObject payload) throws Exception {
        return send(toSlot, toLogin, session, kind, payload, newId());
    }

    private JSONObject send(String toSlot, String toLogin, String session, String kind,
                            JSONObject payload, String messageId) throws Exception {
        return request("send", new JSONObject()
            .put("to_slot", toSlot).put("to_login_session_id", toLogin)
            .put("client_message_id", messageId).put("session_id", session)
            .put("kind", kind).put("payload", payload), 15000);
    }

    static String fingerprint(JSONObject remote, JSONObject action) throws Exception {
        StringBuilder canonical = new StringBuilder();
        for (String value : new String[] {remote.optString("device_slot"),
            remote.optString("login_session_id"), remote.optString("id"),
            remote.optString("session_epoch"), remote.optString("invoke_epoch"),
            action.optString("action"), action.optString("text"),
            action.optString("model"), action.optString("reasoningEffort"),
            action.optString("name"), action.optString("argument"),
            action.optString("id"), action.optString("decision"), action.optString("title"),
            // 同文的连续点击和不同轮次必须分开；仅网络重试复用同一 requestId。
            action.optString("turnId"), action.optString("requestId"), action.optString("quoteMessageId"),
            // Read-only pages must not share a retry envelope with another call or byte range.
            action.optString("messageId"), action.optString("partId"), action.optString("field"),
            action.optString("offset"), action.optString("limit"), action.optString("detailRevision"),
            action.optString("task_id"), action.optString("expected_revision"),
            action.optString("instruction"), action.optString("execute_at_utc_ms"),
            action.optString("repeat_interval_seconds"), action.optString("instruction_offset_bytes"),
            action.optString("instruction_limit_bytes"),
            action.optJSONArray("attachments") == null ? "" :
                action.optJSONArray("attachments").toString()})
            canonical.append(value.length()).append(':').append(value);
        return hex(MessageDigest.getInstance("SHA-256").digest(
            canonical.toString().getBytes(StandardCharsets.UTF_8)));
    }

    private void forget(String id) {
        String key = fingerprintByCommandId.remove(id);
        if (key != null) retryIdByFingerprint.remove(key, id);
    }

    String sendToRemote(JSONObject remote, String kind, JSONObject payload,
                        BiConsumer<String, String> completion) throws Exception {
        if (!"command".equals(kind)) throw new IOException("无效的会话操作");
        String name = payload.optString("action");
        String callback = newId();
        if (!name.equals("get_tool_detail") && !name.equals("get_session") &&
            !(name.equals("prompt") && !payload.optString("requestId").isEmpty())) {
            String key = fingerprint(remote, payload);
            callback = retryIdByFingerprint.computeIfAbsent(key, ignored -> newId());
            fingerprintByCommandId.put(callback, key);
        }
        final String messageId = callback;
        final AndroidMaiIM.Request command = new AndroidMaiIM.Request(remote, remote.getString("id"),
            new JSONObject(payload.toString()), messageId);
        if (closed) { completion.accept(messageId, "同步服务已停止"); return messageId; }
        try {
            // Control decisions bypass queued uploads and history requests.
            (command.op.equals("session.control") ? feedback : outbound).execute(() -> {
                try {
                    if (closed) throw new IOException("同步服务已停止");
                    if (!command.expectsReceipt()) {
                        request(command.op, command.body, 15000);
                        completion.accept(messageId, "");
                    } else submit(command, completion);
                } catch (Exception failure) {
                    completion.accept(messageId, failure.getMessage() == null ? "设备同步失败" : failure.getMessage());
                }
            });
        } catch (RejectedExecutionException stopped) {
            completion.accept(messageId, "同步服务已停止");
        }
        return messageId;
    }

    private void submit(AndroidMaiIM.Request command, BiConsumer<String,String> completion) throws Exception {
        String login = localLoginSessionId;
        if (login.isEmpty() || !login.equals(receiptLogin)) throw new IOException("同步连接正在恢复");
        AndroidMaiIM.Pending p = new AndroidMaiIM.Pending(command, login);
        boolean decision = p.action.equals("stop") || p.action.equals("permission");
        if (waiting.putIfAbsent(p.id, p) != null) throw new IOException("原操作仍在等待确认");
        if (decision) controlCallbacks.put(p.callback, completion);
        // Install correlation before sending: a host receipt may precede admission.
        try {
            for (int delay : new int[]{3,15}) lifecycleTimeouts.schedule(() -> {
                if (!closed && waiting.get(p.id) == p) feedback.execute(() -> lookup(p));
            }, delay, TimeUnit.SECONDS);
            lifecycleTimeouts.schedule(() -> {
                if (!waiting.remove(p.id,p)) return;
                BiConsumer<String,String> expired = controlCallbacks.remove(p.callback);
                if (expired != null) expired.accept(p.callback, "操作结果未知，请核对原会话");
            }, decision ? 30 : (command.body.has("attachments") ? 7200 : 30), TimeUnit.SECONDS);
            JSONObject accepted = request(command.op, command.body, 15000);
            if (!decision) completion.accept(p.callback, "");
            receiveReceipt(null, accepted);
        } catch (RequestFailure refused) {
            if (refused.status >= 500) return;
            if (!waiting.remove(p.id,p)) return;
            controlCallbacks.remove(p.callback);
            forget(p.callback);
            throw refused;
        } catch (Exception uncertain) {
            // The relay may have committed the request. The queue's timeout
            // retains the draft; a later lookup can still prove acceptance.
            if (waiting.get(p.id) == p && connected) lookup(p);
        }
    }
}

// One ordinary account tool environment borrowed by MaiAgent and Codex.
// Execution/storage remain in the existing IM session and cloud client. Native
// invocation metadata, not model arguments or retained UI, grants each call.
package com.kongshang.maichat;

import android.content.Context;
import android.os.Handler;
import android.os.Looper;
import com.kongshang.maichat.tools.MaiChatIMTools;
import com.kongshang.maichat.tools.MaiChatToolScope;
import java.io.File;
import java.io.IOException;
import java.nio.charset.StandardCharsets;
import java.util.*;
import java.util.concurrent.*;
import java.util.concurrent.atomic.*;
import java.util.function.Consumer;
import java.util.function.Predicate;
import org.json.JSONObject;

final class MaiAndroidAccountTools implements MaiMobileCodexBridge.ToolHandler {
    private static final Set<String> APPROVED = Collections.unmodifiableSet(new HashSet<>(Arrays.asList(
        "maichat_get_current_account", "maichat_list_contacts", "maichat_list_conversations",
        "maichat_get_messages", "maichat_search_messages", "maichat_get_unread_summary",
        "maichat_send_text", "maichat_send_media", "maichat_reply_message",
        "maichat_cloud_drive_list_media", "maichat_cloud_drive_search_media",
        "maichat_cloud_drive_list_folders", "maichat_cloud_drive_download_media", "maichat_cloud_drive_upload_media")));
    private static MaiAndroidAccountTools current;
    static Set<String> approvedTools() { return APPROVED; }

    // Pure Java binding: do not load native code, perform I/O or create a MaiAgent on Main.
    static synchronized MaiAndroidAccountTools bind(Context context, RemoteIMSessionController session) {
        MaiChatAuthClient auth = MaiChatAuthClient.shared(context);
        if (session == null || session.requiresLogin() || auth.accountId().isEmpty()) {
            if (current != null) current.revoke(); current = null; return null;
        }
        if (current != null && current.isCurrent() && current.imUser.equals(session.settings().loginUserId())) {
            current.session = session; return current;
        }
        if (current != null) current.revoke();
        current = new MaiAndroidAccountTools(context, auth, session, MaiMobileCodexBridge::invocationCurrent,
            action -> new Handler(Looper.getMainLooper()).post(action));
        return current;
    }
    static synchronized MaiAndroidAccountTools current() { return current != null && current.isCurrent() ? current : null; }
    static synchronized void unbind(RemoteIMSessionController session) {
        if (current != null && current.session == session) current.session = null;
    }

    final String account, imUser;
    final long loginGeneration, nativeGeneration;
    private final Context context;
    private final MaiChatAuthClient auth;
    private final AtomicBoolean active = new AtomicBoolean(true);
    private final AtomicLong host = new AtomicLong();
    private final Set<String> workspaces = ConcurrentHashMap.newKeySet();
    private final Set<String> canceledTurns = ConcurrentHashMap.newKeySet();
    private final AtomicBoolean turnFenceFull = new AtomicBoolean();
    private final Predicate<String> tickets;
    private final Consumer<Runnable> postUi;
    private volatile RemoteIMSessionController session;

    MaiAndroidAccountTools(Context context, MaiChatAuthClient auth, RemoteIMSessionController session,
                           Predicate<String> tickets, Consumer<Runnable> postUi) {
        this.context = context.getApplicationContext(); this.auth = auth; this.session = session;
        account = auth.accountId(); loginGeneration = auth.accountSessionGeneration();
        imUser = session.settings().loginUserId();
        long random = UUID.randomUUID().getMostSignificantBits() & Long.MAX_VALUE;
        nativeGeneration = random == 0 ? 1 : random;
        this.tickets = tickets; this.postUi = postUi;
    }
    boolean isCurrent() {
        return active.get() && !account.isEmpty() && account.equals(auth.accountId())
            && loginGeneration == auth.accountSessionGeneration();
    }
    private static String turnKey(String session, String turn) { return session.length() + ":" + session + turn; }
    void cancelTurn(String session, String turn) {
        if (session == null || turn == null || session.isEmpty() || turn.isEmpty()) return;
        // Do not evict an older cancellation while its original native callback
        // might still be queued. Reopening the account recreates this bounded host.
        if (canceledTurns.size() >= 1024) { turnFenceFull.set(true); return; }
        canceledTurns.add(turnKey(session, turn));
    }
    // Only after the original runtime returned destroy0: its old callbacks can
    // no longer arrive, while a cold Core may reuse that thread's turn counter.
    void retiredThreads(Collection<String> threads) {
        for(String thread:threads){String prefix=thread.length()+":"+thread;canceledTurns.removeIf(key->key.startsWith(prefix));}
        if(canceledTurns.size()<1024)turnFenceFull.set(false);
    }
    MaiAndroidCodexCredentials credentials() {
        return credentials(() -> true);
    }
    MaiAndroidCodexCredentials credentials(java.util.function.BooleanSupplier backendActive) {
        return new MaiAndroidCodexCredentials(auth, account, loginGeneration, nativeGeneration,
            () -> backendActive.getAsBoolean() && isCurrent());
    }
    void allowWorkspace(File workspace) throws IOException {
        if (!isCurrent()) throw new IOException("MaiChat account changed");
        workspaces.add(workspace.getCanonicalPath());
    }
    long nativeHost() throws IOException {
        if (Looper.myLooper() == Looper.getMainLooper()) throw new IOException("Tool host must load on a worker");
        if (!isCurrent()) throw new IOException("MaiChat account changed");
        long existing = host.get(); if (existing > 0) return existing;
        if (existing < 0) throw new IOException("Tool host revoked");
        long created = MaiMobileCodexBridge.createToolHost(this);
        if (created == 0) throw new IOException("Account tool host unavailable");
        if (!host.compareAndSet(0, created)) MaiMobileCodexBridge.destroyToolHost(created);
        existing = host.get();
        if (existing <= 0 || !isCurrent()) { revoke(); throw new IOException("Tool host revoked"); }
        return existing;
    }
    void revoke() {
        active.set(false);
        long retired = host.getAndSet(-1);
        if (retired > 0) {
            MaiMobileCodexBridge.revokeToolHost(retired);
            MaiMobileCodexBridge.destroyToolHost(retired);
        }
    }
    private static JSONObject parse(byte[] value) throws Exception {
        if (value == null || value.length == 0 || value.length > 65536) throw new IOException("Invalid host request");
        return new JSONObject(new String(value, StandardCharsets.UTF_8));
    }
    private static byte[] result(boolean ok, Object output, String code) {
        try {
            JSONObject value = new JSONObject().put("ok", ok);
            if (ok) value.put("output", output);
            else value.put("errorCode", code).put("error", "原调用已结束、账号不可用或工具未完成；写入状态不明时请先查询，勿重复发送。");
            return value.toString().getBytes(StandardCharsets.UTF_8);
        } catch (Exception impossible) { return "{\"ok\":false,\"errorCode\":\"internal\"}".getBytes(StandardCharsets.UTF_8); }
    }
    public byte[] call(byte[] name, byte[] arguments, byte[] invocation) {
        try {
            if (Looper.myLooper() == Looper.getMainLooper()) return result(false, null, "internal");
            String tool = name == null ? "" : new String(name, StandardCharsets.UTF_8);
            if (!APPROVED.contains(tool)) return result(false, null, "unsupported");
            JSONObject metadata = parse(invocation), input = parse(arguments);
            String id = metadata.getString("id"), thread = metadata.getString("sessionId");
            String turn = metadata.optString("turnId");
            File workspace = new File(metadata.getString("workspace")).getCanonicalFile();
            RemoteIMSessionController ownerSession = session;
            if (ownerSession == null || id.isEmpty() || thread.isEmpty() || !workspaces.contains(workspace.getPath()))
                return result(false, null, "canceled");
            MaiChatToolScope scope = new MaiChatToolScope() {
                public String userId() { return imUser; }
                public long authGeneration() { return loginGeneration; }
                public String sessionId() { return thread; }
                public File workspace() { return workspace; }
                public boolean isCurrent() {
                    return MaiAndroidAccountTools.this.isCurrent() && session == ownerSession
                        && !turnFenceFull.get() && !canceledTurns.contains(turnKey(thread, turn))
                        && imUser.equals(ownerSession.settings().loginUserId()) && tickets.test(id);
                }
                public File workspaceFile(String path) throws Exception {
                    if (!isCurrent()) throw new IOException("Original invocation revoked");
                    return AIAssistantPathPolicy.resolve(workspace, workspace, path);
                }
                public <T> T effect(Callable<T> operation) throws Exception {
                    return onUi(operation, this);
                }
            };
            if (!scope.isCurrent()) return result(false, null, "canceled");
            // Replace reserved fields from the trusted host, even if model JSON
            // contains names resembling internal metadata.
            input.put("workspace_path", workspace.getPath()).put("session_id", thread)
                .put("_account_im_user_id", imUser).put("_account_auth_generation", loginGeneration);
            Object output;
            if (tool.startsWith("maichat_cloud_drive_")) {
                // Schema arguments remain untouched for ordinary cloud requests.
                JSONObject cloud = parse(arguments);
                output = MaiCloudDriveAgentTools.executeScoped(context, tool, cloud, scope);
            } else {
                MaiChatIMTools executor = new MaiChatIMTools(context, null, ownerSession);
                boolean worker = tool.equals("maichat_get_current_account") || tool.equals("maichat_get_messages")
                    || tool.equals("maichat_search_messages") || tool.equals("maichat_send_media");
                output = worker ? executor.executeScoped(tool, input, scope)
                    : onUi(() -> executor.executeScoped(tool, input, scope), scope);
            }
            return scope.isCurrent() ? result(true, output, "") : result(false, null, "canceled");
        } catch (MaiCloudDriveAgentTools.Failure failure) { return result(false, null, failure.code); }
        catch (Exception failure) { return result(false, null, "canceled"); }
    }
    private <T> T onUi(Callable<T> operation, MaiChatToolScope scope) throws Exception {
        if (Looper.myLooper() == Looper.getMainLooper()) {
            if (!scope.isCurrent()) throw new IOException("Original call ended");
            return operation.call();
        }
        CompletableFuture<T> result = new CompletableFuture<>();
        AtomicBoolean abandoned = new AtomicBoolean();
        Object admission = new Object();
        postUi.accept(() -> {
            synchronized (admission) {
                if (abandoned.get() || !scope.isCurrent()) { result.completeExceptionally(new IOException("Original call ended")); return; }
                try { result.complete(operation.call()); }
                catch (Exception failure) { result.completeExceptionally(failure); }
            }
        });
        long deadline = System.nanoTime() + TimeUnit.SECONDS.toNanos(15);
        try {
            while (scope.isCurrent() && System.nanoTime() < deadline) {
                try { return result.get(100, TimeUnit.MILLISECONDS); }
                catch (TimeoutException waiting) { /* Recheck the original ticket, not current UI selection. */ }
            }
            throw new IOException("Original tool call ended before UI execution");
        } finally { synchronized (admission) { abandoned.set(true); } }
    }
}

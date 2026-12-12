// 文件作用：Android 移动端 Agent 工具与宿主能力；MaiChatIMTools 负责 Agent 工具注册、调用与结果返回，本文件给出其实现。
// 主要入口：hostListContacts、hostListConversations、hostGetMessages、hostSearchMessages。
// 直接依赖：com.kongshang.maichat.AIAssistantController、com.kongshang.maichat.MainActivity、
// com.kongshang.maichat.MessageQuote、com.kongshang.maichat.RemoteIMContact；实现与这些接口协作。
package com.kongshang.maichat.tools;

import android.graphics.Bitmap;
import android.content.Context;
import android.graphics.BitmapFactory;
import android.media.MediaMetadataRetriever;
import android.os.Build;
import android.os.Handler;
import android.os.Looper;
import android.webkit.MimeTypeMap;
import com.kongshang.maichat.AIAssistantController;
import com.kongshang.maichat.MainActivity;
import com.kongshang.maichat.MessageQuote;
import com.kongshang.maichat.RemoteIMContact;
import com.kongshang.maichat.RemoteIMGroup;
import com.kongshang.maichat.RemoteIMGroupMessage;
import com.kongshang.maichat.RemoteIMMessage;
import com.kongshang.maichat.RemoteIMMessageHistory;
import com.kongshang.maichat.RemoteIMMediaPaths;
import com.kongshang.maichat.RemoteIMMediaStore;
import com.kongshang.maichat.RemoteIMQuote;
import com.kongshang.maichat.RemoteIMSessionController;
import com.kongshang.maichat.RemoteIMVideoAttachment;
import java.io.File;
import java.io.FileOutputStream;
import java.io.IOException;
import java.nio.file.Files;
import java.util.ArrayList;
import java.util.HashSet;
import java.util.List;
import java.util.Locale;
import java.util.Set;
import java.util.concurrent.CountDownLatch;
import java.util.concurrent.TimeUnit;
import java.util.concurrent.atomic.AtomicReference;
import org.json.JSONArray;
import org.json.JSONException;
import org.json.JSONObject;

public final class MaiChatIMTools {
    private final MainActivity activity;
    private final Context context;
    private final RemoteIMSessionController session;
    private final AvatarRequests avatarRequests = new AvatarRequests();
    private final ThreadLocal<MaiChatToolScope> invocation = new ThreadLocal<>();

    MaiChatIMTools(MainActivity activity, RemoteIMSessionController session) {
        this(activity, activity, session);
    }

    public MaiChatIMTools(Context context, MainActivity activity, RemoteIMSessionController session) {
        this.activity = activity;
        this.context = context == null ? null : context.getApplicationContext();
        this.session = session;
    }

    /** The same executor accepts a captured host scope without initializing an Agent. */
    public Object executeScoped(String tool, JSONObject arguments, MaiChatToolScope scope) throws Exception {
        if (scope == null) throw new IOException("工具调用缺少原始作用域");
        MaiChatToolScope previous = invocation.get();
        invocation.set(scope);
        try { requireCurrent(); return execute(tool, arguments); }
        finally { if (previous == null) invocation.remove(); else invocation.set(previous); }
    }

    private void requireCurrent() throws IOException {
        MaiChatToolScope scope = invocation.get();
        if (scope != null && !scope.isCurrent()) throw new IOException("原工具调用或账号已取消");
    }

    private void requireCurrent(File unqueuedCopy) throws IOException {
        try { requireCurrent(); }
        catch (IOException canceled) { Files.deleteIfExists(unqueuedCopy.toPath()); throw canceled; }
    }

    Object execute(String tool, JSONObject arguments) throws Exception {
        if (tool.equals("maichat_cancel_avatar")) {
            avatarRequests.cancel(arguments.getString("request_id"));
            return new JSONObject().put("canceled", true);
        }
        if (tool.equals("maichat_get_current_account")) return hostCurrentAccount(arguments);
        if (session == null || session.requiresLogin())
            throw new IllegalStateException("MaiChat 尚未登录");
        switch (tool) {
            // 密码不经过宿主 JSON：只打开与设置页共用的表单，或读原账号绑定的状态。
            case "maichat_change_password": return activity.passwordChangeRequestForAgent(arguments);
            case "maichat_request_account_deletion": return hostRequestAccountDeletion(arguments);
            case "maichat_list_safety_reports": return hostListSafetyReports(arguments);
            case "maichat_list_contacts": return hostListContacts(arguments);
            case "maichat_request_friend": return hostRequestFriend(arguments);
            case "maichat_set_nickname": return hostSetNickname(arguments);
            case "maichat_set_avatar": return hostSetAvatar(arguments);
            case "maichat_list_conversations": return hostListConversations(arguments);
            case "maichat_get_messages": return hostGetMessages(arguments);
            case "maichat_search_messages": return hostSearchMessages(arguments);
            case "maichat_get_unread_summary": return hostUnreadSummary();
            case "maichat_send_text": return hostSendText(arguments, false);
            case "maichat_send_media": return hostSendMedia(arguments);
            case "maichat_reply_message": return hostSendText(arguments, true);
            case "maichat_broadcast_text": return hostBroadcastText(arguments);
            case "maichat_list_groups": return hostListGroups(arguments);
            case "maichat_create_group": return hostCreateGroup(arguments);
            case "maichat_get_group_messages": return hostGetGroupMessages(arguments);
            case "maichat_send_group_text": return hostSendGroupText(arguments);
            default: throw new IllegalArgumentException("未知 MaiChat 宿主工具：" + tool);
        }
    }

    private JSONObject hostRequestAccountDeletion(JSONObject arguments) throws Exception {
        requireNoArguments(arguments);
        if (Looper.myLooper() != Looper.getMainLooper())
            throw new IllegalStateException("注销账号表单须在界面线程打开");
        // 只打开与设置页相同的安全表单，不接收或返回密码、验证码和校验回执。
        return activity.openAccountDeletionForAgent();
    }

    private JSONObject hostListSafetyReports(JSONObject arguments) throws Exception {
        requireNoArguments(arguments);
        if (Looper.myLooper() == Looper.getMainLooper())
            throw new IllegalStateException("安全报告不能阻塞界面线程");
        return activity.safetyReportsForAgent();
    }

    private static void requireNoArguments(JSONObject arguments) {
        if (arguments == null || arguments.length() != 0)
            throw new IllegalArgumentException("此工具不接受参数");
    }

    void onDestroy() { avatarRequests.cancelAll(); }

    /** 隐藏取消桥可能比原请求先到；有界墓碑防止取消丢失，也不永久保留过期请求 ID。 */
    static final class AvatarRequests {
        private final java.util.Map<String, AvatarRequest> active = new java.util.HashMap<>();
        private final java.util.LinkedHashMap<String, Boolean> pending = new java.util.LinkedHashMap<>();

        synchronized AvatarRequest begin(String id) throws IOException {
            if (id == null || id.isEmpty() || id.length() > 256)
                throw new IOException("头像请求标识无效");
            if (pending.remove(id) != null) throw new IOException("头像更新已取消");
            if (active.containsKey(id)) throw new IOException("头像请求已在处理");
            AvatarRequest request = new AvatarRequest();
            active.put(id, request);
            return request;
        }

        void cancel(String id) throws IOException {
            if (id == null || id.isEmpty() || id.length() > 256)
                throw new IOException("头像请求标识无效");
            AvatarRequest request;
            synchronized (this) {
                request = active.get(id);
                if (request == null) {
                    pending.put(id, true);
                    while (pending.size() > 256) pending.remove(pending.keySet().iterator().next());
                }
            }
            if (request != null) request.cancel();
        }

        synchronized void finish(String id, AvatarRequest request) {
            if (active.get(id) == request) active.remove(id);
        }

        void cancelAll() {
            List<AvatarRequest> requests;
            synchronized (this) {
                requests = new ArrayList<>(active.values());
                active.clear(); pending.clear();
            }
            for (AvatarRequest request : requests) request.cancel();
        }
    }

    static final class AvatarRequest {
        private volatile boolean canceled;
        private RemoteIMSessionController.AccountTask task;

        boolean isCanceled() { return canceled; }

        void bind(RemoteIMSessionController.AccountTask value) {
            boolean cancel;
            synchronized (this) { task = value; cancel = canceled; }
            if (cancel) value.cancel();
        }

        void cancel() {
            RemoteIMSessionController.AccountTask current;
            synchronized (this) { canceled = true; current = task; }
            if (current != null) current.cancel();
        }
    }

    private java.util.function.BooleanSupplier accountScope(JSONObject arguments) {
        String owner = arguments.optString("_account_im_user_id");
        long generation = arguments.optLong("_account_auth_generation", -1);
        String workspace = arguments.optString("workspace_path");
        String sessionId = arguments.optString("session_id");
        MaiChatToolScope scope = invocation.get();
        if (scope != null) return () -> scope.matches(owner, generation, workspace, sessionId)
            && session != null && owner.equals(session.settings().loginUserId());
        AIAssistantController controller = AIAssistantController.initializedAccountToolOwner();
        return () -> controller != null &&
            controller.accountToolScopeMatches(owner, generation, workspace, sessionId) &&
            session != null && owner.equals(session.settings().loginUserId());
    }

    private boolean accountIdentityMatches(JSONObject arguments) {
        String owner = arguments.optString("_account_im_user_id");
        MaiChatToolScope scope = invocation.get();
        if (scope != null) return scope.identityMatches(owner, arguments.optLong("_account_auth_generation", -1))
            && session != null && owner.equals(session.settings().loginUserId());
        AIAssistantController controller = AIAssistantController.initializedAccountToolOwner();
        return controller != null && controller.accountToolIdentityMatches(owner,
            arguments.optLong("_account_auth_generation", -1)) && session != null &&
            owner.equals(session.settings().loginUserId());
    }

    static JSONObject currentAccountJson(RemoteIMSessionController.CurrentAccount profile)
            throws JSONException {
        JSONObject output = new JSONObject().put("logged_in", profile.loggedIn);
        if (!profile.loggedIn) return output;
        return output.put("account_id", profile.accountId).put("im_user_id", profile.imUserId)
            .put("nickname", profile.nickname == null ? JSONObject.NULL : profile.nickname)
            .put("phone_masked", profile.phoneMasked == null ? JSONObject.NULL : profile.phoneMasked)
            .put("avatar_url", profile.avatarUrl == null ? JSONObject.NULL : profile.avatarUrl);
    }

    private JSONObject hostCurrentAccount(JSONObject arguments) throws Exception {
        if (Looper.myLooper() == Looper.getMainLooper())
            throw new IllegalStateException("账号资料查询不能阻塞界面线程");
        java.util.function.BooleanSupplier scope = accountScope(arguments);
        if (!scope.getAsBoolean()) throw new IllegalStateException("登录账号或工作区已变化");
        CountDownLatch complete = new CountDownLatch(1);
        AtomicReference<RemoteIMSessionController.CurrentAccount> profile = new AtomicReference<>();
        AtomicReference<String> error = new AtomicReference<>();
        RemoteIMSessionController.AccountTask task = session.getCurrentAccount(scope, (value, failure) -> {
            profile.set(value); error.set(failure); complete.countDown();
        });
        try {
            if (!complete.await(60, TimeUnit.SECONDS))
                throw new IllegalStateException("当前账号资料查询超时");
            if (error.get() != null) throw new IllegalStateException(error.get());
            if (!scope.getAsBoolean() || profile.get() == null)
                throw new IllegalStateException("登录账号或工作区已变化");
            return currentAccountJson(profile.get());
        } finally { task.cancel(); }
    }

    private JSONObject hostSetAvatar(JSONObject arguments) throws Exception {
        if (Looper.myLooper() == Looper.getMainLooper())
            throw new IllegalStateException("头像更新不能阻塞界面线程");
        java.util.function.BooleanSupplier scope = accountScope(arguments);
        if (!scope.getAsBoolean()) throw new IllegalStateException("登录账号或工作区已变化");
        String requestId = arguments.getString("request_id");
        AvatarRequest request = avatarRequests.begin(requestId);
        CountDownLatch complete = new CountDownLatch(1);
        AtomicReference<String> avatar = new AtomicReference<>();
        AtomicReference<String> error = new AtomicReference<>();
        RemoteIMSessionController.AccountTask task = null;
        try {
            File source = avatarWorkspaceFile(arguments.getString("path"),
                arguments.getString("workspace_path"));
            task = session.setSelfAvatar(source, scope, request::isCanceled,
                (value, failure) -> { avatar.set(value); error.set(failure); complete.countDown(); });
            request.bind(task);
            if (!complete.await(120, TimeUnit.SECONDS))
                throw new IllegalStateException("头像更新尚未确认，请稍后查询当前头像");
            if (error.get() != null) throw new IllegalStateException(error.get());
            if (!accountIdentityMatches(arguments) || avatar.get() == null || avatar.get().isEmpty())
                throw new IllegalStateException("登录账号或工作区已变化");
            return new JSONObject().put("updated", true).put("avatar_url", avatar.get());
        } finally {
            avatarRequests.finish(requestId, request);
            if (task != null) task.cancel();
        }
    }

    static File avatarWorkspaceFile(String path, String workspace) throws IOException {
        File input = new File(path);
        // canonicalFile 在 Windows 不保证解析符号链接；按实际文件归属判断，允许根内链接。
        File root = new File(workspace).toPath().toRealPath().toFile();
        File source = input.toPath().toRealPath().toFile();
        if (!input.isAbsolute() || !source.toPath().startsWith(root.toPath()) ||
                !source.isFile() || !source.canRead())
            throw new IOException("头像必须是当前会话工作区内可读取的图片");
        return source;
    }

    private JSONObject hostListContacts(JSONObject arguments) throws JSONException {
        String query = arguments.optString("query").trim().toLowerCase(Locale.ROOT);
        int limit = hostToolLimit(arguments);
        JSONArray values = new JSONArray();
        for (RemoteIMContact contact : session.chatState().contacts()) {
            if (!query.isEmpty()
                && !contact.userId().toLowerCase(Locale.ROOT).contains(query)
                && !contact.displayName().toLowerCase(Locale.ROOT).contains(query)) continue;
            values.put(new JSONObject()
                .put("user_id", contact.userId())
                .put("display_name", contact.displayName())
                .put("group", contact.groupName()));
            if (values.length() >= limit) break;
        }
        return new JSONObject().put("contacts", values).put("count", values.length());
    }

    private JSONObject hostRequestFriend(JSONObject arguments) throws JSONException {
        String account = arguments.optString("account").trim();
        String phone = account.replaceAll("[ -]", "");
        if (!account.matches("[A-Za-z0-9_-]{1,128}") &&
            !phone.matches("(\\+86)?1[3-9][0-9]{9}"))
            throw new IllegalArgumentException("account 必须是手机号或 MaiChat 账号 ID");
        if (account.equals(session.chatState().ownerUserId()))
            throw new IllegalArgumentException("不能添加自己为好友");
        session.addContact(account);
        return new JSONObject().put("queued", true).put("account", account);
    }

    private JSONObject hostSetNickname(JSONObject arguments) throws JSONException {
        Object raw = arguments.opt("nickname");
        if (!(raw instanceof String))
            throw new IllegalArgumentException("nickname 必须是字符串");
        String nickname = ((String) raw).trim();
        if (nickname.codePointCount(0, nickname.length()) > 32
            || nickname.getBytes(java.nio.charset.StandardCharsets.UTF_8).length > 120)
            throw new IllegalArgumentException("昵称最多 32 个字符且不能超过 120 字节");
        session.setNickname(nickname, error -> {});
        return new JSONObject().put("queued", true).put("nickname", nickname);
    }

    private JSONObject hostListConversations(JSONObject arguments) throws JSONException {
        List<JSONObject> rows = new ArrayList<>();
        for (RemoteIMContact contact : session.chatState().contacts()) {
            RemoteIMMessage latest = session.latestMessageWith(contact.userId());
            if (latest == null) continue;
            rows.add(new JSONObject()
                .put("peer_id", contact.userId())
                .put("display_name", contact.displayName())
                .put("unread", session.unreadCount(contact.userId()))
                .put("latest", hostMessageJson(latest, contact.userId())));
        }
        rows.sort((left, right) -> Long.compare(
            right.optJSONObject("latest").optLong("created_at_ms"),
            left.optJSONObject("latest").optLong("created_at_ms")));
        JSONArray values = new JSONArray();
        int limit = hostToolLimit(arguments);
        for (int index = 0; index < rows.size() && index < limit; index += 1)
            values.put(rows.get(index));
        return new JSONObject().put("conversations", values).put("count", values.length());
    }

    private JSONObject hostGetMessages(JSONObject arguments) throws Exception {
        if (arguments.has("query")) throw new IllegalArgumentException("get_messages 不接受 query");
        return hostPersistedMessages(arguments, false);
    }

    private JSONObject hostSearchMessages(JSONObject arguments) throws Exception {
        return hostPersistedMessages(arguments, true);
    }

    private JSONObject hostPersistedMessages(JSONObject arguments, boolean search) throws Exception {
        if (Looper.myLooper() == Looper.getMainLooper())
            throw new IllegalStateException("本机消息查询不能阻塞界面线程");
        String peer = historyString(arguments, "peer_id");
        String text = search ? historyString(arguments, "query") : null;
        Long rawLimit = historyInteger(arguments, "limit", false);
        if (rawLimit != null && rawLimit < 1) throw new IllegalArgumentException("limit 必须大于零");
        RemoteIMMessageHistory.Query query = new RemoteIMMessageHistory.Query(peer, text,
            rawLimit == null ? 50 : (int) Math.min(200L, rawLimit), historyString(arguments, "kind"),
            historyString(arguments, "direction"), historyInteger(arguments, "since_ms", true),
            historyInteger(arguments, "until_ms", true), historyString(arguments, "cursor"));
        java.util.function.BooleanSupplier scope = arguments.has("_account_im_user_id")
            ? accountScope(arguments) : () -> true;
        CountDownLatch completed = new CountDownLatch(1);
        AtomicReference<RemoteIMMessageHistory.Page> result = new AtomicReference<>();
        AtomicReference<String> error = new AtomicReference<>();
        RemoteIMSessionController.AccountTask task = session.queryPersistedMessages(query, scope, (page, failure) -> {
            result.set(page); error.set(failure); completed.countDown();
        });
        try {
            // 包含主线程交接、数据库排队和执行；超时取消 SQLite，不能无限等待 CountDownLatch。
            if (!completed.await(7, TimeUnit.SECONDS)) throw new IllegalStateException("本机消息查询超时");
            if (error.get() != null) throw new IllegalStateException(error.get());
            RemoteIMMessageHistory.Page page = result.get();
            if (!scope.getAsBoolean() || !session.isMessageHistoryCurrent(page))
                throw new IllegalStateException("登录账号已变化");
            JSONArray values = new JSONArray();
            // 持久化查询只序列化已有字段，图片也不能初始化 Agent、读取媒体或物化工作区文件。
            for (RemoteIMMessageHistory.Row row : page.rows)
                values.put(new JSONObject().put("id", row.id).put("peer_id", row.peerId)
                    .put("sender_id", row.senderId).put("text", row.text).put("kind", row.kind)
                    .put("direction", row.direction).put("created_at_ms", Long.toString(row.createdAtMs)));
            if (!scope.getAsBoolean() || !session.isMessageHistoryCurrent(page))
                throw new IllegalStateException("登录账号已变化");
            JSONObject output = new JSONObject().put(search ? "query" : "peer_id", search ? text : peer)
                .put(search ? "matches" : "messages", values).put("count", values.length())
                .put("limit", query.limit).put("has_more", page.hasMore)
                .put("next_cursor", page.nextCursor == null ? JSONObject.NULL : page.nextCursor)
                .put("coverage", "local_persisted").put("local_available", true)
                .put("cloud_history_complete", false).put("snapshot", false).put("scope", "direct")
                .put("order", "created_at_ms_desc_id_desc")
                .put("status", values.length() == 0 && query.cursor.isEmpty() ? "no_matches" : "ok");
            return output;
        } catch (InterruptedException canceled) {
            Thread.currentThread().interrupt();
            throw new IllegalStateException("本机消息查询已取消");
        } finally { task.cancel(); }
    }

    private static String historyString(JSONObject input, String key) {
        if (!input.has(key)) return "";
        Object raw = input.opt(key);
        if (!(raw instanceof String)) throw new IllegalArgumentException(key + " 必须是字符串");
        return ((String) raw).trim();
    }

    private static Long historyInteger(JSONObject input, String key, boolean allowString) {
        if (!input.has(key)) return null;
        Object raw = input.opt(key);
        if (raw instanceof Integer || raw instanceof Long || raw instanceof Short || raw instanceof Byte)
            return ((Number) raw).longValue();
        if (allowString && raw instanceof String && ((String) raw).matches("-?[0-9]+")) {
            try { return Long.parseLong((String) raw); }
            catch (NumberFormatException overflow) { throw new IllegalArgumentException(key + " 超出整数范围"); }
        }
        throw new IllegalArgumentException(key + " 必须是整数毫秒或十进制字符串");
    }

    private JSONObject hostUnreadSummary() throws JSONException {
        JSONArray values = new JSONArray();
        for (RemoteIMContact contact : session.chatState().contacts()) {
            int unread = session.unreadCount(contact.userId());
            if (unread <= 0) continue;
            values.put(new JSONObject()
                .put("peer_id", contact.userId())
                .put("display_name", contact.displayName())
                .put("unread", unread));
        }
        return new JSONObject().put("total_unread", session.totalUnreadCount())
            .put("conversations", values);
    }

    private JSONObject hostSendText(JSONObject arguments, boolean reply) throws Exception {
        String peer = arguments.optString("peer_id").trim();
        String text = arguments.optString("text").trim();
        if (peer.isEmpty() || text.isEmpty())
            throw new IllegalArgumentException("peer_id 和 text 不能为空");
        boolean contactExists = false;
        for (RemoteIMContact contact : session.chatState().contacts())
            if (peer.equals(contact.userId())) contactExists = true;
        if (!contactExists) throw new IllegalArgumentException("peer_id 不是 MaiChat 好友");
        RemoteIMQuote quote = null;
        if (reply) {
            String messageId = arguments.optString("message_id").trim();
            if (messageId.isEmpty()) throw new IllegalArgumentException("message_id 不能为空");
            RemoteIMMessage source = null;
            for (RemoteIMMessage message : session.chatState().messagesWith(peer))
                if (messageId.equals(message.id())) source = message;
            if (source == null) throw new IllegalArgumentException("找不到要回复的消息");
            quote = MessageQuote.from(source);
        }
        requireCurrent();
        final RemoteIMQuote originalQuote = quote;
        RemoteIMMessage queued = effect(() -> session.sendTextMessageTo(peer, text, originalQuote));
        return new JSONObject().put("sent", true).put("peer_id", peer)
            .put("message_id", queued.id());
    }

    private JSONObject hostSendMedia(JSONObject arguments) throws Exception {
        String peer = arguments.optString("peer_id", "").trim();
        String kind = arguments.optString("type", "").trim();
        String caption = arguments.optString("caption", "").trim();
        MaiChatToolScope scope = invocation.get();
        File source = scope != null ? scope.workspaceFile(arguments.optString("file_path", ""))
            : AIAssistantController.shared(activity).workspaceFile(arguments.optString("file_path", ""));
        requireCurrent();
        boolean contactExists = false;
        for (RemoteIMContact contact : session.chatState().contacts())
            if (peer.equals(contact.userId())) contactExists = true;
        if (!contactExists || source == null || !source.isFile())
            throw new IllegalArgumentException("peer_id 和工作区 file_path 必须有效");
        if (!kind.equals("image") && !kind.equals("video") && !kind.equals("audio")
                && !kind.equals("file"))
            throw new IllegalArgumentException("type 只能是 image、video、audio 或 file");
        if (source.length() <= 0 || source.length() > (kind.equals("image")
            ? 20L * 1024 * 1024 : 1024L * 1024 * 1024))
            throw new IllegalArgumentException("媒体文件为空或超出大小限制");
        RemoteIMMediaStore store = new RemoteIMMediaStore(RemoteIMMediaPaths.forApp(context));
        File copied = store.createOutgoingFile("agent-" + java.util.UUID.randomUUID()
            + source.getName());
        try {
            Files.copy(source.toPath(), copied.toPath());
        } catch (IOException error) {
            Files.deleteIfExists(copied.toPath());
            throw error;
        }
        RemoteIMMessage queued;
        requireCurrent(copied);
        if (kind.equals("image")) {
            BitmapFactory.Options options = new BitmapFactory.Options();
            options.inJustDecodeBounds = true;
            BitmapFactory.decodeFile(copied.getAbsolutePath(), options);
            if (options.outWidth <= 0 || options.outHeight <= 0)
                throw new IllegalArgumentException("图片无法解码");
            requireCurrent(copied);
            queued = mediaEffect(copied, () -> session.sendImageMessageTo(peer, copied.getAbsolutePath(),
                options.outWidth, options.outHeight, copied.length()));
        } else if (kind.equals("video")) {
            RemoteIMVideoAttachment video = prepareAgentVideo(copied, store);
            requireCurrent(copied);
            queued = mediaEffect(copied, () -> session.sendVideoMessageTo(peer, video));
        } else {
            // 普通附件和音频共用既有文件发送，但文档不能伪装成音频 MIME。
            requireCurrent(copied);
            queued = mediaEffect(copied, () -> session.sendFileMessageTo(peer, copied.getAbsolutePath(),
                source.getName(), kind.equals("audio") ? audioMimeType(source.getName())
                    : fileMimeType(source.getName()), copied.length()));
        }
        boolean captionQueued = true;
        if (!caption.isEmpty()) {
            try { requireCurrent(); effect(() -> session.sendTextMessageTo(peer, caption, null)); }
            catch (Exception error) { captionQueued = false; }
        }
        return new JSONObject().put("queued", true).put("peer_id", peer)
            .put("type", kind).put("message_kind", kind.equals("audio") ? "file" : kind)
            .put("message_id", queued.id()).put("caption_queued", captionQueued);
    }

    private <T> T effect(java.util.concurrent.Callable<T> operation) throws Exception {
        MaiChatToolScope scope = invocation.get();
        return scope == null ? operation.call() : scope.effect(operation);
    }

    private RemoteIMMessage mediaEffect(File copy, java.util.concurrent.Callable<RemoteIMMessage> operation)
            throws Exception {
        java.util.concurrent.atomic.AtomicBoolean started = new java.util.concurrent.atomic.AtomicBoolean();
        try {
            return effect(() -> { started.set(true); return operation.call(); });
        } catch (Exception failure) {
            // The UI admission fence prevents an abandoned callback from starting
            // after this return. Retain media if the original sender did start:
            // its write may have completed even when acknowledgement is unknown.
            if (!started.get()) Files.deleteIfExists(copy.toPath());
            throw failure;
        }
    }

    private static RemoteIMVideoAttachment prepareAgentVideo(File file, RemoteIMMediaStore store) throws IOException {
        return store.prepareVideo(file);
    }

    private static String audioMimeType(String name) {
        String lower = name.toLowerCase(Locale.ROOT);
        if (lower.endsWith(".m4a") || lower.endsWith(".aac")) return "audio/mp4";
        if (lower.endsWith(".wav")) return "audio/wav";
        if (lower.endsWith(".ogg")) return "audio/ogg";
        return "audio/mpeg";
    }

    /** 只标注文件类型，不解码文档；未知后缀仍按普通二进制附件发送。 */
    private static String fileMimeType(String name) {
        int dot = name.lastIndexOf('.');
        String extension = dot < 0 ? "" : name.substring(dot + 1).toLowerCase(Locale.ROOT);
        String mime = MimeTypeMap.getSingleton().getMimeTypeFromExtension(extension);
        return mime == null ? "application/octet-stream" : mime;
    }

    private JSONObject hostBroadcastText(JSONObject arguments) throws Exception {
        JSONArray values = arguments.optJSONArray("peer_ids");
        String text = arguments.optString("text").trim();
        if (values == null || values.length() == 0 || values.length() > 200 || text.isEmpty())
            throw new IllegalArgumentException("peer_ids 和 text 不能为空，收件人最多 200 个");

        Set<String> contacts = new HashSet<>();
        for (RemoteIMContact contact : session.chatState().contacts())
            contacts.add(contact.userId());
        Set<String> seen = new HashSet<>();
        List<String> recipients = new ArrayList<>();
        for (int index = 0; index < values.length(); index += 1) {
            String peer = values.optString(index).trim();
            if (peer.isEmpty() || !seen.add(peer)) continue;
            if (!contacts.contains(peer))
                throw new IllegalArgumentException("peer_ids 包含非好友账号：" + peer);
            recipients.add(peer);
        }
        if (recipients.isEmpty()) throw new IllegalArgumentException("peer_ids 不能为空");

        int queued = session.broadcastText(recipients, text, null);
        if (queued != recipients.size())
            throw new IllegalStateException("MaiChat 未能排队全部群发消息");
        return new JSONObject().put("queued", true).put("recipient_count", queued)
            .put("peer_ids", new JSONArray(recipients));
    }

    private JSONObject hostListGroups(JSONObject arguments) throws JSONException {
        String query = arguments.optString("query","").trim().toLowerCase(Locale.ROOT);
        int limit = hostToolLimit(arguments);
        List<RemoteIMGroup> groups = session.groups();
        groups.sort((left,right) -> {
            RemoteIMGroupMessage lm = session.latestGroupMessage(left.groupId());
            RemoteIMGroupMessage rm = session.latestGroupMessage(right.groupId());
            return Long.compare(rm == null ? 0 : rm.createdAtMillis(),
                lm == null ? 0 : lm.createdAtMillis());
        });
        JSONArray values = new JSONArray();
        for (RemoteIMGroup group : groups) {
            if (!query.isEmpty() && !group.name().toLowerCase(Locale.ROOT).contains(query)
                && !group.groupId().toLowerCase(Locale.ROOT).contains(query)) continue;
            values.put(groupJson(group).put("unread_count",session.groupUnreadCount(group.groupId())));
            if (values.length() >= limit) break;
        }
        return new JSONObject().put("groups",values).put("count",values.length());
    }

    private JSONObject hostCreateGroup(JSONObject arguments) throws Exception {
        String name = arguments.optString("name","").trim();
        JSONArray memberValues = arguments.optJSONArray("member_ids");
        if (name.isEmpty() || name.codePointCount(0,name.length()) > 30
            || name.getBytes(java.nio.charset.StandardCharsets.UTF_8).length > 100
            || memberValues == null || memberValues.length() < 1 || memberValues.length() > 19)
            throw new IllegalArgumentException("name 或 member_ids 无效；成员须为 1 至 19 位好友");
        List<String> members = new ArrayList<>();
        for (int index = 0; index < memberValues.length(); index++) {
            Object value = memberValues.opt(index);
            if (!(value instanceof String) || ((String) value).trim().isEmpty())
                throw new IllegalArgumentException("member_ids 必须是非空的好友 IM ID");
            members.add(((String) value).trim());
        }
        if (new HashSet<>(members).size() != members.size())
            throw new IllegalArgumentException("member_ids 不能重复");
        CountDownLatch complete = new CountDownLatch(1);
        AtomicReference<RemoteIMGroup> created = new AtomicReference<>();
        AtomicReference<String> failure = new AtomicReference<>();
        java.util.concurrent.atomic.AtomicBoolean newlyCreated = new java.util.concurrent.atomic.AtomicBoolean();
        new Handler(Looper.getMainLooper()).post(() -> session.createGroup(name,members,
            (group,activated,createdNow,error) -> {
                created.set(group);
                newlyCreated.set(createdNow);
                if (!activated) failure.set(error);
                complete.countDown();
            }));
        awaitGroupOperation(complete,"创建群聊");
        RemoteIMGroup group = created.get();
        if (group == null) throw new IllegalStateException(
            failure.get() == null ? "创建群聊失败" : failure.get());
        JSONObject result = groupJson(group).put("created",newlyCreated.get());
        if (group.pendingActivation()) result.put("notice",
            "群已创建，成员通知未送达。请打开这个群发送文字消息；不要重复创建。");
        return result;
    }

    private JSONObject hostGetGroupMessages(JSONObject arguments) throws Exception {
        String groupId = arguments.optString("group_id","").trim();
        int limit = Math.max(1,Math.min(20,arguments.optInt("limit",20)));
        if (groupId.isEmpty()) throw new IllegalArgumentException("group_id 不能为空");
        CountDownLatch complete = new CountDownLatch(1);
        AtomicReference<String> failure = new AtomicReference<>();
        new Handler(Looper.getMainLooper()).post(() -> session.loadGroupMessages(groupId,true,error -> {
            failure.set(error);
            complete.countDown();
        }));
        awaitGroupOperation(complete,"读取群消息");
        if (failure.get() != null) throw new IllegalStateException(failure.get());
        AtomicReference<JSONObject> result = new AtomicReference<>();
        CountDownLatch serialized = new CountDownLatch(1);
        new Handler(Looper.getMainLooper()).post(() -> {
            try {
                if (session.group(groupId) == null) throw new IllegalArgumentException("找不到此群聊");
                List<RemoteIMGroupMessage> messages = session.groupMessages(groupId);
                JSONArray values = new JSONArray();
                for (int index = Math.max(0,messages.size() - limit); index < messages.size(); index++) {
                    RemoteIMGroupMessage message = messages.get(index);
                    values.put(new JSONObject()
                        .put("id",message.id()).put("remote_id",message.remoteId())
                        .put("group_id",message.groupId()).put("sender_id",message.senderId())
                        .put("direction",message.senderId().equals(session.chatState().ownerUserId())
                            ? "outgoing" : "incoming")
                        .put("text",message.text()).put("created_at_ms",message.createdAtMillis())
                        .put("status",message.status().name().toLowerCase(Locale.ROOT)));
                }
                result.set(new JSONObject().put("group_id",groupId)
                    .put("messages",values).put("count",values.length())
                    .put("has_earlier",session.hasEarlierGroupMessages(groupId)));
            } catch (JSONException | IllegalArgumentException error) {
                failure.set(error.getMessage());
            } finally { serialized.countDown(); }
        });
        awaitGroupOperation(serialized,"读取群消息结果");
        if (failure.get() != null) throw new IllegalStateException(failure.get());
        return result.get();
    }

    private JSONObject hostSendGroupText(JSONObject arguments) throws Exception {
        String groupId = arguments.optString("group_id","").trim();
        String text = arguments.optString("text","").trim();
        if (groupId.isEmpty() || text.isEmpty())
            throw new IllegalArgumentException("group_id 和 text 不能为空");
        CountDownLatch complete = new CountDownLatch(1);
        AtomicReference<RemoteIMGroupMessage> queued = new AtomicReference<>();
        AtomicReference<RemoteIMGroupMessage> delivered = new AtomicReference<>();
        AtomicReference<String> failure = new AtomicReference<>();
        new Handler(Looper.getMainLooper()).post(() -> queued.set(session.sendGroupText(groupId,text,
            (message,error) -> {
                delivered.set(message);
                failure.set(error);
                complete.countDown();
            })));
        if (Looper.myLooper() == Looper.getMainLooper())
            throw new IllegalStateException("发送群消息不能阻塞界面线程");
        if (!complete.await(60,TimeUnit.SECONDS)) {
            RemoteIMGroupMessage pending = queued.get();
            if (pending == null) throw new IllegalStateException("发送群消息状态未知，请先查看群聊");
            return new JSONObject().put("queued",true).put("sent",false)
                .put("status_unknown",true).put("group_id",groupId)
                .put("message_id",pending.id());
        }
        if (failure.get() != null) throw new IllegalStateException(failure.get());
        RemoteIMGroupMessage sent = delivered.get();
        if (sent == null || sent.remoteId().isEmpty())
            throw new IllegalStateException("发送结果没有远端消息 ID，请查看群聊确认状态");
        return new JSONObject().put("queued",true).put("sent",true)
            .put("group_id",groupId).put("message_id",sent.id())
            .put("remote_id",sent.remoteId());
    }

    private static JSONObject groupJson(RemoteIMGroup group) throws JSONException {
        return new JSONObject().put("group_id",group.groupId())
            .put("name",group.name()).put("member_count",group.memberCount())
            .put("pending_activation",group.pendingActivation());
    }

    private static void awaitGroupOperation(CountDownLatch complete, String operation)
            throws InterruptedException {
        if (Looper.myLooper() == Looper.getMainLooper())
            throw new IllegalStateException(operation + "不能阻塞界面线程");
        if (!complete.await(60,TimeUnit.SECONDS))
            throw new IllegalStateException(operation + "状态未知，请先查询群聊列表后再操作");
    }

    private JSONObject hostMessageJson(RemoteIMMessage message, String peer) throws JSONException {
        return hostMessageJson(message, peer, false);
    }

    private JSONObject hostMessageJson(RemoteIMMessage message, String peer,
                                       boolean includeImagePath) throws JSONException {
        return hostMessageJson(message, peer, includeImagePath,
            includeImagePath ? AIAssistantController.initializedAccountToolOwner() : null);
    }

    private JSONObject hostMessageJson(RemoteIMMessage message, String peer,
            boolean includeImagePath, AIAssistantController controller) throws JSONException {
        JSONObject result = new JSONObject()
            .put("id", message.id())
            .put("peer_id", peer)
            .put("direction", message.direction() == RemoteIMMessage.Direction.OUTGOING
                ? "outgoing" : "incoming")
            .put("sender_id", message.fromUserId())
            .put("text", message.text())
            .put("kind", MessageQuote.kind(message))
            .put("created_at_ms", message.createdAtMillis());
        if (includeImagePath) {
            String path = imageWorkspaceReference(message, controller);
            if (path != null) {
                result.put("workspace_path", path);
                int dot = path.lastIndexOf('.');
                String extension = dot < 0 ? "" : path.substring(dot + 1).toLowerCase(Locale.ROOT);
                String mime = MimeTypeMap.getSingleton().getMimeTypeFromExtension(extension);
                result.put("mime_type", mime == null ? "application/octet-stream" : mime);
            }
        }
        return result;
    }

    private String imageWorkspaceReference(RemoteIMMessage message, AIAssistantController controller) {
        if (message.imageAttachment() == null || controller == null) return null;
        File source = controller.workspaceFile(message.imageAttachment().localPath());
        if (source == null || !source.isFile() || source.length() < 1
                || source.length() > 20L * 1024 * 1024) return null;
        String lower = source.getName().toLowerCase(Locale.ROOT);
        int dot = lower.lastIndexOf('.');
        if (dot < 0) return source.getAbsolutePath();
        String suffix = lower.substring(dot + 1);
        if (!suffix.equals("jpg") && !suffix.equals("jpeg") && !suffix.equals("png")
                && !suffix.equals("webp") && !suffix.equals("gif")
                && !suffix.equals("heic") && !suffix.equals("heif"))
            return source.getAbsolutePath();
        String name = "im-image-" + message.id().toLowerCase(Locale.ROOT) + "." + suffix;
        File target = controller.workspaceFile(name);
        if (target == null) return source.getAbsolutePath();
        if (target.isFile() && target.length() > 0) return name;
        try {
            Files.createLink(target.toPath(), source.toPath());
            return name;
        } catch (IOException | UnsupportedOperationException | SecurityException ignored) {
            return source.getAbsolutePath();
        }
    }

    private static int hostToolLimit(JSONObject arguments) {
        return Math.max(1, Math.min(200, arguments.optInt("limit", 50)));
    }
}

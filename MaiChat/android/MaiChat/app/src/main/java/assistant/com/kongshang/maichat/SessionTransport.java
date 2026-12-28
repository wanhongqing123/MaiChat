package com.kongshang.maichat;

import java.nio.charset.StandardCharsets;
import java.security.MessageDigest;
import java.util.function.BiConsumer;
import org.json.JSONArray;
import org.json.JSONObject;

// One authenticated Session connection per account. Creation, connector commands
// and desktop signalling share that connection and never use a chat fallback.
public interface SessionTransport extends AutoCloseable {
    interface DesktopReceiver {
        void receive(String from, JSONObject signal);
        void disconnected();
    }

    void start();
    void close();
    String localSlot();
    String localLoginSessionId();
    void watch(JSONObject room, boolean visible);
    void schedulePublish(String sessionId);
    void requestPresenceRefresh();
    void readRemoteHistory(JSONObject remote, String before, int limit,
                           BiConsumer<JSONObject, String> completion);
    String sendToRemote(JSONObject remote, String kind, JSONObject payload,
                        BiConsumer<String, String> completion) throws Exception;
    void sendLifecycle(JSONObject device, JSONObject action,
                       BiConsumer<JSONObject, String> completion);
    void publishAttachedMessage(String sessionId, JSONObject message,
                                JSONArray permissions, JSONArray questions, JSONArray questionMessages,
                                boolean busy, String turnId);
    String desktopDevice();
    String desktopLogin();
    // Workspace titles are metadata, independent of creator room updates.
    default Runnable subscribeStudioDirectory(BiConsumer<String,JSONObject> listener) { return () -> {}; }
    void attachDesktop(DesktopReceiver listener);
    void detachDesktop(DesktopReceiver listener);
    void sendDesktop(DesktopReceiver source, String login, String peer, JSONObject signal);

    // 所属设备回传与本机队列消费同一明确收据；保留原 id，但不能把它冒充 user_message_id。
    static JSONObject commandReceipt(JSONObject action, JSONObject accepted) throws Exception {
        String name = action.optString("action");
        return AIAssistantSubmission.receipt(accepted, name,
            action.optString(name.equals("answer") ? "id" : "turnId"));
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

    static String hex(byte[] bytes) {
        StringBuilder result = new StringBuilder(bytes.length * 2);
        for (byte value : bytes) result.append(String.format("%02x", value & 0xff));
        return result.toString();
    }
}

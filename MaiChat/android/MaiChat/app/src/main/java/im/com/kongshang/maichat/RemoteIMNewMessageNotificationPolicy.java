// 文件作用：Android IM 身份、消息同步与本地历史；RemoteIMNewMessageNotificationPolicy 负责输入筛选、权限判断或展示规则，本文件给出其实现。
// 主要入口：preview、aggregatedPreview、caption。
package com.kongshang.maichat;

public final class RemoteIMNewMessageNotificationPolicy {
    // Unformatted words and spaces cannot contain Markdown delimiters.
    private static final java.util.regex.Pattern WORDS = java.util.regex.Pattern.compile("[\\p{L}\\p{N}\\s]+");

    private RemoteIMNewMessageNotificationPolicy() {
    }

    public static boolean shouldNotify(
        boolean wasInserted,
        boolean activityInForeground
    ) {
        return shouldNotify(wasInserted, activityInForeground, false);
    }

    // DND changes presentation only. Reception, persistence and unread counts
    // stay with the session controller, including while notifications are muted.
    public static boolean shouldNotify(
        boolean wasInserted,
        boolean activityInForeground,
        boolean doNotDisturb
    ) {
        return wasInserted && !activityInForeground && !doNotDisturb;
    }

    public static boolean shouldNotify(
        boolean wasInserted,
        boolean activityInForeground,
        boolean queuedDoNotDisturb,
        long queuedEpoch,
        boolean currentDoNotDisturb,
        long currentEpoch
    ) {
        // Muted arrivals and callbacks invalidated by any mode change are never
        // replayed. Only a new arrival after unmuting may alert again.
        return shouldNotify(wasInserted, activityInForeground, currentDoNotDisturb)
            && !queuedDoNotDisturb && queuedEpoch == currentEpoch;
    }

    // Call from a worker. Markdown projection uses the same native parser as the conversation.
    public static String preview(RemoteIMMessage message) {
        return preview(message, 80);
    }

    public static String aggregatedPreview(RemoteIMMessage message, int pendingCount) {
        return aggregate(preview(message), pendingCount);
    }

    static String aggregate(String latest, int pendingCount) {
        return pendingCount <= 1 ? latest : pendingCount + " 条新消息：" + latest;
    }

    static String preview(RemoteIMMessage message, int limit) {
        if (message == null) return "新消息";
        String text = message.text();
        String value;
        if (message.imageAttachment() != null) {
            value = caption(text, "[图片消息]", "图片消息");
        } else if (message.fileAttachment() != null) {
            value = caption(text, "[文件消息]", "文件消息");
        } else if (message.videoAttachment() != null) {
            value = caption(text, "[视频消息", "视频消息");
        } else if (message.voiceAttachment() != null) {
            value = "语音消息（" + message.voiceAttachment().durationSeconds() + " 秒）";
        } else {
            value = caption(text, null, "新消息");
        }
        // Apply the lock-screen limit only after projection, without splitting a surrogate pair.
        int end = Math.max(1, limit);
        if (value.length() <= end) return value;
        if (Character.isHighSurrogate(value.charAt(end - 1))) --end;
        return value.substring(0, end) + "…";
    }

    private static String caption(String source, String marker, String placeholder) {
        // Generated attachment labels may contain private paths. Do not feed them to Markdown.
        String trimmed = source.trim();
        if (trimmed.isEmpty() || (marker != null && trimmed.startsWith(marker))) return placeholder;
        try {
            String plain = WORDS.matcher(source).matches() ? source : MaiNativeMarkdown.plainText(source);
            String compact = plain.trim().replaceAll("\\s+", " ");
            return compact.isEmpty() || (marker != null && compact.startsWith(marker)) ? placeholder : compact;
        } catch (RuntimeException | LinkageError | StackOverflowError error) {
            // Parser budgets and malformed input must not expose a raw URL or attachment path.
            return placeholder;
        }
    }
}

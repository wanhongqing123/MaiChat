// 文件作用：只读取共享 Core 已归并的规范工具卡，提供普通 IM 的工具名标题和完整详情；不处理 wire 事件。
package com.kongshang.maichat;

import org.json.JSONArray;
import org.json.JSONObject;

final class RemoteIMToolCard {
    final String json, identity, taskId, phase, tool, title, input, workingDirectory, output, error, note, metadata;
    final String key, scopeKey, peerId;

    private RemoteIMToolCard(String json, JSONObject card) {
        this.json = json;
        key = string(card, "cardKey"); scopeKey = string(card, "scopeKey"); peerId = string(card, "peerId");
        JSONArray fields = new JSONArray();
        boolean complete = true;
        for (String field : new String[] {"scopeKey", "peerId", "sourceSessionId", "threadId", "turnId"}) {
            String value = string(card, field);
            complete &= !value.trim().isEmpty(); fields.put(value);
        }
        identity = complete ? fields.toString() : "";
        taskId = string(card, "taskId");
        JSONObject item = card.optJSONObject("item");
        phase = ConversationToolStatus.phase(string(card, "phase"), item);
        String type = string(card, "toolType");
        String explicitTool = string(item, "tool").replaceAll("\\s+", " ").trim();
        tool = type.equals("commandExecution") ? "Shell" : type.equals("fileChange") ? "文件修改"
            : type.equals("webSearch") ? "网页搜索" : type.equals("imageGeneration") ? "图片生成"
            : type.equals("collabAgentToolCall") ? "协作任务" : type.equals("imageView") ? "查看图片"
            : type.equals("sleep") ? "等待" : !explicitTool.isEmpty() ? explicitTool : "工具调用";
        // Commands and raw summaries belong to details; a title identifies the
        // tool without repeating or changing its canonical input and output.
        title = ConversationToolStatus.label(phase) + " " + tool;
        input = input(item);
        // Keep the raw directory separate from arguments; copying a command
        // must not append directory metadata to the original command text.
        workingDirectory = string(item, "cwd");
        String result = string(card, "output");
        if (result.isEmpty() && item != null) for (String field : new String[] {"aggregatedOutput", "result", "contentItems", "results"}) {
            if (item.has(field) && !item.isNull(field)) { result = display(item.opt(field)); break; }
        }
        output = result; error = item == null ? "" : display(item.opt("error"));
        note = card.optBoolean("incomplete") || card.optBoolean("truncated") || card.optBoolean("outputTruncated")
            ? "部分详情不可用或输出已截断。" : "";
        metadata = ConversationToolStatus.metadata(item);
    }

    static RemoteIMToolCard read(RemoteIMMessage message, String scope, String owner, String peer) {
        if (message == null || scope == null || scope.isEmpty() || owner == null || owner.isEmpty()
            || peer == null || peer.isEmpty() || !scope.equals(message.toolCardScope())
            || message.toolCardJson().isEmpty() || message.origin() != RemoteIMOrigin.MACHINE) return null;
        boolean owned = message.direction() == RemoteIMMessage.Direction.INCOMING
            ? peer.equals(message.fromUserId()) && owner.equals(message.toUserId())
            : owner.equals(message.fromUserId()) && peer.equals(message.toUserId());
        if (!owned) return null;
        try {
            JSONObject card = new JSONObject(message.toolCardJson());
            if (!string(card, "schema").equals("multi-ai-code-tool-card")
                || !(card.opt("version") instanceof Number) || card.optDouble("version") != 1
                || !message.id().equals(string(card, "cardKey"))
                || !scope.equals(string(card, "scopeKey")) || !peer.equals(string(card, "peerId"))
                || string(card, "toolType").isEmpty() || card.optJSONObject("item") == null) return null;
            return new RemoteIMToolCard(message.toolCardJson(), card);
        } catch (Exception invalid) { return null; }
    }

    boolean groups(RemoteIMMessage message) {
        return !identity.isEmpty() && message.imageAttachment() == null && message.videoAttachment() == null
            && message.voiceAttachment() == null && message.fileAttachment() == null && message.quote() == null
            && message.approvalRequest() == null && message.approvalDecision() == null;
    }
    private static String string(JSONObject object, String field) {
        return object != null && object.opt(field) instanceof String ? (String) object.opt(field) : "";
    }
    private static String display(Object value) {
        if (value == null || value == JSONObject.NULL) return "";
        try {
            if (value instanceof JSONObject) return ((JSONObject) value).toString(2);
            if (value instanceof JSONArray) return ((JSONArray) value).toString(2);
        } catch (Exception ignored) { }
        return value.toString();
    }
    private static String input(JSONObject item) {
        if (item == null) return "";
        if (item.opt("command") instanceof String) return string(item, "command");
        for (String field : new String[] {"arguments", "changes", "query", "prompt", "revisedPrompt", "path"})
            if (item.has(field)) return display(item.opt(field));
        return "";
    }
}

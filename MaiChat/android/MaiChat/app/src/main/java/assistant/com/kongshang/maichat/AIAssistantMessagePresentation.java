// Creator source adapter: ordered immutable data, never Views.
// Existing question/tool/artifact reducers are reused once; source JSON is not modified.
package com.kongshang.maichat;

import java.util.ArrayList;
import java.io.File;
import java.util.Map;
import java.util.LinkedHashMap;
import java.util.Locale;
import java.util.Arrays;
import java.util.Collections;
import java.util.EnumMap;
import java.util.List;
import java.util.Set;
import org.json.JSONArray;
import org.json.JSONObject;

final class AIAssistantMessagePresentation {
    // The existing bounded tool JSON cache moved here; legacy Panel helpers
    // delegate to these same reducers. No second parser/cache is introduced.
    private static final AIAssistantToolJsonCache toolJson = new AIAssistantToolJsonCache(256 * 1024, JSONObject::new);
    interface MediaLookup {
        MessagePresentation.Media remote(MessagePresentation.Source source, String key, JSONObject part);
        boolean videoCircle(JSONObject sourcePart);
        boolean cloudSave();
    }

    static MessagePresentation.Scope scope(AIAssistantController.State state) {
        JSONObject remote = state.remoteSession;
        return new MessagePresentation.Scope(state.data.optString("remoteImageAccountId"),
            state.data.optLong("remoteImageAccountGeneration"), remote == null ? MessagePresentation.Channel.LOCAL_AGENT
                : MessagePresentation.Channel.REMOTE_AGENT, state.selected,
            remote == null ? "" : remote.optString("device_slot"), remote == null ? "" : remote.optString("login_session_id"));
    }

    static MessagePresentation project(AIAssistantController.State state, JSONObject message,
            Set<String> expanded, MediaLookup lookup) {
        MessagePresentation.Scope visibleScope = scope(state);
        String realSession = message.optString("sessionId", state.selected);
        if (realSession.isEmpty()) realSession = state.selected;
        MessagePresentation.Scope sourceScope = realSession.equals(state.selected) ? visibleScope
            : new MessagePresentation.Scope(visibleScope.accountId, visibleScope.accountGeneration, visibleScope.channel,
                realSession, visibleScope.deviceSlot, visibleScope.ownerLoginId);
        MessagePresentation.Source source = source(sourceScope, message, null);
        List<MessagePresentation.Block> blocks = new ArrayList<>();
        JSONArray input = AIAssistantQuestionConversation.parts(message.optJSONArray("parts"), message.optJSONArray("questionAnswerEchoes"));
        List<JSONObject> parts = new ArrayList<>();
        JSONObject details = state.data.optJSONObject("toolDetails");
        for (int index = 0; index < input.length(); index++) {
            JSONObject part = input.optJSONObject(index); if (part == null) continue;
            JSONObject cached = details == null ? null : details.optJSONObject(AIAssistantToolDetails.key(message.optString("id"), part.optString("id")));
            parts.add(AIAssistantToolDetails.visiblePart(part, cached));
        }
        List<MessagePresentation.Tool> run = new ArrayList<>();
        List<MessagePresentation.Block> runAdjuncts = new ArrayList<>();
        JSONArray runParts = new JSONArray();
        for (JSONObject part : parts) {
            String kind = part.optString("kind");
            if (kind.equals("reasoning")) continue; // private continuation is never UI/copy/model duplication
            JSONObject deliveredMedia = kind.equals("tool") ? mediaFromToolOutput(part) : null;
            JSONObject deliveredFile = kind.equals("tool") ? fileFromToolOutput(part) : null;
            if (kind.equals("tool") && deliveredMedia == null && deliveredFile == null) {
                run.add(tool(state, message, part, sourceScope, expanded)); runParts.put(part);
                // PDF/diagnostic outputs retain their originating call and original place.
                String pdf = pdfPathFromToolOutput(part), diagnostic = diagnosticPathFromToolOutput(part);
                if (pdf != null || diagnostic != null) {
                    if (pdf != null) runAdjuncts.add(local(state, source(sourceScope, message, part), part.optString("id") + ":pdf",
                        pdf, "PDF  " + basename(pdf), "application/pdf", MessagePresentation.MediaKind.PDF, "",
                        Collections.singletonList(MessagePresentation.MediaAction.OPEN)));
                    if (diagnostic != null) {
                        AIAssistantController.DisplayFile file = state.displayFiles.get(diagnostic);
                        if (file != null && file.regular && file.bytes > 0 && file.bytes <= 20L * 1024 * 1024)
                            runAdjuncts.add(local(state, source(sourceScope, message, part), part.optString("id") + ":diagnostic",
                                diagnostic, "排障日志  " + basename(diagnostic), "text/plain", MessagePresentation.MediaKind.FILE, "",
                                Collections.singletonList(MessagePresentation.MediaAction.SHARE_DIAGNOSTIC)));
                    }
                }
                continue;
            }
            flushRun(blocks, run, runParts, source, expanded); blocks.addAll(runAdjuncts); runAdjuncts.clear(); runParts = new JSONArray();
            MessagePresentation.Source partSource = source(sourceScope, message, part);
            String key = part.optString("id"), text = part.optString("text");
            if (kind.equals("text") || kind.equals("question_answer")) {
                blocks.add(new MessagePresentation.Text(key, partSource, part.optLong("uiRevision"), text,
                    false, message.optBoolean("active"), kind.equals("question_answer")));
            } else if (kind.equals("quote")) {
                String targetId = part.optString("messageId");
                MessagePresentation.Source target = targetId.isEmpty() ? null : new MessagePresentation.Source(sourceScope,
                    targetId, "", "", "", "", "", "", "", "");
                blocks.add(new MessagePresentation.Quote(key, partSource, 0, "", part.optString("preview", "已引用消息"), target));
            } else if (deliveredMedia != null || deliveredFile != null) {
                JSONObject artifact = deliveredMedia != null ? deliveredMedia : deliveredFile;
                String type = artifact.optString("type");
                MessagePresentation.MediaKind mediaKind = deliveredFile != null ? MessagePresentation.MediaKind.ARTIFACT : mediaKind(type);
                List<MessagePresentation.MediaAction> actions = new ArrayList<>();
                actions.add(mediaKind == MessagePresentation.MediaKind.AUDIO ? MessagePresentation.MediaAction.PLAY : MessagePresentation.MediaAction.OPEN);
                if (type.equals("image") || type.equals("video")) actions.add(MessagePresentation.MediaAction.SAVE);
                actions.add(MessagePresentation.MediaAction.SHARE);
                if (type.equals("video") && lookup.videoCircle(part)) actions.add(MessagePresentation.MediaAction.PUBLISH_VIDEO_CIRCLE);
                if (type.equals("video") && lookup.cloudSave()) actions.add(MessagePresentation.MediaAction.SAVE_CLOUD);
                blocks.add(local(state, partSource, key + ":artifact", artifact.optString("path"),
                    artifact.optString("name", basename(artifact.optString("path"))), artifact.optString("mime_type"), mediaKind, "", actions));
                if (deliveredFile != null) {
                    int last = blocks.size() - 1;
                    blocks.set(last, ((MessagePresentation.Media) blocks.get(last)).withExpectedBytes(artifact.optLong("bytes")));
                }
                if (!artifact.optString("caption").isEmpty()) blocks.add(new MessagePresentation.Text(key + ":caption", partSource,
                    0, artifact.optString("caption"), true, false));
            } else if (kind.equals("image") && (part.has("remoteImage") || state.remoteSession != null && part.optString("attachment_id").isEmpty())) {
                blocks.add(lookup.remote(partSource, key, part));
            } else if (!part.optString("attachment_id").isEmpty()) {
                blocks.add(new MessagePresentation.Media(key, partSource, part.toString().hashCode(), mediaKind(kind),
                    MessagePresentation.MediaState.UNAVAILABLE, part.optString("attachment_id"), "", part.optString("name", "附件"),
                    part.optString("mimeType", part.optString("mime_type")), null, 0, 0, 0, 0, "会话附件尚未下载",
                    Collections.singletonList(MessagePresentation.MediaAction.DOWNLOAD)));
            } else if (kind.equals("image") || kind.equals("video") || kind.equals("audio") || kind.equals("file")) {
                blocks.add(local(state, partSource, key, part.optString("path"), part.optString("name", basename(part.optString("path"))),
                    part.optString("mimeType", part.optString("mime_type")), mediaKind(kind), "",
                    Collections.singletonList(kind.equals("audio") ? MessagePresentation.MediaAction.PLAY : MessagePresentation.MediaAction.PREVIEW)));
            } else {
                blocks.add(new MessagePresentation.Text(key, partSource, 0, "暂不支持的消息类型：" + kind, false, false));
            }
        }
        flushRun(blocks, run, runParts, source, expanded);
        blocks.addAll(runAdjuncts);
        JSONArray inline = message.optJSONArray("inline_media");
        if (inline != null) for (int index = 0; index < inline.length(); index++) {
            JSONObject item = inline.optJSONObject(index); if (item == null || item.optString("path").isEmpty()) continue;
            String kind = item.optString("kind");
            blocks.add(local(state, source, "inline:" + message.optString("id") + ":" + index, item.optString("path"),
                basename(item.optString("path")), item.optString("mimeType"), mediaKind(kind), "",
                Collections.singletonList(kind.equals("audio") ? MessagePresentation.MediaAction.PLAY : MessagePresentation.MediaAction.PREVIEW)));
        }
        EnumMap<MessagePresentation.Action, Boolean> actions = new EnumMap<>(MessagePresentation.Action.class);
        actions.put(MessagePresentation.Action.QUOTE, !message.optBoolean("questionProjection") && !message.optBoolean("outgoingPreview") && sourceScope.equals(visibleScope));
        actions.put(MessagePresentation.Action.COPY_BODY, true); actions.put(MessagePresentation.Action.COPY_INFO, true);
        List<MessagePresentation.ForwardPart> forward = new ArrayList<>();
        boolean forwardReady = true;
        for (MessagePresentation.Block block : blocks) {
            if (block instanceof MessagePresentation.Text) forward.add(new MessagePresentation.ForwardPart(((MessagePresentation.Text) block).raw, null));
            else if (block instanceof MessagePresentation.Media) {
                MessagePresentation.Media media = (MessagePresentation.Media) block;
                forwardReady &= media.state == MessagePresentation.MediaState.READY && media.local != null;
                forward.add(new MessagePresentation.ForwardPart("", media));
            } else if (block instanceof MessagePresentation.ToolRun) {
                for (MessagePresentation.Tool call : ((MessagePresentation.ToolRun) block).calls) {
                    forwardReady &= !call.fields.isEmpty();
                    for (MessagePresentation.ToolField field : call.fields) if (field.readable)
                        forwardReady &= field.available && !field.hasMore && !field.prefixOmitted && field.error.isEmpty();
                    forward.add(new MessagePresentation.ForwardPart(call.title + "\n" + call.detailText, null));
                }
            }
        }
        actions.put(MessagePresentation.Action.FORWARD, forwardReady && !forward.isEmpty());
        String body = AIAssistantQuestionConversation.copyText(message);
        String info = "会话：" + sourceScope.conversationId + "\n消息：" + source.messageId + "\n角色：" + message.optString("role")
            + "\n时间：" + message.optLong("created") + "\n内容：\n" + body;
        return new MessagePresentation(visibleScope, source, message.optString("displayId", message.optString("id")), message.optLong("created"),
            message.optString("role").equals("user") ? MessagePresentation.Direction.OUTGOING : MessagePresentation.Direction.INCOMING,
            MessagePresentation.Delivery.NONE, blocks, actions, body, info, new MessagePresentation.Forward(forward),
            !message.optBoolean("fragmentContinues"));
    }

    static MessagePresentation.Source source(MessagePresentation.Scope scope, JSONObject message, JSONObject part) {
        JSONObject original = part;
        JSONArray parts = message.optJSONArray("parts");
        if (part != null && parts != null)
            for (int i = 0; i < parts.length(); i++) {
                JSONObject candidate = parts.optJSONObject(i);
                if (candidate != null && (part.optString("id").equals(candidate.optString("id"))
                    || part.optString("kind").equals("question_answer") && part.optString("id").equals(candidate.optString("id") + ":answer"))) {
                    original = candidate; break;
                }
            }
        String messageId = message.optString("id");
        if (message.optBoolean("questionProjection") && messageId.startsWith("pending-question:")) {
            // QuestionConversation's visible placeholder has no native owner
            // message yet. Preserve its real part ID instead of sending the
            // generated display ID as a made-up native message identity.
            messageId = "";
            if (original == null && parts != null) original = parts.optJSONObject(0);
        }
        return new MessagePresentation.Source(scope, messageId, "", "", "", original == null ? "" : original.optString("id"),
            original == null ? "" : original.optString("callId"), message.optString("turnId"),
            original == null ? "" : original.optString("taskId"), original == null ? "" : original.optString("requestId"));
    }
    private static MessagePresentation.Tool tool(AIAssistantController.State state, JSONObject message, JSONObject part,
            MessagePresentation.Scope scope, Set<String> expanded) {
        JSONObject all = state.data.optJSONObject("toolDetails");
        JSONObject cached = all == null ? null : all.optJSONObject(AIAssistantToolDetails.key(message.optString("id"), part.optString("id")));
        List<MessagePresentation.ToolField> fields = new ArrayList<>();
        MessagePresentation.Source source = source(scope, message, part);
        boolean inline = AIAssistantToolDetails.hasInlineDetails(part);
        boolean read = part.optBoolean("detailsAvailable") && !inline;
        Map<String, String> projected = AIAssistantToolDetails.displayFields(part, cached);
        StringBuilder displayed = new StringBuilder();
        for (Map.Entry<String, String> entry : projected.entrySet()) {
            String field = entry.getKey();
            JSONObject page = cached == null ? null : cached.optJSONObject(field);
            fields.add(new MessagePresentation.ToolField(source, part.optString("tool", "tool"), field,
                page == null ? part.optString("detailRevision") : page.optString("detailRevision", part.optString("detailRevision")),
                entry.getValue(), page == null ? 0 : page.optLong("offset"),
                page == null ? 0 : page.optLong("nextOffset"), page != null && page.optBoolean("hasMore"),
                page != null && page.optBoolean("loading"), page == null ? "" : page.optString("error"),
                page != null && page.optBoolean("prefixOmitted")).availability(inline || field.equals("workingDirectory") || page != null && page.has("text"),
                    !field.equals("workingDirectory"), field.equals("input") || field.equals("output")));
            if (displayed.length() > 0) displayed.append("\n\n");
            displayed.append(field.equals("workingDirectory") ? "工作目录" : AIAssistantToolDetails.fieldTitle(field)).append('\n').append(entry.getValue());
        }
        String phase = part.optString("state"), status = status(phase), stage = seedanceToolStage(part);
        String title = stage == null ? status + " " + part.optString("tool") : stage;
        String note = inline ? "" : part.optString("error");
        if (!inline && !read) { fields.clear(); displayed.setLength(0); note = "所属设备未提供工具详情"; }
        return new MessagePresentation.Tool(part.optString("id"), source, 0, title, phase, status, "", note, fields,
            displayed.toString(), expanded.contains(part.optString("id")), read);
    }
    private static void flushRun(List<MessagePresentation.Block> blocks, List<MessagePresentation.Tool> run, JSONArray parts,
            MessagePresentation.Source source, Set<String> expanded) {
        if (run.isEmpty()) return;
        String key = "tools:" + source.messageId + ":" + run.get(0).source.partId;
        List<MessagePresentation.Source> members = new ArrayList<>(); for (MessagePresentation.Tool tool : run) members.add(tool.source);
        blocks.add(new MessagePresentation.ToolRun(key, source, 0, toolGroupTitle(parts), "", run, members, expanded.contains(key)));
        run.clear();
    }
    private static MessagePresentation.Media local(AIAssistantController.State state, MessagePresentation.Source source, String key,
            String path, String name, String mime, MessagePresentation.MediaKind kind, String note, List<MessagePresentation.MediaAction> actions) {
        AIAssistantController.DisplayFile file = state.displayFiles.get(path);
        MessagePresentation.LocalDisplay local = file == null ? null : new MessagePresentation.LocalDisplay(file.path, file.regular, file.bytes);
        return new MessagePresentation.Media(key, source, 0, kind, file != null && file.regular ? MessagePresentation.MediaState.READY
            : MessagePresentation.MediaState.UNAVAILABLE, "", path, name, mime, local, 0, 0, 0, 0,
            file == null || !file.regular ? "文件已移动或不可用" : note, actions);
    }
    private static MessagePresentation.MediaKind mediaKind(String value) {
        return value.equals("image") ? MessagePresentation.MediaKind.IMAGE : value.equals("video") ? MessagePresentation.MediaKind.VIDEO
            : value.equals("audio") ? MessagePresentation.MediaKind.AUDIO : MessagePresentation.MediaKind.FILE;
    }
    private static String status(String state) {
        return state.equals("completed") ? "已完成" : state.equals("canceled") ? "已取消" : state.equals("error") ? "失败"
            : state.equals("pending") ? "等待授权" : "正在运行";
    }
    private static String basename(String path) { int slash = Math.max(path.lastIndexOf('/'), path.lastIndexOf('\\')); return path.substring(slash + 1); }
    // Keep empty streaming placeholders in the model for timing and merge,
    // but do not give them a padded row or a timestamp in the transcript.
    static boolean emptyAssistant(JSONObject message) {
        if (!"assistant".equals(message.optString("role"))) return false;
        JSONArray inline = message.optJSONArray("inline_media");
        if (inline != null && inline.length() > 0) return false;
        JSONArray parts = AIAssistantQuestionConversation.parts(message.optJSONArray("parts"),
            message.optJSONArray("questionAnswerEchoes"));
        for (int i = 0; i < parts.length(); i++) {
            JSONObject part = parts.optJSONObject(i);
            if (part == null || "reasoning".equals(part.optString("kind"))) continue;
            if (!"text".equals(part.optString("kind")) || !part.optString("text").trim().isEmpty()) return false;
        }
        return true;
    }

    static boolean hasTurnPrompt(java.util.List<JSONObject> rows, String turn) {
        boolean matching = turn.isEmpty();
        for (int i = rows.size()-1; i >= 0; --i) {
            JSONObject row = rows.get(i);
            // A queued follow-up does not prove the next turn has begun.
            if (row.optBoolean("outgoingPreview")) continue;
            String owner = row.optString("turnId");
            if ("user".equals(row.optString("role"))) {
                // Old user records are untagged; their assistant carries the turn.
                return owner.isEmpty() ? matching || i == rows.size()-1 : turn.isEmpty() || owner.equals(turn);
            }
            if (!turn.isEmpty() && (turn.equals(owner) || turn.equals(row.optString("id")))) {
                matching = true;
                // A restored window can start inside a running response. A
                // visible body is sufficient there; an empty placeholder isn't.
                JSONArray parts = row.optJSONArray("parts");
                if (parts != null) for (int n = 0; n < parts.length(); ++n) {
                    JSONObject part = parts.optJSONObject(n);
                    if (part != null && !part.optString("text").isEmpty()) return true;
                }
            }
        }
        return false;
    }
    static MessageActivityPresentation activity(AIAssistantController.State state, AIAssistantController.ModelRetry retry) {
        if (state == null || !state.ready || state.selected.isEmpty() || !state.busy()) return null;
        String turn = state.runtime(state.selected).optString("turnId");
        org.json.JSONArray permissions = state.data.optJSONArray("permissions");
        org.json.JSONArray questions = state.data.optJSONArray("questions");
        if (retry == null && ((permissions != null && permissions.length() > 0)
                || (questions != null && questions.length() > 0))) return null;
        // A phase starts with the active assistant segment, while total time
        // starts with its prompt. Never borrow timestamps from a completed turn.
        long phase = 0, task = 0;
        org.json.JSONArray roots = state.data.optJSONArray("messages");
        if (roots != null) for (int i = roots.length() - 1; i >= 0; --i) {
            JSONObject row = roots.optJSONObject(i);
            if (row == null || row.optBoolean("outgoingPreview")) continue;
            long created = row.optLong("created");
            if (created <= 0) continue;
            String owner = row.optString("turnId");
            if ("user".equals(row.optString("role"))) {
                if (phase > 0 && created <= phase && (owner.isEmpty() || owner.equals(turn))) {
                    task = created;
                    break;
                }
            } else if ("assistant".equals(row.optString("role")) && row.optBoolean("active")
                    && (turn.isEmpty() || turn.equals(owner) || turn.equals(row.optString("id")))) {
                if (phase == 0) phase = created;
                task = task == 0 ? phase : Math.min(task, created);
            }
        }
        MessageActivityPresentation.Kind kind = retry == null ? MessageActivityPresentation.Kind.WORKING : retry.waitingForConnection ? MessageActivityPresentation.Kind.WAITING_FOR_CONNECTION : MessageActivityPresentation.Kind.RETRYING;
        return new MessageActivityPresentation(AIAssistantMessagePresentation.scope(state), turn.isEmpty() ? state.selected : turn,
            turn, state.data.optLong("remoteSelectionGeneration"), kind, retry == null ? "正在执行" : retry.text(), phase, task);
    }
    static Map<String, JSONArray> adjacentToolRuns(JSONArray parts) {
        Map<String, JSONArray> result = new LinkedHashMap<>();
        JSONArray run = null;
        if (parts == null) return result;
        for (int index = 0; index < parts.length(); index++) {
            JSONObject part = parts.optJSONObject(index);
            if (part == null || !part.optString("kind").equals("tool") ||
                mediaFromToolOutput(part) != null || fileFromToolOutput(part) != null) {
                run = null;
                continue;
            }
            if (run == null) {
                run = new JSONArray();
                result.put(part.optString("id"), run);
            }
            run.put(part);
        }
        return result;
    }

    static String toolGroupTitle(JSONArray parts) {
        if (parts == null) return "";
        int count = 0;
        boolean running = false, pending = false, failed = false;
        boolean canceled = false, allCanceled = true;
        Map<String, Integer> names = new LinkedHashMap<>();
        for (int i = 0; i < parts.length(); i++) {
            JSONObject part = parts.optJSONObject(i);
            if (part == null || !part.optString("kind").equals("tool") ||
                mediaFromToolOutput(part) != null || fileFromToolOutput(part) != null) continue;
            count++;
            String name = part.optString("tool", "工具");
            names.put(name, names.getOrDefault(name, 0) + 1);
            String state = part.optString("state");
            running |= state.equals("running");
            pending |= state.equals("pending");
            failed |= state.equals("error");
            canceled |= state.equals("canceled");
            allCanceled &= state.equals("canceled");
        }
        if (count == 0) return "";
        String status = running ? "运行中" : pending ? "等待授权" : failed ? "有失败"
            : allCanceled ? "已取消" : canceled ? "部分取消" : "已完成";
        StringBuilder title = new StringBuilder("工具调用 ").append(count).append(" 次，").append(status);
        for (Map.Entry<String, Integer> name : names.entrySet())
            title.append(" · ").append(name.getKey()).append(" ×").append(name.getValue());
        return title.toString();
    }
    private static String seedanceToolStage(JSONObject part) {
        if (!part.optString("tool").equals("seedance_video")) return null;
        JSONObject input;
        JSONObject output;
        try { input = toolJson.read(part.optString("input", "{}")); }
        catch (Exception ignored) { input = new JSONObject(); }
        try { output = toolJson.read(part.optString("output", "{}")); }
        catch (Exception ignored) { output = new JSONObject(); }
        if (part.optString("state").equals("error")) return "人物替换 · 当前阶段失败";
        String action = input.optString("action");
        if (action.equals("prepare")) {
            if (part.optString("state").equals("running"))
                return "人物替换 · 正在准备素材";
            if (output.optString("status").equals("processing"))
                return "人物替换 · 素材处理中";
            if (output.optString("status").equals("ready"))
                return "人物替换 · 素材已 Active";
        }
        if (action.equals("delegate") || action.equals("revise")) {
            if (part.optString("state").equals("pending"))
                return "人物替换 · 等待付费确认";
            String status = output.optString("status");
            if (status.equals("queued")) return "人物替换 · 云端排队中";
            if (status.equals("running")) return "人物替换 · 云端生成中";
            if (status.equals("succeeded")) return "人物替换 · 已完成";
            return "人物替换 · 正在提交";
        }
        if (action.equals("continue")) {
            String status = output.optString("status");
            if (status.equals("queued")) return "人物替换 · 云端排队中";
            if (status.equals("running")) return "人物替换 · 云端生成中";
            if (status.equals("succeeded")) return "人物替换 · 已完成";
        }
        return null;
    }
    static String pdfPathFromToolOutput(JSONObject part) {
        if (!part.optString("tool").equals("generate_pdf")
            || !part.optString("state").equals("completed")) return null;
        String output = part.optString("output");
        try {
            JSONObject artifact = toolJson.read(output);
            String path = artifact.optString("path");
            if (artifact.optString("mime_type").equals("application/pdf")
                && path.toLowerCase(Locale.ROOT).endsWith(".pdf")) return path;
        } catch (org.json.JSONException ignored) { }
        int end = output.lastIndexOf(" (");
        if (output.startsWith("Created ") && output.endsWith(" bytes).") && end > 8) {
            String path = output.substring(8, end);
            if (path.toLowerCase(Locale.ROOT).endsWith(".pdf")) return path;
        }
        return null;
    }
    static String diagnosticPathFromToolOutput(JSONObject part) {
        if (!part.optString("tool").equals("mobile_export_diagnostics")
            || !part.optString("state").equals("completed")) return null;
        try {
            JSONObject artifact = toolJson.read(part.optString("output"));
            String path = artifact.optString("path");
            if (artifact.optString("mime_type").equals("text/plain")
                && path.equals(new File(path).getName())
                && path.startsWith("maichat-diagnostics-")
                && path.toLowerCase(Locale.ROOT).endsWith(".txt")
                && artifact.optLong("bytes") > 0
                && artifact.optLong("bytes") <= 20L * 1024 * 1024) return path;
        } catch (org.json.JSONException ignored) { }
        return null;
    }
    static JSONObject mediaFromToolOutput(JSONObject part) {
        if (!part.optString("tool").equals("agent_send_media")
            || !part.optString("state").equals("completed")) return null;
        try {
            JSONObject artifact = toolJson.read(part.optString("output"));
            String type = artifact.optString("type");
            if (artifact.optString("delivery").equals("current_ai_session")
                && !artifact.optString("path").isEmpty()
                && (type.equals("image") || type.equals("video") || type.equals("audio"))
                && artifact.optString("mime_type").startsWith(type + "/")) return artifact;
        } catch (org.json.JSONException ignored) { }
        return null;
    }

    static JSONObject fileFromToolOutput(JSONObject part) {
        if (!part.optString("tool").equals("agent_send_file") ||
            !part.optString("state").equals("completed")) return null;
        try {
            JSONObject artifact = toolJson.read(part.optString("output"));
            // 七个契约字段须保留原生类型，不能把畸形历史输出强转为文件路径或说明。
            // 附加字段不参与本地文件授权；实际访问仍在点击时重新解析当前工作区。
            for (String field : new String[]{"delivery", "type", "path", "name", "mime_type", "caption"})
                if (!(artifact.opt(field) instanceof String)) return null;
            String path = artifact.getString("path");
            Object rawBytes = artifact.opt("bytes");
            if (!artifact.optString("delivery").equals("current_ai_session") ||
                !artifact.optString("type").equals("file") || path.isEmpty() ||
                // Core 返回通用相对路径，检查不能依赖运行 JVM 的 Windows/Android 差异。
                path.startsWith("/") || path.indexOf('\\') >= 0 || path.matches("[A-Za-z]:/.*") ||
                new File(path).isAbsolute() || path.indexOf(0) >= 0 ||
                !new File(path).getName().equals(artifact.optString("name")) ||
                artifact.optString("mime_type").isEmpty() ||
                (!(rawBytes instanceof Integer) && !(rawBytes instanceof Long))) return null;
            for (String component : path.split("/")) if (component.equals("..")) return null;
            Number bytes = (Number) rawBytes;
            if (bytes.longValue() <= 0 || bytes.longValue() > 512L * 1024 * 1024) return null;
            return artifact;
        } catch (org.json.JSONException ignored) { return null; }
    }


}

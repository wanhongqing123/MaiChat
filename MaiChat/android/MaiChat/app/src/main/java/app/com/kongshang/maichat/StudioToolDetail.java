package com.kongshang.maichat;

import java.nio.ByteBuffer;
import java.nio.charset.StandardCharsets;
import java.util.ArrayList;
import java.util.List;
import org.json.JSONObject;

// Identity binding shared by receipt, restoration and disclosure retries.
// Only the validated fields matching this item type enter its scoped journal.
final class StudioToolDetail {
    static final int MAX_BYTES = 32768, TIMEOUT_MS = 12000;
    final StudioInbox.Device device;
    final StudioInbox.Room room;
    final StudioInbox.Turn turn;
    final StudioCommentary.Paragraph step;
    final String group;
    volatile boolean canceled;
    volatile Result result;

    StudioToolDetail(StudioInbox.Device device, StudioInbox.Room room, StudioInbox.Turn turn,
                     StudioCommentary.Paragraph step, String group) {
        this.device = device;
        this.room = room;
        this.turn = turn;
        this.step = step;
        this.group = group;
    }

    boolean visible(StudioInbox.Device owner, StudioInbox.Room selected) {
        if (step.tool != null && step.tool.file != null) {
            return !canceled && owner == device && selected == room && device.active()
                && device.rooms.get(room.id) == room && room.openFiles.contains(group)
                && StudioTimeline.rows(room).stream().anyMatch(row -> row.turn == turn && row.steps.contains(step));
        }
        return !canceled && device == owner && room == selected && owner.active()
            && owner.id.equals(turn.input.device) && room.id.equals(turn.input.session)
            && owner.rooms.get(room.id) == room && room.find(turn.input.id) == turn
            && turn.openSteps.contains(group) && turn.openSteps.contains(step.key)
            && StudioTimeline.rows(room).stream().anyMatch(row -> row.turn == turn && row.steps.contains(step)
                && ("tools/" + row.steps.get(0).key).equals(group));
    }

    static boolean allowed(StudioInbox.Device device, StudioCommentary.Paragraph step) {
        // Legacy public steps may carry a short display id. The rendezvous
        // endpoint accepts only the original 64-character lower-case item id.
        return device.journaled() && !device.legacy && StudioFrame.validId(device.grant)
            && step.tool != null && (step.tool.command || step.tool.file != null && "completed".equals(step.tool.phase))
            && step.key.matches("[0-9a-f]{64}");
    }

    JSONObject request() throws Exception {
        return new JSONObject().put("device", device.id).put("grant", device.grant)
            .put("session", room.id).put("turn", turn.turnId()).put("item", step.key);
    }

    // Check the actual HTTP bytes before parsing. Never log or display a raw
    // body (including an error page or the authorization identifier).
    static StudioPhone.Reply decode(int status, byte[] bytes) throws Exception {
        if (status != 200) return new StudioPhone.Reply(status, null);
        if (bytes == null || bytes.length > MAX_BYTES) throw new java.io.IOException();
        String json = StandardCharsets.UTF_8.newDecoder().decode(ByteBuffer.wrap(bytes)).toString();
        org.json.JSONTokener reader = new org.json.JSONTokener(json);
        JSONObject body = new JSONObject(reader);
        if (reader.nextClean() != 0) throw new java.io.IOException();
        return new StudioPhone.Reply(status, body);
    }

    Result parse(StudioPhone.Reply response) {
        if (response == null) return Result.retry();
        switch (response.status) {
            case 401: case 403: case 409: return Result.unavailable("授权已失效，请刷新工作站");
            case 404: return step.tool.file != null ? Result.retry() : Result.unavailable("");
            case 400: case 413: return Result.unavailable("");
            case 429: return new Result("", "", false, "请求过于频繁，稍后点击重试", true);
            case 200: break;
            default: return Result.retry();
        }
        JSONObject body = response.body;
        if (body == null || !Boolean.TRUE.equals(body.opt("ok"))
                || !device.id.equals(body.opt("device")) || !device.grant.equals(body.opt("grant"))
                || !room.id.equals(body.opt("session")) || !turn.turnId().equals(body.opt("turn"))
                || !step.key.equals(body.opt("item")) || !(body.opt("truncated") instanceof Boolean))
            return Result.retry();
        boolean truncated = body.optBoolean("truncated");
        if (step.tool.file != null) {
            if (body.has("command") || body.has("output") || !(body.opt("content") instanceof String)
                    || !allowed(device,step) || body.toString().getBytes(StandardCharsets.UTF_8).length > MAX_BYTES)
                return Result.retry();
            return new Result(body.optString("content"),truncated);
        }
        if (body.has("content") || !(body.opt("command") instanceof String)
                || body.optString("command").trim().isEmpty() || !(body.opt("output") instanceof String))
            return Result.retry();
        return new Result(body.optString("command"), body.optString("output"), truncated,
            truncated ? "详情已截断，无法复制命令" : "", false);
    }

    static final class Result {
        final String command, output, note, content;
        boolean available() { return content != null || !command.isEmpty(); }
        private Result(String content, boolean truncated) {
            this.content = content;
            this.truncated = truncated;
            retry = false;
            command = output = note = "";
        }
        final boolean truncated, retry;
        private Result(String command, String output, boolean truncated, String note, boolean retry) {
            content = null;
            this.command = command;
            this.output = output;
            this.truncated = truncated;
            this.note = note;
            this.retry = retry;
        }
        static Result unavailable(String note) { return new Result("", "", false, note, false); }
        static Result retry() { return new Result("", "", false, "读取详情失败，点击重试", true); }
        List<MessagePresentation.ToolField> fields(MessagePresentation.Source source) {
            List<MessagePresentation.ToolField> fields = new ArrayList<>();
            if (!command.isEmpty()) fields.add(field(source, "command", command));
            if (!output.isEmpty()) fields.add(field(source, "output", output));
            return fields;
        }
        private MessagePresentation.ToolField field(MessagePresentation.Source source, String name, String text) {
            return new MessagePresentation.ToolField(source, "commandExecution", name, "", text,
                0, text.getBytes(StandardCharsets.UTF_8).length, false, false, "").availability(true, false, false);
        }
    }
}

package com.kongshang.maichat;

import java.io.IOException;
import java.util.ArrayList;
import java.util.List;
import java.util.Map;
import java.util.LinkedHashMap;
import org.json.JSONObject;

// Display-only progress, scoped by the caller to one authorized device, room
// and input. Never interpret its text as a command, attachment or final answer.
final class StudioCommentary {
    // Keep tool identity distinct from text, even when the visible label matches.
    // Retain only public execution facts. Raw tool input/output never enters stored progress.
    static final class Tool {
        final String name, phase;
        final boolean command;
        final StudioFileChange file;
        final Integer exitCode;
        final Double duration;
        Tool(JSONObject value) throws IOException {
            String original = StudioFrame.string(value, "tool");
            if (!StudioFrame.validId(original)) throw new IOException("无效的工具类型");
            // A friendly Shell alias does not grant access to command details.
            command = "commandExecution".equals(original);
            if (value.has("file") && (!"fileChange".equals(original)
                    || !StudioFrame.string(value,"id").matches("[0-9a-f]{64}")
                    || Piece.number(value,"created",0,0)!=0)) throw new IOException("无效的文件步骤");
            file = value.has("file") ? new StudioFileChange(value.optJSONObject("file")) : null;
            name = file == null ? ConversationToolStatus.displayName(original) : file.name();
            switch (StudioFrame.string(value, "state")) {
                case "completed": case "declined": case "canceled": case "error": case "unknown": break;
                default: throw new IOException("无效的工具状态");
            }
            exitCode = value.has("exitCode")
                ? Piece.number(value, "exitCode", Integer.MIN_VALUE, Integer.MAX_VALUE) : null;
            Object millis = value.opt("durationMs");
            if (value.has("durationMs") && (!(millis instanceof Number)
                    || !Double.isFinite(((Number)millis).doubleValue()) || ((Number)millis).doubleValue() < 0))
                throw new IOException("无效的工具时长");
            duration = millis == null ? null : ((Number)millis).doubleValue();
            phase = ConversationToolStatus.phase(value);
        }
        boolean same(Tool other) {
            return other != null && command == other.command && (file == null ? other.file == null : file.same(other.file))
                && name.equals(other.name) && phase.equals(other.phase)
                && java.util.Objects.equals(exitCode, other.exitCode) && java.util.Objects.equals(duration, other.duration);
        }
    }

    static final class Piece {
        final String item, text;
        final Tool tool;
        final long seq;
        final int part, parts;
        // Bind each public step to the authenticated enclosing input. Only
        // explicit body fields and short tool labels reach the chat surface.
        // Live frames and decoded history pages use the same validation without re-encoding JSON.
        Piece(JSONObject raw, String session, String input) throws IOException {
            number(raw,"messageVersion",1,1);
            item = StudioFrame.string(raw,"id");
            org.json.JSONArray list = raw.optJSONArray("parts");
            JSONObject value = list == null ? null : list.optJSONObject(0);
            if (!StudioFrame.validId(item) || !session.equals(raw.opt("sessionId")) || input == null
                || !input.equals(raw.opt("turnId")) || !"assistant".equals(raw.opt("role"))
                || !Boolean.FALSE.equals(raw.opt("active")) || value == null || list.length()!=1
                || !item.equals(value.opt("id")) || raw.has("quote"))
                throw new IOException("无效的会话步骤");
            seq = number(raw,"seq",1,1000000);
            JSONObject slice = raw.optJSONObject("fragment");
            if (raw.has("fragment") && slice == null) throw new IOException("分片格式无效");
            parts = slice == null ? 1 : number(slice,"count",2,256);
            part = slice == null ? 1 : number(slice,"index",1,parts);
            if ("text".equals(value.opt("kind"))) {
                tool = null;
                text = StudioFrame.string(value,"text");
                if (text.isEmpty() || text.indexOf(0)>=0) throw new IOException("无效的正文片段");
            } else if ("tool".equals(value.opt("kind")) && slice == null && !item.startsWith("final-")) {
                tool = new Tool(value);
                text = tool.name + " · " + ConversationToolStatus.label(tool.phase);
            } else throw new IOException("无效的会话步骤");
        }
        private static int number(JSONObject raw, String field, int min, int max) throws IOException {
            Object value = raw.opt(field);
            if (!(value instanceof Integer || value instanceof Long)) throw new IOException("无效的分片序号");
            long n = ((Number)value).longValue();
            if (n < min || n > max) throw new IOException("分片序号超出范围");
            return (int)n;
        }
        static Piece parse(String text, String session, String input) throws IOException {
            try {
                JSONObject data = new JSONObject(text);
                return data.has("messageVersion") ? new Piece(data,session,input) : null;
            } catch (org.json.JSONException invalid) { throw new IOException("进度格式无效"); }
        }
    }

    static final class Paragraph {
        final String key;
        final long seq;
        final Tool tool;
        final String[] chunks;
        // Filled only after checking all five identifiers of the private response.
        StudioToolDetail.Result received;
        boolean reading;
        // Only the fragment completing the paragraph establishes its public time.
        long completedAt;
        int filled;
        String body;
        Paragraph(Piece piece) {
            key = piece.item;
            tool = piece.tool;
            seq = piece.seq;
            chunks = new String[piece.parts];
        }
        boolean add(Piece piece, long receivedAt) {
            if (seq != piece.seq || piece.parts != chunks.length ||
                    (tool == null ? piece.tool != null : !tool.same(piece.tool))) return false;
            int index = piece.part - 1;
            if (chunks[index] != null) return chunks[index].equals(piece.text);
            chunks[index] = piece.text;
            if (++filled == chunks.length) {
                body = String.join("", chunks);
                completedAt = receivedAt;
            }
            return true;
        }
    }

    private final Map<String,Paragraph> byItem = new LinkedHashMap<>();
    boolean add(Piece piece) { return add(piece, System.currentTimeMillis()); }

    boolean add(Piece piece, long receivedAt) {
        if (!byItem.containsKey(piece.item)) {
            if (byItem.size()>=512) return false;
            for (Paragraph existing : byItem.values()) if (existing.seq == piece.seq) return false;
        }
        return byItem.computeIfAbsent(piece.item, unused -> new Paragraph(piece)).add(piece, receivedAt);
    }
    // Missing ordinals may still become text, so never collapse across a gap.
    static boolean adjacentTools(Paragraph previous, Paragraph next) {
        return previous != null && previous.tool != null && next.tool != null && previous.tool.file == null
            && next.tool.file == null && previous.seq + 1 == next.seq;
    }

    List<Paragraph> complete() {
        List<Paragraph> result = new ArrayList<>();
        for (Paragraph p : byItem.values()) if (p.body != null) result.add(p);
        result.sort((a,b) -> Long.compare(a.seq,b.seq));
        return result;
    }
}

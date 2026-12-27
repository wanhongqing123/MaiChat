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
    static final class Piece {
        final String item, text;
        final long seq;
        final int part, parts;
        // Bind each public step to the authenticated enclosing input. Only
        // explicit body fields and short tool labels reach the chat surface.
        private Piece(JSONObject raw, String session, String input) throws IOException {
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
                text = StudioFrame.string(value,"text");
                if (text.isEmpty() || text.indexOf(0)>=0) throw new IOException("无效的正文片段");
            } else if ("tool".equals(value.opt("kind")) && slice == null && !item.startsWith("final-")) {
                String name = StudioFrame.string(value,"tool");
                if (!StudioFrame.validId(name)) throw new IOException("无效的工具类型");
                String status;
                switch (StudioFrame.string(value,"state")) {
                    case "completed": status = "已完成"; break;
                    case "declined": status = "已拒绝"; break;
                    case "canceled": status = "已取消"; break;
                    case "error": status = "失败"; break;
                    case "unknown": status = "状态未知"; break;
                    default: throw new IOException("无效的工具状态");
                }
                text = ("commandExecution".equals(name) ? "Shell" : name) + " · " + status;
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
        final String[] chunks;
        int filled;
        String body;
        Paragraph(Piece piece) {
            key = piece.item;
            seq = piece.seq;
            chunks = new String[piece.parts];
        }
        boolean add(Piece piece) {
            if (seq != piece.seq || piece.parts != chunks.length) return false;
            int index = piece.part - 1;
            if (chunks[index] != null) return chunks[index].equals(piece.text);
            chunks[index] = piece.text;
            if (++filled == chunks.length) body = String.join("", chunks);
            return true;
        }
    }

    private final Map<String,Paragraph> byItem = new LinkedHashMap<>();
    boolean add(Piece piece) {
        if (!byItem.containsKey(piece.item)) {
            if (byItem.size()>=512) return false;
            for (Paragraph existing : byItem.values()) if (existing.seq == piece.seq) return false;
        }
        return byItem.computeIfAbsent(piece.item, unused -> new Paragraph(piece)).add(piece);
    }
    List<Paragraph> complete() {
        List<Paragraph> result = new ArrayList<>();
        for (Paragraph p : byItem.values()) if (p.body != null) result.add(p);
        result.sort((a,b) -> Long.compare(a.seq,b.seq));
        return result;
    }
}

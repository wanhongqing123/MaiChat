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
        private Piece(JSONObject raw) throws IOException {
            item = StudioFrame.string(raw, "itemId");
            text = StudioFrame.string(raw, "text");
            if (!StudioFrame.validId(item) || text.isEmpty() || raw.has("part") != raw.has("parts"))
                throw new IOException("无效的正文片段");
            seq = raw.has("seq") ? number(raw,"seq",0,Integer.MAX_VALUE) : Long.MAX_VALUE;
            parts = raw.has("parts") ? number(raw,"parts",1,256) : 1;
            part = raw.has("part") ? number(raw,"part",1,parts) : 1;
        }
        private static int number(JSONObject raw, String field, int min, int max) throws IOException {
            Object value = raw.opt(field);
            if (!(value instanceof Integer || value instanceof Long)) throw new IOException("无效的分片序号");
            long n = ((Number)value).longValue();
            if (n < min || n > max) throw new IOException("分片序号超出范围");
            return (int)n;
        }
        static Piece parse(String text) throws IOException {
            try {
                JSONObject data = new JSONObject(text);
                return "commentary".equals(data.opt("state")) ? new Piece(data) : null;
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
        return byItem.computeIfAbsent(piece.item, unused -> new Paragraph(piece)).add(piece);
    }
    List<Paragraph> complete() {
        List<Paragraph> result = new ArrayList<>();
        for (Paragraph p : byItem.values()) if (p.body != null) result.add(p);
        result.sort((a,b) -> Long.compare(a.seq,b.seq));
        return result;
    }
}

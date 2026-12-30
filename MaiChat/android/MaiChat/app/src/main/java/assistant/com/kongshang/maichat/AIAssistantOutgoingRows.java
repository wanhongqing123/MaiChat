// Pending prompts are display rows only. Never feed these back to history,
// publication, context accounting or a second send.
package com.kongshang.maichat;

import java.util.HashSet;
import java.util.LinkedHashMap;
import java.util.Set;
import org.json.JSONArray;
import org.json.JSONException;
import org.json.JSONObject;

final class AIAssistantOutgoingRows {
    // A receipt can precede the owner's user row. Keep the preview through
    // that gap, scoped by the same session and device login as the outbox.
    private final LinkedHashMap<String, JSONObject> accepted = new LinkedHashMap<>();

    static boolean preview(JSONObject entry) {
        JSONObject payload = entry.optJSONObject("payload");
        if (payload == null || "answer".equals(payload.optString("operation"))) return false;
        switch (entry.optString("state")) {
            case "queued": case "preparing": case "dispatching": case "forwarded":
            case "failed": case "unknown": return true;
            default: return false;
        }
    }

    void acknowledge(JSONObject entry, String messageId) throws JSONException {
        JSONObject row = prompt(entry);
        row.put("acceptedId", messageId).put("owner", entry.getString("owner"));
        accepted.put(entry.getString("id"), row);
        while (accepted.size() > 64) accepted.remove(accepted.keySet().iterator().next());
    }

    private static JSONObject prompt(JSONObject entry) throws JSONException {
        JSONObject payload = entry.getJSONObject("payload");
        StringBuilder text = new StringBuilder(payload.optString("text"));
        JSONArray files = payload.optJSONArray("files");
        for (int i = 0; files != null && i < files.length(); i++) {
            JSONObject file = files.optJSONObject(i);
            if (file == null) continue;
            if (text.length() > 0) text.append('\n');
            text.append("[附件] ").append(file.optString("name", "文件"));
        }
        String id = entry.getString("id");
        return new JSONObject().put("id", id).put("role", "user").put("outgoingPreview", true)
            .put("created", entry.optLong("created"))
            .put("outgoingState", entry.optString("state"))
            .put("parts", new JSONArray().put(new JSONObject().put("id", id)
                .put("kind", "text").put("text", text.toString())));
    }

    JSONArray visible(String owner, JSONArray entries, JSONArray messages, JSONArray updates) throws JSONException {
        JSONArray result = new JSONArray();
        if (accepted.isEmpty() && entries.length() == 0) return result;
        Set<String> known = new HashSet<>();
        for (JSONArray source : new JSONArray[] {messages, updates}) {
            for (int i = 0; source != null && i < source.length(); i++) {
                JSONObject row = source.optJSONObject(i);
                if (row == null || !"user".equals(row.optString("role"))) continue;
                known.add(row.optString("id"));
                known.add(row.optString("requestId"));
                known.add(row.optString("request_id"));
            }
        }
        // Never compare text. Two consecutive identical prompts are distinct.
        java.util.Iterator<JSONObject> it = accepted.values().iterator();
        while (it.hasNext()) {
            JSONObject row = it.next();
            if (!owner.equals(row.optString("owner"))) continue;
            if (known.contains(row.getString("acceptedId")) || known.contains(row.getString("id"))) it.remove();
            else result.put(row);
        }
        for (int i = 0; i < entries.length(); i++) {
            JSONObject entry = entries.optJSONObject(i);
            if (entry != null && owner.equals(entry.optString("owner")) && preview(entry)
                && !known.contains(entry.getString("id"))) result.put(prompt(entry));
        }
        return result;
    }
}

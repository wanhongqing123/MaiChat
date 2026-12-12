// Worker-confined reduction of the common C++ display DTO, not Rust item JSON.
// Retained messages are display data; only fresh live approval/question events
// carry actions. Native history, cursors and receipts keep their original IDs.
package com.kongshang.maichat;

import java.util.*;
import org.json.JSONArray;
import org.json.JSONObject;

final class MaiCodexConversationPage {
    final String thread;
    final LinkedHashMap<String, JSONObject> messages = new LinkedHashMap<>();
    final LinkedHashMap<String, JSONObject> approvals = new LinkedHashMap<>(), questions = new LinkedHashMap<>();
    final JSONObject details = new JSONObject();
    final Set<String> expanded = new HashSet<>();
    String draft = "", cursor = "", model = "", effort = "", turn = "", error = "";
    boolean busy, hasMore, loading, needsLive;
    long draftRevision;
    boolean receiptClearedDraft;
    private long inputRevision;
    private String inputId = "", inputText = "";

    MaiCodexConversationPage(String thread) { this.thread = thread; }
    void beginInput(String id, String text) {
        if (!inputId.isEmpty() || id.isEmpty()) throw new IllegalStateException("Input still awaiting its original receipt");
        inputId = id; inputText = text;
        inputRevision = draftRevision;
    }
    void editDraft(String text,long revision) { draft=text;draftRevision=revision; }
    boolean sending() { return !inputId.isEmpty(); }
    void inputFailed(String id) { if (inputId.equals(id)) { inputId = ""; inputText = ""; } }
    boolean retireRuntime() {
        boolean uncertain=sending();inputId="";inputText="";loading=false;invalidateActions();return uncertain;
    }
    void invalidateActions() { approvals.clear(); questions.clear(); }
    private JSONObject copyMessage(JSONObject source) throws Exception {
        if (source == null || source.optString("id").isEmpty() || !(source.opt("parts") instanceof JSONArray))
            throw new IllegalArgumentException("Invalid native display message");
        JSONObject value = new JSONObject(source.toString());
        value.put("sessionId", thread);
        return value;
    }
    private void upsert(JSONObject source) throws Exception {
        JSONObject value = copyMessage(source);
        JSONObject previous = messages.put(value.getString("id"), value);
        // Original tool state/revision determines whether already-read fields
        // still belong to this row; a new attempt cannot reuse an old field.
        if (previous != null) {
            JSONArray parts = value.getJSONArray("parts"), old = previous.getJSONArray("parts");
            for (int i = 0; i < parts.length(); ++i) {
                JSONObject part = parts.getJSONObject(i);
                for (int j = 0; j < old.length(); ++j) {
                    JSONObject before = old.getJSONObject(j);
                    if (part.optString("id").equals(before.optString("id"))
                        && !part.optString("detailRevision").equals(before.optString("detailRevision")))
                        details.remove(AIAssistantToolDetails.key(value.getString("id"), part.optString("id")));
                }
            }
        }
    }
    void apply(JSONObject event) throws Exception {
        apply(event,true);
    }
    void apply(JSONObject event,boolean mayClearDraft) throws Exception {
        receiptClearedDraft=false;
        switch (event.getString("type")) {
        case "message": upsert(event.getJSONObject("value")); break;
        case "history": {
            LinkedHashMap<String, JSONObject> older = new LinkedHashMap<>();
            JSONArray page = event.getJSONArray("messages");
            for (int i = 0; i < page.length(); ++i) {
                JSONObject value = copyMessage(page.getJSONObject(i)); older.put(value.getString("id"), value);
            }
            // An authoritative overlapping page replaces the old copy while
            // preserving the original old-to-new order and the newer live tail.
            for (Map.Entry<String, JSONObject> item : messages.entrySet()) older.putIfAbsent(item.getKey(), item.getValue());
            messages.clear(); messages.putAll(older);
            cursor = event.optString("cursor"); hasMore = event.optBoolean("hasMore"); loading = false;
            break;
        }
        case "live": {
            JSONArray page = event.getJSONArray("messages");
            for (int i = 0; i < page.length(); ++i) upsert(page.getJSONObject(i));
            JSONArray removed = event.optJSONArray("removed");
            if (removed != null) for (int i = 0; i < removed.length(); ++i) messages.remove(removed.getString(i));
            busy = event.optBoolean("busy"); turn = event.optString("turnId"); needsLive = false; loading = false;
            break;
        }
        case "delta": {
            JSONObject owner = messages.get(event.getString("messageId")); boolean found = false;
            JSONArray parts = owner == null ? null : owner.getJSONArray("parts");
            if (parts != null) for (int i = 0; i < parts.length(); ++i) {
                JSONObject part = parts.getJSONObject(i);
                if (event.getString("partId").equals(part.optString("id"))) {
                    part.put("text", part.optString("text") + event.getString("text")); owner.put("active", true); found = true; break;
                }
            }
            if (!found) needsLive = true;
            break;
        }
        case "removed": messages.remove(event.getString("id")); break;
        case "activity": busy = event.optBoolean("busy"); turn = event.optString("turnId"); break;
        case "outcome": busy = false; invalidateActions(); break;
        case "receipt":
            if (!inputId.isEmpty() && inputId.equals(event.optString("requestId")) && !event.optString("messageId").isEmpty()) {
                if (mayClearDraft && draftRevision==inputRevision && draft.equals(inputText)) {
                    draft = ""; receiptClearedDraft=true;
                }
                inputId = ""; inputText = "";
            }
            break;
        case "approval": approvals.put(event.getString("id"), new JSONObject(event.toString())); break;
        case "approval_removed": approvals.remove(event.getString("id")); break;
        case "question": questions.put(event.getString("id"), new JSONObject(event.toString())); break;
        case "question_removed": questions.remove(event.getString("id")); break;
        case "model": model = event.getString("model"); effort = event.optString("effort"); break;
        case "failure": error = "Codex 请求失败：" + event.optString("code", "unknown"); break;
        default: break; // Explicit field request results are admitted by the owning source request table.
        }
    }
    long estimatedBytes() {
        long bytes = draft.length() * 2L + details.toString().length() * 2L;
        for (JSONObject message : messages.values()) bytes += message.toString().length() * 2L;
        return bytes;
    }
}

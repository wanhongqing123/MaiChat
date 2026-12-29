package com.kongshang.maichat;

import java.io.IOException;
import java.util.ArrayList;
import java.util.Collection;
import java.util.Comparator;
import java.util.HashSet;
import java.util.LinkedHashMap;
import java.util.List;
import java.util.Map;
import java.util.Set;
import org.json.JSONArray;
import org.json.JSONObject;

// A login-scoped read model. Neither a disconnected computer nor a public
// paragraph is installed in the live roster, task index or delivery journal.
final class StudioHistory {
    long cursor;
    private final Map<String,StudioFiles> files = new LinkedHashMap<>();
    private final Map<String,JSONObject> pending = new LinkedHashMap<>();
    Map<String,JSONObject> missing() { return new LinkedHashMap<>(pending); }
    boolean downloaded(String id, JSONObject row, StudioFiles file) {
        if (!pending.remove(id,row)) { file.remove(); return false; }
        files.put(id,file);
        for (StudioInbox.Device device:sources.values()) for (StudioInbox.Room room:device.rooms.values())
            for (StudioInbox.Turn turn:room.history) {
                if (!room.id.equals(row.opt("session")) || !matches(device,row)) continue;
                if (turn.input == null ? !standaloneShare(row) : !turn.input.id.equals(row.optString("turnId"))) continue;
                if ("input".equals(row.opt("kind"))) turn.upload=file;
                else for (StudioInbox.Shared f:turn.files) if (f.frame.id.equals(row.opt("itemId"))) f.local=file;
            }
        return true;
    }
    final Map<String,StudioInbox.Device> sources = new LinkedHashMap<>();
    private final Set<String> persistent = new HashSet<>();
    private final Map<String,JSONObject> rows = new LinkedHashMap<>();

    Collection<StudioInbox.Device> visible(Map<String,StudioInbox.Device> live) {
        Map<String,StudioInbox.Device> all = new LinkedHashMap<>(live);
        for (StudioInbox.Device d : sources.values()) if (readable(d)) all.put(d.id,d);
        return all.values();
    }

    boolean readable(StudioInbox.Device device) {
        // Never turn a retired task-bearing device into an archive. Once
        // its lease expires, use a new empty view containing only public text.
        if (device == null || sources.get(device.id) != device || (device.expires != 0 && !device.active())) return false;
        if (persistent.contains(device.id)) return true;
        for (StudioInbox.Room room : device.rooms.values()) if (!room.history.isEmpty()) return true;
        return false;
    }

    String persistent(StudioInbox.Device device) {
        return device != null && sources.get(device.id) == device && persistent.contains(device.id) ? device.grant : null;
    }

    // Hold fetched details only for the lifetime of the corresponding history row.
    void remember(StudioToolDetail request, StudioToolDetail.Result result) {
        JSONObject row = rows.get(request.device.id+"/"+request.device.grant+"/"+request.room.id+"/"
            +request.turn.turnId()+"/"+request.step.key);
        if (row == null || !matches(request.device,row)) return;
        try {
            row.put("detail",request.request().put("ok",true).put("content",result.content)
                .put("truncated",result.truncated));
        } catch (Exception ignored) { /* A later disclosure may retry. */ }
    }

    private void detach() {
        for (StudioInbox.Device d : sources.values())
            for (StudioInbox.Room room : d.rooms.values()) room.history.clear();
    }

    void clear() {
        detach();
        cursor = 0;
        sources.clear();
        persistent.clear();
        rows.clear();
        files.values().forEach(StudioFiles::remove);
        files.clear();
        pending.clear();
    }

    // A standalone send owns its message ID. Even when linked to a published
    // desktop turn it must not become an input, a tool or a second copy of one.
    private static boolean standaloneShare(JSONObject row) {
        JSONObject info = row.optJSONObject("attachment");
        String turn = row.optString("turnId");
        return "attachment".equals(row.opt("kind")) && info != null
            && ("image".equals(info.opt("kind")) || "file".equals(info.opt("kind")))
            && StudioFrame.validId(row.optString("fileId"))
            && (turn.equals(row.opt("itemId")) || StudioFileChange.desktop(turn));
    }

    private static boolean matches(StudioInbox.Device d, JSONObject row) {
        return d != null && d.peer.equals(row.opt("imUserId")) && d.grant.equals(row.opt("grantId"));
    }

    // A rotated grant must not inherit display data from this generation.
    void reconcile(Map<String,StudioInbox.Device> live) {
        for (StudioInbox.Device d : sources.values()) {
            StudioInbox.Device target = live.get(d.id);
            if ((target != null && target != d) || (target == null && d.expires != 0)) {
                clear();
                return;
            }
        }
    }

    boolean accept(JSONObject page, String owner, String human, Map<String,StudioInbox.Device> live) throws Exception {
        long next = page.getLong("next"), now = page.getLong("now");
        if (owner.isEmpty() || human.isEmpty() || !owner.equals(page.opt("ownerId")) || !human.equals(page.opt("human"))
            || now <= 0 || next < cursor || (page.getBoolean("more") && next == cursor)) throw new IOException();
        Map<String,StudioInbox.Device> devices = new LinkedHashMap<>();
        Set<String> keep = new HashSet<>(), peers = new HashSet<>();
        JSONArray list = page.getJSONArray("sources");
        for (int i=0; i<list.length(); ++i) {
            JSONObject source = list.getJSONObject(i);
            String id = StudioFrame.string(source,"deviceId"), peer = StudioFrame.string(source,"imUserId");
            String grant = StudioFrame.string(source,"grantId");
            if (!StudioFrame.validDevice(id) || !StudioFrame.validId(peer) || !StudioFrame.validId(grant)
                || peer.equals(human) || !peers.add(peer) || devices.containsKey(id)) throw new IOException();
            StudioInbox.Device d = live.get(id);
            if (d != null && (!matches(d,source) || !d.journaled())) continue;
            if (d == null || !d.active()) {
                d = sources.get(id);
                if (!matches(d,source) || d.expires != 0)
                    d = new StudioInbox.Device(id,peer,"maiim",grant,false);
                d.name = StudioFrame.string(source,"deviceName");
                d.platform = StudioFrame.string(source,"platform");
            }
            devices.put(id,d);
            if (source.optBoolean("persistent")) keep.add(id);
        }
        JSONArray incoming = page.getJSONArray("rows");
        boolean dirty = !devices.equals(sources) || !keep.equals(persistent);
        dirty |= rows.values().removeIf(row -> row.optLong("expires") <= now
            || !matches(devices.get(row.optString("deviceId")),row));
        for (int i=0; i<incoming.length(); ++i) {
            JSONObject row = incoming.getJSONObject(i);
            String id = row.optString("deviceId"), session = row.optString("session");
            String turn = row.optString("turnId"), item = row.optString("itemId");
            if (!matches(devices.get(id),row) || row.optLong("expires") <= now
                || !StudioFrame.validId(session) || "catalog".equals(session) || !StudioFrame.validId(item)
                || (turn.startsWith("desktop-") == row.has("kind")
                    && !(StudioFileChange.desktop(turn) && ("tool".equals(row.opt("kind")) || standaloneShare(row)))) || !StudioFrame.validId(turn)
                || !(row.opt("text") instanceof String) || (row.optString("text").isEmpty() &&
                    !("input".equals(row.opt("kind")) && row.has("attachment") && row.has("fileId")))) continue;
            String key = id+"/"+devices.get(id).grant+"/"+session+"/"+turn+"/"+item;
            JSONObject prior = rows.putIfAbsent(key,row);
            if (prior == null) dirty = true;
            else if (!prior.has("detail") && prior.optString("text").equals(row.opt("text"))
                    && row.optJSONObject("detail") != null) {
                prior.put("detail",row.getJSONObject("detail"));
                dirty = true;
            }
        }
        cursor = next;
        if (!dirty) return false;
        detach();
        sources.clear();
        sources.putAll(devices);
        persistent.clear();
        persistent.addAll(keep);
        List<String> ordered = new ArrayList<>(rows.keySet());
        ordered.sort(Comparator.<String>comparingLong(k -> rows.get(k).optLong("position"))
            .thenComparingLong(k -> rows.get(k).optLong("seq")));
        Map<String,StudioInbox.Turn> grouped = new LinkedHashMap<>();
        pending.clear();
        Set<String> retained = new HashSet<>();
        for (String key : ordered) {
            JSONObject row = rows.get(key);
            StudioInbox.Device device = sources.get(row.optString("deviceId"));
            StudioInbox.Room room = device.room(row.optString("session"));
            String kind = row.optString("kind"), id = row.getString("turnId");
            String group = device.id+"/"+room.id+"/"+id;
            if (kind.isEmpty()) {
                StudioInbox.Turn reply = new StudioInbox.Turn(null);
                reply.answered = reply.created = row.optLong("created");
                reply.responseId = "public/"+key;
                reply.response = row.optString("text");
                room.history.add(reply);
                continue;
            }
            String file = row.optString("fileId");
            if (StudioFrame.validId(file) && row.has("attachment")) {
                retained.add(file);
                if (!files.containsKey(file)) pending.put(file,row);
            }
            if ("input".equals(kind)) {
                StudioInbox.Turn request = new StudioInbox.Turn(StudioFrame.history(row));
                request.status = "";
                request.created = row.getLong("created");
                request.upload = files.get(file);
                grouped.put(group,request);
                room.history.add(request);
                continue;
            }
            StudioInbox.Turn turn = grouped.get(group);
            if (standaloneShare(row)) {
                turn = new StudioInbox.Turn(null);
                turn.created = row.getLong("created");
                room.history.add(turn);
            }
            String item = row.getString("itemId");
            StudioCommentary.Piece piece = null;
            if ("tool".equals(kind)) {
                // A bad tool must not hide subsequent messages on the same page.
                try { piece = StudioCommentary.Piece.parse(row.optString("text"),room.id,id); }
                catch (IOException invalid) { continue; }
                if (piece == null || !item.equals(piece.item)) continue;
            }
            if (StudioFileChange.desktop(id) && "tool".equals(kind)) {
                if (piece.tool == null || piece.tool.file == null) continue;
                if (turn == null) {
                    turn = new StudioInbox.Turn(null);
                    turn.desktopId = id;
                    turn.created = row.getLong("created");
                    grouped.put(group,turn);
                    room.history.add(turn);
                }
            }
            if (turn == null) continue;
            if ("result".equals(kind) || "error".equals(kind)) {
                turn.responseId=item;
                turn.response=row.getString("text");
                turn.answered=row.getLong("created");
            } else if ("attachment".equals(kind)) {
                StudioInbox.Shared shared = new StudioInbox.Shared(StudioFrame.history(row),null);
                shared.created=row.getLong("created");
                shared.local=files.get(file);
                turn.files.add(shared);
            } else if ("message".equals(kind) || "tool".equals(kind)) {
                String text=row.getString("text");
                if ("message".equals(kind)) {
                    JSONObject part=new JSONObject().put("kind","text").put("id",item).put("text",text);
                    text=new JSONObject().put("messageVersion",1).put("sessionId",room.id).put("turnId",id)
                        .put("id",item).put("seq",row.getLong("seq")).put("active",false).put("role","assistant")
                        .put("parts",new JSONArray().put(part)).toString();
                    piece=StudioCommentary.Piece.parse(text,room.id,id);
                }
                if (piece==null || !piece.item.equals(item) || !turn.commentary.add(piece,row.getLong("created"))) continue;
                if (device.active() && row.optJSONObject("detail") != null) for (StudioCommentary.Paragraph step:turn.commentary.complete()) {
                    if (!item.equals(step.key) || !StudioToolDetail.allowed(device,step)) continue;
                    StudioToolDetail.Result detail=new StudioToolDetail(device,room,turn,step,"").parse(
                        new StudioPhone.Reply(200,row.getJSONObject("detail")));
                    if (detail.available()) step.received=detail;
                }
            }
        }
        files.entrySet().removeIf(e -> {
            if (retained.contains(e.getKey())) return false;
            e.getValue().remove();
            return true;
        });
        return true;
    }
}

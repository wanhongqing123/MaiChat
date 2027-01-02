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
        StudioInbox.Device device = sources.get(row.optString("deviceId"));
        if (matches(device,row)) {
            StudioInbox.Room room = device.room(row.optString("session"));
            for (StudioInbox.Turn turn : room.history) {
                if (turn.input == null ? !standaloneShare(row) : !turn.input.id.equals(row.optString("turnId"))) continue;
                if ("input".equals(row.opt("kind"))) turn.upload=file;
                else for (StudioInbox.Shared f:turn.files) if (f.frame.id.equals(row.opt("itemId"))) f.local=file;
            }
            room.timelineChanged();
        }
        return true;
    }
    final Map<String,StudioInbox.Device> sources = new LinkedHashMap<>();
    private final Set<String> persistent = new HashSet<>();
    // Decode public step payloads on the history I/O worker, before touching the live
    // inbox. Account, grant, expiry and private detail checks still run at publication.
    static final class Page {
        final JSONObject body;
        final List<Entry> entries = new ArrayList<>();
        Page(JSONObject body) throws Exception {
            this.body = body;
            JSONArray data = body.getJSONArray("rows");
            // The server's batch budget includes any recent desktop preview rows.
            if (data.length() > 10_000) throw new IOException("Studio history row limit exceeded");
            for (int i = 0; i < data.length(); i++) {
                JSONObject row = data.getJSONObject(i);
                String session = row.optString("session"), turn = row.optString("turnId");
                if (!StudioFrame.validId(session) || "catalog".equals(session)
                        || !StudioFrame.validId(row.optString("itemId")) || !StudioFrame.validId(turn)
                        || (turn.startsWith("desktop-") == row.has("kind")
                            && !(StudioFileChange.desktop(turn) && ("tool".equals(row.opt("kind")) || standaloneShare(row))))
                        || !(row.opt("text") instanceof String) || (row.optString("text").isEmpty() &&
                            !("input".equals(row.opt("kind")) && row.has("attachment") && row.has("fileId")))) continue;
                try {
                    entries.add(new Entry(row, session, turn));
                } catch (IOException | org.json.JSONException invalid) {
                    // Ignore a malformed public step without dropping subsequent messages.
                }
            }
        }
    }

    private static final class Entry {
        final JSONObject row;
        final StudioCommentary.Piece piece;
        Entry(JSONObject row, String session, String turn) throws IOException, org.json.JSONException {
            this.row = row;
            String kind = row.optString("kind"), item = row.optString("itemId");
            if ("message".equals(kind)) {
                JSONObject part = new JSONObject().put("kind","text").put("id",item).put("text",row.getString("text"));
                JSONObject packet = new JSONObject().put("messageVersion",1).put("sessionId",session).put("turnId",turn)
                    .put("id",item).put("seq",row.getLong("seq")).put("active",false).put("role","assistant")
                    .put("parts",new JSONArray().put(part));
                piece = new StudioCommentary.Piece(packet,session,turn);
            } else if ("tool".equals(kind)) {
                piece = StudioCommentary.Piece.parse(row.optString("text"),session,turn);
            } else piece = null;
        }
    }

    private final Map<String,Entry> rows = new LinkedHashMap<>();
    // The server cursor is shared, but ordering and turn assembly belong to each room.
    // Keep only keys into rows so a delta need not parse the entire account again.
    private static final class Projection {
        final List<String> keys = new ArrayList<>();
        final Map<String,StudioInbox.Turn> turns = new LinkedHashMap<>();
        int applied;
    }
    private final Map<StudioInbox.Room,Projection> projections = new LinkedHashMap<>();
    private final Comparator<String> order = Comparator.<String>comparingLong(k -> rows.get(k).row.optLong("position"))
        .thenComparingLong(k -> rows.get(k).row.optLong("seq"));
    private long nextExpiry = Long.MAX_VALUE;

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
        Entry entry = rows.get(request.device.id+"/"+request.device.grant+"/"+request.room.id+"/"
            +request.turn.turnId()+"/"+request.step.key);
        if (entry == null || !matches(request.device,entry.row)) return;
        try {
            entry.row.put("detail",request.request().put("ok",true).put("content",result.content)
                .put("truncated",result.truncated));
        } catch (Exception ignored) { /* A later disclosure may retry. */ }
    }

    private void detach() {
        for (StudioInbox.Room room : projections.keySet()) {
            room.history.clear();
            room.timelineChanged();
        }
        projections.clear();
        nextExpiry = Long.MAX_VALUE;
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
        return accept(new Page(page),owner,human,live);
    }

    boolean accept(Page prepared, String owner, String human, Map<String,StudioInbox.Device> live) throws Exception {
        JSONObject page = prepared.body;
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
        // Removing a grant or expiring rows also invalidates pending file reads. Ordinary
        // polling touches only new keys until the earliest known expiry is reached.
        boolean rebuild = !devices.equals(sources) || now >= nextExpiry;
        if (rebuild) rows.values().removeIf(e -> e.row.optLong("expires") <= now
            || !matches(devices.get(e.row.optString("deviceId")),e.row));
        List<String> added = new ArrayList<>();
        Set<StudioInbox.Room> changed = new java.util.LinkedHashSet<>();
        for (Entry entry : prepared.entries) {
            JSONObject row = entry.row;
            String id = row.optString("deviceId"), session = row.optString("session");
            String turn = row.optString("turnId"), item = row.optString("itemId");
            if (!matches(devices.get(id),row) || row.optLong("expires") <= now) continue;
            String key = id+"/"+devices.get(id).grant+"/"+session+"/"+turn+"/"+item;
            Entry prior = rows.putIfAbsent(key,entry);
            if (prior == null) added.add(key);
            else if (!prior.row.has("detail") && prior.row.optString("text").equals(row.opt("text"))
                    && row.optJSONObject("detail") != null) {
                prior.row.put("detail",row.getJSONObject("detail"));
                if (!rebuild) {
                    StudioInbox.Room room = devices.get(id).room(session);
                    changed.add(room);
                    projections.computeIfAbsent(room, ignored -> new Projection()).applied = 0;
                }
            }
        }
        cursor = next;
        if (!rebuild && added.isEmpty() && changed.isEmpty() && keep.equals(persistent)) return false;
        if (rebuild) {
            detach();
            sources.clear();
            sources.putAll(devices);
            pending.clear();
        }
        persistent.clear();
        persistent.addAll(keep);
        Set<String> retained = new HashSet<>();
        for (String key : rebuild ? rows.keySet() : added) {
            JSONObject row = rows.get(key).row;
            nextExpiry = Math.min(nextExpiry, row.optLong("expires"));
            StudioInbox.Room room = devices.get(row.optString("deviceId")).room(row.optString("session"));
            Projection index = projections.computeIfAbsent(room, ignored -> new Projection());
            // Late rows must be replayed in server order, but only within their own room.
            if (!index.keys.isEmpty() && order.compare(index.keys.get(index.keys.size()-1),key) > 0)
                index.applied = 0;
            index.keys.add(key);
            changed.add(room);
            String file = row.optString("fileId");
            if (StudioFrame.validId(file) && row.has("attachment")) {
                if (rebuild) retained.add(file);
                if (!files.containsKey(file)) pending.put(file,row);
            }
        }
        for (StudioInbox.Room room : changed) project(room,projections.get(room));
        if (rebuild) files.entrySet().removeIf(e -> {
            if (retained.contains(e.getKey())) return false;
            e.getValue().remove();
            return true;
        });
        return true;
    }

    private void project(StudioInbox.Room room, Projection index) throws Exception {
        room.timelineChanged();
        if (index.applied == 0) {
            index.keys.sort(order);
            index.turns.clear();
            room.history.clear();
        }
        for (int i = index.applied; i < index.keys.size(); i++) {
            String key = index.keys.get(i);
            Entry entry = rows.get(key);
            JSONObject row = entry.row;
            StudioInbox.Device device = sources.get(row.optString("deviceId"));
            String kind = row.optString("kind"), id = row.getString("turnId");
            if (kind.isEmpty()) {
                StudioInbox.Turn reply = new StudioInbox.Turn(null);
                reply.answered = reply.created = row.optLong("created");
                reply.responseId = "public/"+key;
                reply.response = row.optString("text");
                room.history.add(reply);
                continue;
            }
            String file = row.optString("fileId");
            if ("input".equals(kind)) {
                StudioInbox.Turn request = new StudioInbox.Turn(StudioFrame.history(row));
                request.status = "";
                request.created = row.getLong("created");
                request.upload = files.get(file);
                index.turns.put(id,request);
                room.history.add(request);
                continue;
            }
            StudioInbox.Turn turn = index.turns.get(id);
            if (standaloneShare(row)) {
                turn = new StudioInbox.Turn(null);
                turn.created = row.getLong("created");
                room.history.add(turn);
            }
            String item = row.getString("itemId");
            StudioCommentary.Piece piece = entry.piece;
            if ("tool".equals(kind) && (piece == null || !item.equals(piece.item))) continue;
            if (StudioFileChange.desktop(id) && "tool".equals(kind)) {
                if (piece.tool == null || piece.tool.file == null) continue;
                if (turn == null) {
                    turn = new StudioInbox.Turn(null);
                    turn.desktopId = id;
                    turn.created = row.getLong("created");
                    index.turns.put(id,turn);
                    room.history.add(turn);
                }
            }
            if (turn == null) continue;
            if ("result".equals(kind) || "error".equals(kind)) {
                // A public final can beat the matching mailbox delivery.
                StudioInbox.Turn live = room.find(id);
                if (live != null) live.approval = null;
                turn.responseId=item;
                turn.response=row.getString("text");
                turn.answered=row.getLong("created");
            } else if ("attachment".equals(kind)) {
                StudioInbox.Shared shared = new StudioInbox.Shared(StudioFrame.history(row),null);
                shared.created=row.getLong("created");
                shared.local=files.get(file);
                turn.files.add(shared);
            } else if ("message".equals(kind) || "tool".equals(kind)) {
                if (piece==null || !piece.item.equals(item) || !turn.commentary.add(piece,row.getLong("created"))) continue;
                if (device.active() && row.optJSONObject("detail") != null) for (StudioCommentary.Paragraph step:turn.commentary.complete()) {
                    if (!item.equals(step.key) || !StudioToolDetail.allowed(device,step)) continue;
                    StudioToolDetail.Result detail=new StudioToolDetail(device,room,turn,step,"").parse(
                        new StudioPhone.Reply(200,row.getJSONObject("detail")));
                    if (detail.available()) step.received=detail;
                }
            }
        }
        index.applied = index.keys.size();
    }
}

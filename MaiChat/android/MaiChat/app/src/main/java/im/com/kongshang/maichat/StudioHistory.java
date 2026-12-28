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
                || !turn.startsWith("desktop-") || !StudioFrame.validId(turn) || row.optString("text").isEmpty()) continue;
            String key = id+"/"+devices.get(id).grant+"/"+session+"/"+turn+"/"+item;
            dirty |= rows.putIfAbsent(key,row) == null;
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
        for (String key : ordered) {
            JSONObject row = rows.get(key);
            StudioInbox.Room room = sources.get(row.optString("deviceId")).room(row.optString("session"));
            StudioInbox.Turn reply = new StudioInbox.Turn(null);
            reply.answered = reply.created = row.optLong("created");
            reply.responseId = "public/"+key;
            reply.response = row.optString("text");
            room.history.add(reply);
        }
        return true;
    }
}

package com.kongshang.maichat;

import java.io.File;
import java.io.IOException;
import java.util.ArrayList;
import java.util.HashSet;
import java.util.LinkedHashMap;
import java.util.List;
import java.util.Map;
import java.util.Set;
import java.util.function.Consumer;
import org.json.JSONArray;
import org.json.JSONObject;

// Main-thread state. A catalog is staged separately until its matching end.
// Device replacement discards all old rows, replies, downloads and unread counts.
final class StudioInbox {
    interface Download { void start(File destination, Consumer<Boolean> done); }

    static final class Shared {
        final StudioFrame frame;
        Download download;
        StudioFiles local;
        String error;
        long created;
        Shared(StudioFrame frame, Download download) {
            this.frame = frame;
            this.download = download;
        }
    }

    static final class Turn {
        final StudioFrame input;
        // Published desktop steps have no actionable input.
        String desktopId;
        String turnId() { return input == null ? desktopId : input.id; }
        final StudioCommentary commentary = new StudioCommentary();
        // Disclosure state expires with this authorized input. It never grants tool access.
        final Set<String> openSteps = new HashSet<>();
        final List<Shared> files = new ArrayList<>();
        StudioFiles upload;
        String status, response;
        // The network worker must see a close before transmitting a stale tap.
        volatile StudioApproval approval;
        final Set<String> closedApprovals = new HashSet<>();
        long created = System.currentTimeMillis(), answered;
        String responseId;
        // This clock is live only. Replaying the journal must not start a task.
        MessageActivityPresentation.Kind phase;
        long phaseStarted;
        void phase(MessageActivityPresentation.Kind next, long time) {
            if (phase == next) return;
            phase = next;
            phaseStarted = next == null ? 0 : time;
        }
        String longItem;
        String visibleResponse() {
            if (longItem == null) return response;
            for (StudioCommentary.Paragraph p : commentary.complete())
                if (longItem.equals(p.key)) return p.body;
            return "正在接收长答复…";
        }
        Turn(StudioFrame input) {
            this.input = input;
            status = input == null ? "电脑分享" : "发送中";
        }
    }

    static final class Room {
        final String id;
        final Set<String> openFiles = new HashSet<>();
        // Only changes visible in this room invalidate its timeline. Drafts, unread counters,
        // lease renewals and updates from other rooms must not replace views under the IME.
        long timelineRevision;
        void timelineChanged() { ++timelineRevision; }
        Turn fileTurn(String id) {
            if (id == null) return null;
            for (Turn t : turns) if (id.equals(t.turnId())) return t;
            return null;
        }
        final List<Turn> turns = new ArrayList<>();
        // Only the normal journal can match an input, change unread or own a tool.
        final List<Turn> history = new ArrayList<>();
        List<Turn> displayTurns() {
            if (history.isEmpty()) return turns;
            List<Turn> visible = new ArrayList<>(turns);
            // The live row and the history copy share a turn id. Keep both
            // journals independent and display a single complete turn.
            for (Turn saved:history) {
                // Old live shares have no input. Match the immutable file
                // message instead, without modifying either journal.
                if (saved.input==null && !saved.files.isEmpty()) {
                    String id = saved.files.get(0).frame.id;
                    boolean liveShare = false;
                    for (Turn t : turns) if (t.input==null && !t.files.isEmpty() &&
                            t.files.get(0).frame.id.equals(id)) { liveShare=true; break; }
                    if (liveShare) continue;
                }
                Turn live=saved.turnId()==null ? null : fileTurn(saved.turnId());
                if (live==null) visible.add(saved);
                else if ((live.response==null && saved.response!=null) ||
                         ((live.response==null || saved.response!=null)
                             && saved.commentary.complete().size()>live.commentary.complete().size()))
                    visible.set(visible.indexOf(live),saved);
            }
            visible.sort(java.util.Comparator.comparingLong(t -> t.created));
            return visible;
        }
        final Set<String> seen = new HashSet<>();
        // A result from a second installation can precede its outgoing projection.
        final Map<String,Map<String,StudioStore.Entry>> waiting = new LinkedHashMap<>();
        final Map<String,String> pendingFiles = new LinkedHashMap<>();
        // Drafts belong to this authorized installation and session, never
        // to the navigation path used to enter it. Retiring a grant drops them.
        String draft = "";
        StudioFiles attachment;
        int unread;
        Room(String id) { this.id = id; }
        void clearActivity() {
            for (Turn turn : turns) if (turn.phase != null) {
                turn.approval = null;
                turn.phase(null, 0);
                timelineChanged();
            }
        }
        Turn find(String id) {
            for (Turn turn : turns) if (turn.input != null && turn.input.id.equals(id)) return turn;
            return null;
        }
    }

    static final class Device {
        final String id, peer, transport, grant;
        final boolean legacy;
        String name, platform, error;
        volatile long expires;
        volatile boolean online = true;
        Map<String,String> sessions = new LinkedHashMap<>();
        // Display metadata cannot authorize a send or create a conversation.
        private Map<String,String> directoryTitles = new LinkedHashMap<>();
        private long directoryRevision;
        private static final java.util.regex.Pattern UUID = java.util.regex.Pattern.compile(
            "(?i)[0-9a-f]{8}-[0-9a-f]{4}-[0-9a-f]{4}-[0-9a-f]{4}-[0-9a-f]{12}");

        private static String usableTitle(String id, String raw) {
            String title = raw == null ? "" : raw.trim();
            return id.equalsIgnoreCase(title) && UUID.matcher(id).matches() ? "" : title;
        }

        boolean missingTitle(String id) {
            return usableTitle(id, sessions.get(id)).isEmpty() && !directoryTitles.containsKey(id);
        }

        String displayTitle(String id) {
            String title = directoryTitles.getOrDefault(id, usableTitle(id, sessions.get(id)));
            return title.isEmpty() ? "工作站会话" : title;
        }

        String conversationTitle(String id) {
            String label = name == null ? "" : name.trim();
            return displayTitle(id) + (label.isEmpty() ? "" : " · " + label);
        }

        boolean acceptTitles(JSONObject entry) { return acceptTitles(entry,false); }

        // Archive placeholders can use display names from the account directory.
        // This method never populates the task-authorizing sessions map.
        boolean acceptTitles(JSONObject entry, boolean historyOnly) {
            Object raw = entry.opt("revision");
            JSONObject titles = entry.optJSONObject("titles");
            if (!journaled() || (!active() && !(historyOnly && expires == 0)) || !id.equals(entry.opt("deviceId")) || !peer.equals(entry.opt("imUserId"))
                    || !(raw instanceof Long || raw instanceof Integer) || titles == null
                    || ((Number)raw).longValue() <= directoryRevision) return false;
            Map<String,String> next = new LinkedHashMap<>();
            java.util.Iterator<String> keys = titles.keys();
            while (keys.hasNext()) {
                String key = keys.next();
                if (!StudioFrame.validId(key) || !(titles.opt(key) instanceof String)) return false;
                String value = usableTitle(key,titles.optString(key));
                if (!value.isEmpty()) next.put(key,value);
            }
            directoryRevision = ((Number)raw).longValue();
            boolean changed = !directoryTitles.equals(next);
            directoryTitles = next;
            return changed;
        }

        final Map<String,Room> rooms = new LinkedHashMap<>();
        final Map<String,String> pending = new LinkedHashMap<>();
        String listing;

        Device(String id, String peer) { this(id, peer, "", "", true); }
        Device(String id, String peer, String transport, String grant, boolean legacy) {
            this.id = id;
            this.peer = peer;
            this.transport = transport;
            this.grant = grant;
            this.legacy = legacy;
        }
        boolean journaled() { return StudioRoutes.journaled(transport); }
        boolean active() { return expires > System.currentTimeMillis(); }
        Room room(String key) { return rooms.computeIfAbsent(key, Room::new); }

        StudioFrame list() throws IOException {
            if (!active() || listing != null) throw new IOException("设备不可用或正在刷新");
            StudioFrame frame = StudioFrame.list(id);
            pending.clear();
            listing = frame.id;
            error = null;
            return frame;
        }

        void clearActivity() {
            for (Room room : rooms.values()) room.clearActivity();
        }

        void timeout(String id) {
            if (!id.equals(listing)) return;
            listing = null;
            pending.clear();
            clearActivity();
            error = "未收到会话列表，请确认电脑在线后刷新。";
        }
    }

    final StudioHistory history = new StudioHistory();
    final Map<String,Device> devices = new LinkedHashMap<>();
    private String owner = "", human = "";
    private Room visible;
    boolean mock;

    void reset() {
        history.clear();
        for (Device d : devices.values()) d.clearActivity();
        devices.clear();
        visible = null;
        mock = false;
        owner = human = "";
    }

    // The production caller passes the authenticated endpoint provenance.
    void install(JSONObject data, String account, String login) throws Exception {
        install(data, account, login, !data.has("peers") && !data.has("delivery_version"));
    }

    void install(JSONObject data, String account, String login, boolean legacy) throws Exception {
        try {
            if (!legacy && (!login.equals(data.opt("self")) || data.optJSONObject("peers") == null
                || data.optLong("expires") <= System.currentTimeMillis()))
                throw new IOException("MaiIM 名录已失效");
            if (account.isEmpty() || login.isEmpty() || !"maistudio".equals(data.opt("app_id"))
                || !account.equals(data.opt("owner_id")) || !login.equals(data.opt("human")))
                throw new IOException("MaiStudio 账号不匹配");
            JSONObject im = data.optJSONObject("im");
            boolean local = (data.has("mock") && !Boolean.FALSE.equals(data.opt("mock")))
                || (im != null && im.has("mock") && !Boolean.FALSE.equals(im.opt("mock")));
            if (!account.equals(owner) || !login.equals(human) || local != mock) reset();
            owner = account;
            human = login;
            mock = local;
            Map<String,Device> fresh = new LinkedHashMap<>();
            Set<String> peers = new HashSet<>(), installations = new HashSet<>();
            JSONArray roster = data.getJSONArray("devices");
            for (int i = 0; i < roster.length(); ++i) {
                JSONObject row = roster.getJSONObject(i);
                Object expiry = row.opt("expires");
                if (!(expiry instanceof Long || expiry instanceof Integer)) throw new IOException("设备授权时间无效");
                long expires = ((Number) expiry).longValue();
                if (expires <= System.currentTimeMillis()) continue;
                String id = StudioFrame.string(row,"device_id"), peer = StudioFrame.string(row,"im_user_id");
                if (!StudioFrame.validDevice(id) || !StudioFrame.validId(peer) || peer.equals(login)
                    || !installations.add(id) || !peers.add(peer)) throw new IOException("MaiStudio 设备身份无效");
                String channel = row.has("transport") ? StudioFrame.string(row, "transport") : "";
                String grant = row.has("grant_id") ? StudioFrame.string(row, "grant_id") : "";
                StudioRoutes.verifyInstallation(data, id, peer, channel, grant, legacy);
                if (!StudioRoutes.selected(channel)) continue;
                Device device = devices.get(id);
                if (device == null || !peer.equals(device.peer) || !device.active()
                    || !channel.equals(device.transport) || !grant.equals(device.grant) || legacy != device.legacy)
                    device = new Device(id, peer, channel, grant, legacy);
                device.expires = expires;
                boolean online = !row.has("online") || Boolean.TRUE.equals(row.opt("online"));
                if (device.online != online)
                    for (Room room : device.rooms.values()) room.timelineChanged();
                device.online = online;
                device.name = StudioFrame.string(row,"device_name");
                device.platform = StudioFrame.string(row,"platform");
                if (device.name.trim().isEmpty() || !device.platform.matches("windows|mac|linux"))
                    throw new IOException("MaiStudio 设备信息无效");
                fresh.put(id, device);
            }
            for (Device d : devices.values())
                if (fresh.get(d.id) != d) d.clearActivity();
            devices.clear();
            devices.putAll(fresh);
        } catch (Exception failure) {
            reset();
            throw failure;
        }
    }

    void reading(Room room) {
        visible = room;
        if (room != null) room.unread = 0;
    }

    boolean current(Device device) {
        return device != null && device == devices.get(device.id) && device.active();
    }

    // The caller supplies SDK identities, never sender information inferred from metadata.
    boolean receive(String login, String sender, StudioFrame f, Download download) {
        Device d = devices.get(f.device);
        if (!current(d) || d.journaled() || !human.equals(login) || !d.peer.equals(sender)) return false;
        return apply(d, f, download);
    }

    // Only SDK-verified, already committed frames reach this projection.
    // Owner input copies are display-only, never submitted to a local agent.
    void project(Device device, StudioStore.Entry entry, boolean replay) {
        StudioFrame f = entry.frame;
        if (!current(device) || !device.journaled() || !device.id.equals(f.device)) return;
        Room room = device.room(f.session);
        if (room.pendingFiles.remove(f.id) != null) room.timelineChanged();
        if (entry.outgoing) {
            Turn turn = room.find(f.id);
            if (turn == null) {
                turn = new Turn(f);
                turn.created = entry.created;
                turn.upload = entry.original;
                turn.status = entry.status;
                room.turns.add(turn);
                room.timelineChanged();
            } else if (("未确认送达".equals(turn.status) || "发送中".equals(turn.status))
                    && !turn.status.equals(entry.status)) {
                turn.status = entry.status;
                room.timelineChanged();
            }
            Map<String,StudioStore.Entry> pending = room.waiting.remove(f.id);
            if (pending != null) for (StudioStore.Entry item : pending.values()) project(device, item, replay);
            return;
        }
        if (room.seen.contains(f.id)) return;
        // Discard transient replay even when the corresponding input has not
        // arrived. Queued replay must never be reclassified as live progress.
        if (replay && ("receipt".equals(f.kind) || ("progress".equals(f.kind) && f.commentary == null))) {
            room.seen.add(f.id);
            return;
        }
        if (f.desktopFile() && room.fileTurn(f.replyTo) == null) {
            Turn published = new Turn(null);
            published.desktopId = f.replyTo;
            published.created = entry.created;
            room.turns.add(published);
        }
        if (f.replyTo != null && !f.desktopFile() && !f.standaloneShare() && room.find(f.replyTo) == null) {
            room.waiting.computeIfAbsent(f.replyTo, k -> new LinkedHashMap<>()).put(f.id, entry);
            return;
        }
        int unread = room.unread;
        if (!apply(device, f, null, entry.original, entry.created)) return;
        if (entry.commandJSON != null && f.commentary != null) {
            Turn turn = room.fileTurn(f.replyTo);
            if (turn != null) for (StudioCommentary.Paragraph step : turn.commentary.complete()) {
                if (!step.key.equals(f.commentary.item) || !StudioToolDetail.allowed(device,step)) continue;
                try {
                    StudioToolDetail.Result value = new StudioToolDetail(device,room,turn,step,"")
                        .parse(new StudioPhone.Reply(200,new JSONObject(entry.commandJSON)));
                    if (value.available()) step.received = value;
                } catch (Exception invalid) { /* Never let a broken private value hide the public card. */ }
            }
        }
        if (replay) room.unread = unread;
    }

    boolean apply(Device d, StudioFrame f, Download download) {
        return apply(d, f, download, null, System.currentTimeMillis());
    }

    private boolean apply(Device d, StudioFrame f, Download download, StudioFiles original, long created) {
        Room room = d.rooms.get(f.session);
        if (room != null && room.seen.contains(f.id)) return false;
        switch (f.kind) {
            case "changed":
                d.listing = null;
                d.pending.clear();
                break;
            case "session":
            case "end":
                if (d.listing == null || !d.listing.equals(f.replyTo)) return false;
                if ("end".equals(f.kind)) {
                    d.sessions = new LinkedHashMap<>(d.pending);
                    // A live list supersedes cached titles only after its matching end.
                    for (String id : d.sessions.keySet())
                        if (!Device.usableTitle(id,d.sessions.get(id)).isEmpty()) d.directoryTitles.remove(id);
                    d.listing = null;
                    d.pending.clear();
                } else {
                    d.pending.put(f.session, f.text.substring(0, f.text.offsetByCodePoints(0,
                        Math.min(100, f.text.codePointCount(0, f.text.length())))));
                }
                break;
            case "attachment":
                if (f.file == null || (download == null && original == null)) return false;
                if (room == null && !f.standaloneShare()) return false;
                room = d.room(f.session);
                Turn parent = f.standaloneShare() ? new Turn(null) : room.find(f.replyTo);
                if (parent == null) return false;
                if (f.standaloneShare()) room.turns.add(parent);
                Shared shared = new Shared(f, download);
                shared.created = created;
                shared.local = original;
                parent.files.add(shared);
                if (visible != room) room.unread++;
                break;
            default:
                Turn turn = room == null ? null : f.desktopFile() ? room.fileTurn(f.replyTo) : room.find(f.replyTo);
                if (turn == null) return false;
                // Progress can be delivered after the terminal result. Insert
                // the complete paragraph before that result without reopening it.
                if (f.commentary != null) {
                    if (!turn.commentary.add(f.commentary,created)) return false;
                    break;
                }
                if (turn.response != null) return false;
                switch (f.kind) {
                    case "receipt":
                        if (turn.status.equals("发送中") || turn.status.equals("已发送，等待回执")
                            || turn.status.equals("未确认送达")) {
                            turn.status = "已接收";
                            turn.phase(MessageActivityPresentation.Kind.WORKING,created);
                        }
                        break;
                    case "progress":
                        try {
                            JSONObject progress = new JSONObject(f.text);
                            String state = progress.getString("state");
                            JSONObject requested = progress.optJSONObject("approval");
                            // A stale envelope with a new delivery id must not even
                            // restart the waiting indicator after another client acted.
                            if (requested != null && turn.closedApprovals.contains(requested.optString("id"))) break;
                            switch (state) {
                                case "running": case "item":
                                    String kind = progress.optString("kind");
                                    boolean tool = "item".equals(state) && ("command".equals(kind)
                                        || "diff".equals(kind) || "tool".equals(kind));
                                    turn.status = "执行中";
                                    turn.phase(tool ? MessageActivityPresentation.Kind.TOOL
                                        : MessageActivityPresentation.Kind.WORKING, created);
                                    break;
                                case "question": case "approval":
                                    turn.status = "question".equals(state) ? "请在电脑上回答" : "请在电脑上审批";
                                    turn.phase(MessageActivityPresentation.Kind.WAITING_FOR_APPROVAL,created);
                                    break;
                                default: return false;
                            }
                            // A history final can precede a delayed live progress frame.
                            if ((progress.has("approval") || progress.has("approvalClosed"))
                                    && room.history.stream().noneMatch(saved -> saved.response != null
                                        && f.replyTo.equals(saved.turnId())))
                                StudioApproval.progress(d, turn, progress);
                        } catch (Exception invalid) { return false; }
                        break;
                    case "result": case "error":
                        turn.status = "result".equals(f.kind) ? "已完成" : "失败";
                        turn.phase(null, 0);
                        turn.approval = null;
                        turn.closedApprovals.clear();
                        turn.response = f.text;
                        turn.responseId = f.id;
                        // Only an exact result marker refers to a separate final
                        // paragraph. Ordinary replies can contain the same text.
                        if ("result".equals(f.kind) && "已完成（长答复见分段消息）".equals(f.text)
                                && f.id.startsWith("end-final-") && f.id.length() > "end-final-".length())
                            turn.longItem = f.id.substring("end-".length());
                        turn.answered = created;
                        if (visible != room) room.unread++;
                        break;
                    default: return false;
                }
        }
        Room target = d.room(f.session);
        target.seen.add(f.id);
        if (!"session".equals(f.kind) && !"end".equals(f.kind) && !"changed".equals(f.kind))
            target.timelineChanged();
        return true;
    }
}

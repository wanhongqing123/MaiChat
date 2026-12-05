// 文件作用：从原消息生成可折叠的 IM 显示行；不改历史、未读、远端 ID 或工具执行状态。
package com.kongshang.maichat;

import java.util.ArrayList;
import java.util.Collections;
import java.util.HashMap;
import java.util.HashSet;
import java.util.LinkedHashMap;
import java.util.List;
import java.util.Map;
import java.util.Set;
import org.json.JSONArray;

final class ChatMessageRows {
    static final class Group {
        final String key, title;
        final List<RemoteIMMessage> members;
        final boolean expanded;
        Group(String key, List<RemoteIMMessage> values, List<RemoteIMToolCard> cards, boolean expanded) {
            this.key = key; this.members = Collections.unmodifiableList(new ArrayList<>(values)); this.expanded = expanded;
            boolean running = false, failed = false, unknown = false, deliveryFailed = false;
            Map<String, Integer> tools = new LinkedHashMap<>();
            for (int i = 0; i < cards.size(); i++) {
                RemoteIMToolCard card = cards.get(i);
                running |= card.phase.equals("running"); failed |= card.phase.equals("failed");
                unknown |= !card.phase.equals("running") && !card.phase.equals("failed") && !card.phase.equals("completed");
                tools.put(card.tool, tools.getOrDefault(card.tool, 0) + 1);
                RemoteIMMessage message = values.get(i);
                deliveryFailed |= message.direction() == RemoteIMMessage.Direction.OUTGOING && message.status() == RemoteIMMessage.Status.FAILED;
            }
            StringBuilder text = new StringBuilder("工具调用 ").append(cards.size()).append(" 次，")
                .append(running ? "运行中" : failed ? "有失败" : unknown ? "状态未知" : "已完成");
            for (Map.Entry<String, Integer> tool : tools.entrySet()) text.append(" · ").append(tool.getKey()).append(" ×").append(tool.getValue());
            if (deliveryFailed) text.append(" · 发送失败");
            title = text.toString();
        }
        boolean contains(String id) { for (RemoteIMMessage member : members) if (member.id().equals(id)) return true; return false; }
    }
    static final class Row {
        final RemoteIMMessage message;
        final RemoteIMToolCard card;
        final Group group;
        Row(RemoteIMMessage message, RemoteIMToolCard card) { this.message = message; this.card = card; group = null; }
        Row(Group group) { this.group = group; message = null; card = null; }
        String key() { return group == null ? message.id() : group.key; }
        String anchor() { return group == null ? message.id() : group.members.get(0).id(); }
    }
    private static final class Disclosure {
        final long revision; final boolean expanded;
        Disclosure(long revision, boolean expanded) { this.revision = revision; this.expanded = expanded; }
    }
    private final Map<String, Disclosure> choices = new HashMap<>();
    private final Map<String, Group> groups = new HashMap<>();
    private final List<Row> rows = new ArrayList<>();
    private List<RemoteIMMessage> messages = Collections.emptyList();
    private String scope = "", owner = "", peer = "";
    private long revision;

    List<Row> rows() { return rows; }
    void update(List<RemoteIMMessage> values, String scope, String owner, String peer) {
        scope = clean(scope); owner = clean(owner); peer = clean(peer);
        if (!this.scope.equals(scope) || !this.owner.equals(owner) || !this.peer.equals(peer)) { choices.clear(); revision = 0; }
        this.scope = scope; this.owner = owner; this.peer = peer; messages = values;
        Set<String> present = new HashSet<>(); for (RemoteIMMessage message : values) present.add(message.id());
        choices.keySet().retainAll(present);
        rebuild();
    }
    boolean toggle(String key) {
        Group group = groups.get(key);
        if (group == null) return false;
        choose(group, !group.expanded); rebuild(); return true;
    }
    boolean reveal(String id) {
        for (Group group : groups.values()) if (group.contains(id) && !group.expanded) {
            choose(group, true); rebuild(); return true;
        }
        return false;
    }
    private void choose(Group group, boolean expanded) {
        Disclosure choice = new Disclosure(++revision, expanded);
        for (RemoteIMMessage member : group.members) choices.put(member.id(), choice);
    }
    private void rebuild() {
        rows.clear(); groups.clear();
        List<RemoteIMMessage> run = new ArrayList<>(); List<RemoteIMToolCard> cards = new ArrayList<>();
        String identity = "", task = "";
        for (RemoteIMMessage message : messages) {
            RemoteIMToolCard card = RemoteIMToolCard.read(message, scope, owner, peer);
            boolean eligible = card != null && card.groups(message);
            String nextIdentity = eligible ? new JSONArray().put(card.identity).put(message.direction().name())
                .put(message.fromUserId()).put(message.toUserId()).toString() : "";
            if (!eligible || (!run.isEmpty() && (!identity.equals(nextIdentity)
                || (!task.isEmpty() && !card.taskId.isEmpty() && !task.equals(card.taskId))))) {
                finish(run, cards, identity, task); run.clear(); cards.clear(); identity = ""; task = "";
            }
            if (!eligible) { rows.add(new Row(message, card)); continue; }
            if (run.isEmpty()) identity = nextIdentity;
            if (task.isEmpty()) task = card.taskId;
            run.add(message); cards.add(card);
        }
        finish(run, cards, identity, task);
    }
    private void finish(List<RemoteIMMessage> run, List<RemoteIMToolCard> cards, String identity, String task) {
        if (run.isEmpty()) return;
        // Even one call has a collapsed summary. Only cards with complete scoped
        // identities enter this run; legacy or boundary messages stay standalone.
        String key = "tool-group:" + new JSONArray().put(scope).put(owner).put(peer).put(identity).put(task).put(run.get(0).id());
        Disclosure choice = new Disclosure(0, false);
        // A newly prepended page can change the first member. The newest explicit
        // choice among existing members still owns the enlarged or split run.
        for (RemoteIMMessage member : run) {
            Disclosure prior = choices.get(member.id()); if (prior != null && prior.revision > choice.revision) choice = prior;
        }
        Group group = new Group(key, run, cards, choice.expanded); groups.put(key, group); rows.add(new Row(group));
        for (RemoteIMMessage member : run) choices.put(member.id(), choice);
        if (group.expanded) for (int i = 0; i < run.size(); i++) rows.add(new Row(run.get(i), cards.get(i)));
    }
    private static String clean(String value) { return value == null ? "" : value; }
}

package com.kongshang.maichat;

import android.app.AlertDialog;
import android.widget.EditText;
import android.widget.Toast;
import java.util.ArrayList;
import java.util.List;
import java.util.UUID;
import java.util.concurrent.CompletableFuture;
import org.json.JSONArray;
import org.json.JSONObject;

// Explicit opt-in only. No chat selection or draft can implicitly forward a
// message. The recipient chooses an online session from the signed-in catalog.
final class SessionRelayMenu {
    private final MainActivity host;
    private final RemoteIMSessionController controller;
    private final String peer;
    private final SessionRelay relay;

    SessionRelayMenu(MainActivity host, RemoteIMSessionController controller, String peer) {
        this.host = host;
        this.controller = controller;
        this.peer = peer;
        this.relay = controller.relayForFriend(peer);
    }

    private boolean current() {
        return relay != null && host.isHostToolForeground() && relay == controller.relayForFriend(peer);
    }

    private void note(String message) {
        if (current()) Toast.makeText(host, message, Toast.LENGTH_LONG).show();
    }

    void show() {
        if (!current()) return;
        relay.list(peer).whenComplete((reply, error) -> host.runOnUiThread(() -> {
            if (!current()) return;
            if (error != null) { note("无法读取转交授权"); return; }
            List<String> labels = new ArrayList<>();
            List<Runnable> actions = new ArrayList<>();
            labels.add("授权好友向我的远端会话发送文字"); actions.add(this::selectTarget);
            addShares(reply.optJSONArray("grants"), false, labels, actions);
            addShares(reply.optJSONArray("mine"), true, labels, actions);
            new AlertDialog.Builder(host).setTitle("好友会话转交")
                .setItems(labels.toArray(new String[0]), (dialog, which) -> {
                    if (current()) actions.get(which).run();
                }).setNegativeButton("取消", null).show();
        }));
    }

    private void addShares(JSONArray values, boolean mine, List<String> labels, List<Runnable> actions) {
        for (int i = 0; values != null && i < values.length(); i++) {
            JSONObject item = values.optJSONObject(i);
            if (item == null || item.optLong("expires") <= System.currentTimeMillis()) continue;
            String share = item.optString("share"), label = item.optString("label");
            if (share.isEmpty() || label.isEmpty()) continue;
            labels.add((mine ? "撤销授权 · " : "转交文字 · ") + label);
            actions.add(() -> {
                if (!mine) {
                    UUID id = UUID.randomUUID();
                    input("向“" + label + "”转交文字", "仅转交本次输入的文字", "发送",
                        text -> relay.prepare(peer, share, id, text));
                } else new AlertDialog.Builder(host).setTitle("撤销“" + label + "”的授权？")
                    .setPositiveButton("撤销", (dialog, which) -> {
                        if (current()) observe(relay.revoke(peer, share));
                    }).setNegativeButton("取消", null).show();
            });
        }
    }

    private void selectTarget() {
        if (!current()) return;
        JSONArray rows = AIAssistantController.shared(host).state.data.optJSONArray("sessions");
        List<String> labels = new ArrayList<>();
        List<JSONObject> choices = new ArrayList<>();
        for (int i = 0; rows != null && i < rows.length(); i++) {
            JSONObject row = rows.optJSONObject(i);
            if (row == null || !row.optBoolean("online") || row.optString("device_slot").isEmpty()
                    || row.optString("login_session_id").isEmpty() || row.optString("id").isEmpty()) continue;
            String epoch = row.optString("id").startsWith("hcx_") ? "invoke_epoch" : "session_epoch";
            if (row.optString(epoch).isEmpty()) continue;
            try { choices.add(new JSONObject(row.toString())); } catch (Exception invalid) { continue; }
            labels.add(row.optString("device_name") + " · " + row.optString("title", "会话"));
        }
        if (choices.isEmpty()) { note("没有可授权的在线远端会话"); return; }
        new AlertDialog.Builder(host).setTitle("选择自己其他设备上的会话")
            .setItems(labels.toArray(new String[0]), (dialog, which) -> {
                if (current()) input(labels.get(which), "输入别名。15 分钟内好友可转交文字并收到文字结果，不含控制、附件和历史。",
                    "授权 15 分钟", label -> relay.grant(peer, label, choices.get(which)));
            }).setNegativeButton("取消", null).show();
    }

    private void input(String title, String explanation, String action,
                       java.util.function.Function<String, CompletableFuture<?>> operation) {
        EditText field = new EditText(host);
        new AlertDialog.Builder(host).setTitle(title).setMessage(explanation).setView(field)
            .setPositiveButton(action, (dialog, which) -> {
                String text = field.getText().toString();
                if (current() && !text.trim().isEmpty()) observe(operation.apply(text));
            }).setNegativeButton("取消", null).show();
    }

    private void observe(CompletableFuture<?> result) {
        result.whenComplete((value, error) -> host.runOnUiThread(() ->
            note(error != null || Boolean.FALSE.equals(value) ? "本次未确认，未重发" : "操作已提交")));
    }
}

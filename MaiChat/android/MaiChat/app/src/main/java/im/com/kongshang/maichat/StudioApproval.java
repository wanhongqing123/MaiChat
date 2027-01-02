package com.kongshang.maichat;

import java.util.regex.Pattern;
import org.json.JSONObject;

// A live capability, never an executable command or a saved chat action.
// The device instance binds the roster grant. The turn binds the original
// input, which can differ from the runtime's internal turnId.
final class StudioApproval {
    private static final Pattern ID = Pattern.compile("[a-f0-9]{8}(-[a-f0-9]{4}){3}-[a-f0-9]{12}");
    final StudioInbox.Device device;
    final StudioInbox.Turn turn;
    final String id, command, cwd, reason;
    final long expires;
    boolean submitted;
    String feedback = "";

    private StudioApproval(StudioInbox.Device device, StudioInbox.Turn turn, JSONObject data, long expires) {
        this.device = device;
        this.turn = turn;
        this.expires = expires;
        id = data.optString("id");
        command = data.optString("command");
        cwd = data.optString("cwd");
        reason = data.optString("reason");
    }

    // Recheck on the mail thread immediately before POST. A queued worker
    // can outlive the screen, a competing decision, or this authorization.
    boolean active() {
        return turn.approval == this && device.active() && device.online && expires > System.currentTimeMillis();
    }

    static void progress(StudioInbox.Device device, StudioInbox.Turn turn, JSONObject event) {
        if (!device.journaled() || !StudioFrame.validId(device.grant) || turn.input == null) return;
        String close = event.optString("approvalClosed");
        if (ID.matcher(close).matches()) {
            turn.closedApprovals.add(close);
            if (turn.approval != null && close.equals(turn.approval.id)) turn.approval = null;
        }
        JSONObject data = event.optJSONObject("approval");
        if (!"approval".equals(event.opt("state")) || data == null || !(event.opt("turnId") instanceof String)
                || event.optString("turnId").trim().isEmpty()) return;
        String id = data.optString("id");
        Object deadline = data.opt("expiresAt");
        if (!ID.matcher(id).matches() || turn.closedApprovals.contains(id)
                || (turn.approval != null && id.equals(turn.approval.id))
                || !(data.opt("command") instanceof String) || data.optString("command").trim().isEmpty()
                || data.optString("command").indexOf('\0') >= 0
                || (data.has("cwd") && !(data.opt("cwd") instanceof String))
                || (data.has("reason") && !(data.opt("reason") instanceof String))
                || !(deadline instanceof Long || deadline instanceof Integer)
                || ((Number) deadline).longValue() <= System.currentTimeMillis()) return;
        if (turn.approval != null) turn.closedApprovals.add(turn.approval.id);
        turn.approval = new StudioApproval(device, turn, data, ((Number) deadline).longValue());
    }
}

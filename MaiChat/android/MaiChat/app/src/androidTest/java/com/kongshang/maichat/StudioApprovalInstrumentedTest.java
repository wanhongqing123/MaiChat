package com.kongshang.maichat;

import static org.junit.Assert.*;
import java.io.IOException;
import java.util.ArrayList;
import java.util.List;
import org.json.JSONObject;
import org.junit.Test;

// Real JNI create/send with a synthetic network boundary. No credentials,
// model request or actual command execution is required.
public final class StudioApprovalInstrumentedTest {
    @Test public void sdkBindsDecisionToOriginalGrant() throws Exception {
        long expires = System.currentTimeMillis() + 60000;
        StudioInbox.Device device = new StudioInbox.Device("pc", "im-pc", "maiim", "original", false);
        device.expires = expires;
        StudioInbox.Turn turn = new StudioInbox.Turn(StudioFrame.input("pc", "room", "hello", null));
        String id = java.util.UUID.randomUUID().toString();
        StudioApproval.progress(device, turn, new JSONObject().put("state", "approval").put("turnId", "runtime")
            .put("approval", new JSONObject().put("id", id).put("command", "echo test").put("expiresAt", expires)));
        StudioFrame decision = StudioFrame.decision(turn.approval, true);
        JSONObject roster = new JSONObject().put("self", "phone").put("human", "phone").put("expires", expires)
            .put("peers", new JSONObject().put("pc", "im-pc"));
        List<JSONObject> requests = new ArrayList<>();
        StudioPhone.Mail mail = (op, body) -> {
            assertEquals("send", op);
            requests.add(body);
            return new StudioPhone.Reply(200, new JSONObject().put("ok", true).put("id", "stored"));
        };
        for (String grant : new String[]{"original", "replacement"}) {
            roster.put("grants", new JSONObject().put("pc", grant));
            try (MaiIMAdapter adapter = new MaiIMAdapter(roster, mail, null, () -> true)) {
                adapter.send(decision, null, () -> true);
                assertEquals("original", grant);
            } catch (IOException retired) {
                if (!"replacement".equals(grant)) throw retired;
                assertEquals("审批已失效", retired.getMessage());
            }
        }
        assertEquals(1, requests.size());
        JSONObject request = requests.get(0);
        assertEquals("original", request.getString("target_grant"));
        assertFalse(request.has("attachment"));
        JSONObject frame = request.getJSONObject("frame");
        assertEquals(9, frame.length());
        assertEquals("approval_decision", frame.getString("kind"));
        assertEquals("allow_once", frame.getString("text"));
        assertEquals(turn.input.id, frame.getString("replyTo"));
        assertEquals(id, frame.getString("approvalId"));
    }
}

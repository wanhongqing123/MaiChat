package com.kongshang.maichat;

import static org.junit.Assert.*;
import org.json.JSONArray;
import org.json.JSONObject;
import org.junit.Test;

// Identical installation labels must not affect negotiated delivery.
public final class UnifiedIMTest {
    static JSONObject device(String id, String transport) throws Exception {
        return new JSONObject().put("device_id", id).put("device_name", "same")
            .put("platform", "mac").put("im_user_id", "im-" + id).put("expires", 4102444800000L)
            .put("transport", transport).put("grant_id", "g-" + id);
    }
    static JSONObject roster() throws Exception {
        return new JSONObject().put("app_id", "maistudio").put("owner_id", "A")
            .put("human", "u").put("self", "u").put("expires", 4102444800000L)
            .put("delivery_version", 2).put("peers", new JSONObject().put("D", "im-D"))
            .put("grants", new JSONObject().put("D", "g-D"))
            .put("devices", new JSONArray().put(device("D", "maiim")).put(device("T", "tencent")));
    }

    @Test public void unknownChannelCannotBecomeLegacyTencent() throws Exception {
        StudioInbox inbox = new StudioInbox();
        JSONObject data = roster();
        data.getJSONArray("devices").getJSONObject(0).put("transport", "unknown");
        assertThrows(Exception.class, () -> inbox.install(data, "A", "u"));
        assertTrue(inbox.devices.isEmpty());
    }

    @Test public void replacementGrantRetiresPreviousRoom() throws Exception {
        StudioInbox inbox = new StudioInbox();
        JSONObject data = roster();
        inbox.install(data, "A", "u");
        StudioInbox.Device previous = inbox.devices.get("D");
        previous.room("42").unread = 3;
        data.getJSONObject("grants").put("D", "replacement");
        data.getJSONArray("devices").getJSONObject(0).put("grant_id", "replacement");
        inbox.install(data, "A", "u");
        assertFalse(inbox.current(previous));
        assertTrue(inbox.devices.get("D").rooms.isEmpty());
    }

    @Test public void onlyExplicitRoster404MayUseLegacyDiscovery() throws Exception {
        for (int status : new int[]{200,401,403,404,409,429,500,503}) {
            int[] legacy = {0};
            StudioPhone phone = new StudioPhone((path,method,body) -> {
                assertEquals("auth/studio/devices",path);
                legacy[0]++;
                return roster();
            },(op,body) -> new StudioPhone.Reply(status,roster()));
            if (status == 200 || status == 404) assertEquals(status,phone.roster().status);
            else assertThrows(java.io.IOException.class, phone::roster);
            assertEquals(status == 404 ? 1 : 0, legacy[0]);
        }
        StudioPhone offline = new StudioPhone((path,method,body) -> { throw new AssertionError("fallback"); },
            (op,body) -> { throw new java.io.IOException("offline"); });
        assertThrows(java.io.IOException.class,offline::roster);
    }

    @Test public void missingOrConflictingRouteAndWrongIngressAreRejected() throws Exception {
        StudioInbox inbox = new StudioInbox();
        JSONObject data = roster();
        JSONObject row = data.getJSONArray("devices").getJSONObject(0);
        row.remove("transport");
        assertThrows(Exception.class, () -> inbox.install(data,"A","u",false));
        row.put("transport","tencent");
        assertThrows(Exception.class, () -> inbox.install(data,"A","u",false));
        row.put("transport","maiim");
        assertThrows(Exception.class, () -> inbox.install(data,"A","u",true));
        inbox.install(data,"A","u",false);
        StudioInbox.Device d = inbox.devices.get("D");
        StudioFrame input = StudioFrame.input("D","room","task",null);
        d.room("room").turns.add(new StudioInbox.Turn(input));
        JSONObject fake = input.outgoing();
        JSONObject owner = fake.getJSONObject("from");
        fake.put("from",fake.getJSONObject("to")).put("to",owner).put("id","answer")
            .put("kind","result").put("replyTo",input.id);
        // The original input header cannot also identify a desktop result.
        assertThrows(java.io.IOException.class, () -> StudioFrame.decode(fake,null,false));
        fake.getJSONObject("conversation").put("kind","result").put("id","answer").put("state","completed");
        // A correctly framed reply must still be rejected on the wrong route.
        assertFalse(inbox.receive("u","im-D",StudioFrame.decode(fake,null,false),null));
        assertNull(d.room("room").turns.get(0).response);
        assertEquals(0,d.room("room").unread);
    }

    @Test public void attachmentUsesOriginalFrameAndOnlyLegacyEnvelopeHas1000ByteLimit() throws Exception {
        StudioFrame.Attachment info = new StudioFrame.Attachment("a.csv","file",StudioFrame.MAX_FILE);
        StudioFrame frame = StudioFrame.input("D","s","中".repeat(400),info);
        assertThrows(java.io.IOException.class,frame::encode);
        assertEquals(frame.id,frame.outgoing().getString("id"));
        assertFalse(frame.outgoing().has("studio"));
        assertEquals("a.csv",frame.attachment().getString("name"));
        assertThrows(java.io.IOException.class,
            () -> new StudioFrame.Attachment("bad.csv","file",StudioFrame.MAX_FILE+1));
    }
}

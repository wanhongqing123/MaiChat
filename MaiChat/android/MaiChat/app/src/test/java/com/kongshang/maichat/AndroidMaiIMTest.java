// Contract tests for the Android translation boundary. No account, storage or network.
package com.kongshang.maichat;

import static org.junit.Assert.*;
import org.json.JSONArray;
import org.json.JSONObject;
import org.junit.Test;

public final class AndroidMaiIMTest {
    private JSONObject owner() throws Exception {
        return new JSONObject().put("device_slot","mac").put("login_session_id","owner")
            .put("id","room").put("session_epoch","epoch").put("invoke_epoch","grant")
            .put("maiim_controls",1).put("maiim_parts",1);
    }

    private AndroidMaiIM.Request request(JSONObject op) throws Exception {
        return new AndroidMaiIM.Request(owner(),"room",op,"callback");
    }

    @Test public void orderedReferencesAndQuoteKeepTheirStableIdentity() throws Exception {
        JSONArray refs = new JSONArray().put(new JSONObject().put("attachment_id","first"))
            .put(new JSONObject().put("attachment_id","second"));
        AndroidMaiIM.Request r = request(new JSONObject().put("action","prompt").put("requestId","original")
            .put("text","").put("quoteMessageId","quote").put("attachments",refs));
        assertEquals("session.submit", r.op);
        assertEquals("original", r.id);
        assertEquals("quote", r.body.getString("quoteMessageId"));
        assertEquals(refs.toString(),r.body.getJSONArray("attachments").toString());
        AndroidMaiIM.Pending pending = new AndroidMaiIM.Pending(r,"viewer");
        assertFalse(pending.query().has("attachments"));
        assertFalse(pending.query().has("text"));
        JSONObject input = pending.source().put("id",91).put("kind","session.input")
            .put("payload",r.body.put("action","stop")).put("to_login_session_id","owner");
        JSONObject action = AndroidMaiIM.ownerAction(input,"owner");
        assertEquals("prompt",action.getString("action"));
        assertEquals("original",action.getString("requestId"));
        assertEquals(refs.toString(),action.getJSONArray("attachments").toString());
        assertThrows(java.io.IOException.class,()->AndroidMaiIM.ownerAction(input,"replaced"));
        JSONObject missing = AndroidMaiIM.commit(input,action,new JSONObject().put("ok",true));
        assertTrue(missing.getJSONObject("result").getBoolean("delivery_unknown"));
        JSONObject accepted = AndroidMaiIM.commit(input,action,new JSONObject().put("ok",true)
            .put("user_message_id","official").put("error","private"));
        assertFalse(accepted.toString().contains("private"));
        JSONObject packet = new JSONObject().put("request_id",r.id).put("state","received")
            .put("result",accepted.getJSONObject("result")).put("session_epoch","epoch");
        assertEquals("callback",pending.verified(pending.source(),packet,"viewer").getString("command_id"));
        assertNull(pending.verified(pending.source(),packet,"other"));
        assertNull(pending.verified(pending.source().put("from_slot","windows"),packet,"viewer"));
        assertNull(pending.verified(null,new JSONObject().put("state","accepted"),"viewer"));
        assertNull(pending.verified(pending.source(),packet.put("session_epoch","expired"),"viewer"));
    }

    @Test public void unknownReceiptStaysUncertainAndCannotCrossEpochs() throws Exception {
        AndroidMaiIM.Pending pending = new AndroidMaiIM.Pending(
            request(new JSONObject().put("action", "prompt").put("text", "test")), "viewer");
        JSONObject packet = new JSONObject().put("request_id", pending.id).put("state", "unknown")
            .put("result", new JSONObject().put("ok", false).put("delivery_unknown", true));
        assertTrue(pending.verified(null, packet, "viewer").getJSONObject("result").getBoolean("unknown"));
        assertNull(pending.verified(null, packet.put("session_epoch", "previous"), "viewer"));
        assertNull(pending.verified(pending.source(), packet, "viewer"));
    }

    @Test public void onlyExactAppliedControlsSettle() throws Exception {
        for (String name : new String[]{"permission","answer","stop"}) {
            String target = name.equals("stop") ? "turn" : "question";
            JSONObject action = new JSONObject().put("action",name).put("id","question")
                .put("turnId","turn").put("decision","approved").put("text","yes");
            AndroidMaiIM.Request r = request(action);
            assertEquals("session.control",r.op);
            assertEquals(target,r.body.getString("target_id"));
            assertEquals(name.equals("answer"),r.body.has("text"));
            assertEquals(name.equals("permission"),r.body.has("decision"));
            AndroidMaiIM.Pending p = new AndroidMaiIM.Pending(r,"viewer");
            JSONObject result = new JSONObject().put("action",name).put("target_id",target)
                .put("ok",true).put("question_id","question");
            JSONObject packet = new JSONObject().put("request_id",r.id).put("state","applied").put("result",result);
            assertNotNull(p.verified(null,packet,"viewer"));
            assertNull(p.verified(null,packet.put("state","accepted"),"viewer"));
            result.put("target_id","replacement");
            assertNull(p.verified(null,packet.put("state","applied"),"viewer"));
            assertThrows(java.io.IOException.class,()->new AndroidMaiIM.Request(
                owner().put("maiim_controls",0),"room",action,"c"));
        }
    }

    @Test public void actionsAndLegacyDevicesSelectExactlyOneTransport() throws Exception {
        for (String name : new String[]{"get_session","set_model","rename","get_tool_detail",
                "session_task_list","session_task_create","session_task_update","session_task_get",
                "session_task_cancel","prepare_image","steer","session_create","session_delete","session_set_workspace"}) {
            JSONObject op = new JSONObject().put("action",name).put("requestId","intent");
            AndroidMaiIM.Request request = request(op);
            assertEquals("session.invoke",request.op);
            assertEquals("grant",request.body.getString("invoke_epoch"));
            assertEquals("callback",request.body.getString("callback_id"));
            assertEquals("intent",request.body.getString("request_id"));
        }
        JSONObject op = new JSONObject().put("action","prompt").put("text","hello");
        assertEquals("session.invoke",new AndroidMaiIM.Request(owner(),"hcx_room",op,"r").op);
        JSONObject old = owner();
        old.remove("invoke_epoch"); old.remove("session_epoch");
        assertEquals("send",new AndroidMaiIM.Request(old,"room",op,"r").op);
    }

    @Test public void explicitCursorResetAndTombstoneReplaceOnlyTheRemoteWindow() throws Exception {
        AIAssistantMessagePages pages = new AIAssistantMessagePages(true);
        AIAssistantMessagePages.Ticket selected = pages.select("owner");
        JSONObject first = new JSONObject().put("id","a").put("role","user");
        JSONObject second = new JSONObject().put("id","b").put("role","user");
        pages.acceptSnapshot(selected,new JSONObject().put("next_before","a")
            .put("messages",new JSONArray().put(first).put(second)));
        assertTrue(pages.hasOlder());
        pages.acceptSnapshot(selected,new JSONObject().put("messages",new JSONArray()).put("deleted",new JSONArray().put("a")));
        assertEquals(1,pages.messages().length());
        AIAssistantMessagePages.Ticket stale = pages.beginOlder();
        pages.acceptSnapshot(selected,new JSONObject().put("mode","reset").put("next_before","")
            .put("messages",new JSONArray().put(first)));
        assertFalse(pages.hasOlder());
        assertFalse(pages.acceptOlder(stale,new JSONArray().put(second)));
        assertEquals("a",pages.messages().getJSONObject(0).getString("id"));
    }
}

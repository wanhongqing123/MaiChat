package com.kongshang.maichat;

import static org.junit.Assert.assertFalse;
import static org.junit.Assert.assertTrue;
import org.json.JSONArray;
import org.json.JSONObject;
import org.junit.Test;

/** Desktop history ordering and the live execution turn use distinct identifiers. */
public final class OwnedTurnFenceTest {
    @Test public void desktopDisplayOrderDoesNotRejectTheNextNativeTurn() throws Exception {
        AIAssistantMessagePages page = new AIAssistantMessagePages(true);
        AIAssistantMessagePages.Ticket ticket = page.select("windows:owned:session");
        String first = "019a0000-0000-7000-8000-000000000000";
        String next = "019a0000-0000-7000-8000-000000000001";
        String display = "cx0001797173155000_1_" + "a".repeat(64);
        JSONObject row = new JSONObject().put("id", display).put("turnId", first)
            .put("role", "assistant").put("completed", 12).put("active", false)
            .put("parts", new JSONArray());
        JSONArray rows = new JSONArray().put(row);
        JSONObject idle = new JSONObject().put("busy", false).put("messages", rows);
        page.acceptSnapshot(ticket, idle);
        page.observeOwnerIdle(rows);
        assertTrue(page.isConfirmedEndedTurn(first));
        assertFalse("A new turn must not be compared with the display cursor", page.isConfirmedEndedTurn(next));
        assertFalse("Late history of the old turn must not end the current one",
            page.initialHistoryAdvancesCurrent(idle, next));
        assertTrue(page.initialHistoryAdvancesCurrent(idle, first));
        page.reset();
        row.remove("turnId");
        page.observeOwnerIdle(rows);
        assertFalse(page.isConfirmedEndedTurn(next));
        row.put("turnId", JSONObject.NULL);
        page.observeOwnerIdle(rows);
        assertFalse(page.isConfirmedEndedTurn(next));
        row.put("id", "msg_002");
        page.observeOwnerIdle(rows);
        assertTrue(page.isConfirmedEndedTurn("msg_002"));
        assertFalse(page.isConfirmedEndedTurn("msg_003"));
    }
}

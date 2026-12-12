package com.kongshang.maichat;

import static org.junit.Assert.*;
import org.json.JSONArray;
import org.json.JSONObject;
import org.junit.Test;

public final class MaiCodexConversationPageTest {
    private JSONObject message(String id, String text) throws Exception {
        return new JSONObject().put("id", id).put("role", "assistant").put("created", 1)
            .put("parts", new JSONArray().put(new JSONObject().put("id", id + "-part").put("kind", "text").put("text", text)));
    }
    @Test public void aQueuedRequestOrUnrelatedReceiptCannotClearTheDraft() throws Exception {
        MaiCodexConversationPage page = new MaiCodexConversationPage("original-thread");
        page.draft = "owned draft"; page.beginInput("original-request", page.draft);
        page.apply(new JSONObject().put("type", "activity").put("busy", true).put("turnId", "turn"));
        assertEquals("owned draft", page.draft);
        page.apply(new JSONObject().put("type", "receipt").put("requestId", "other-request").put("messageId", "other"));
        assertEquals("owned draft", page.draft);
        assertTrue(page.sending());
        page.apply(new JSONObject().put("type", "receipt").put("requestId", "original-request").put("messageId", "actual-core-user"));
        assertEquals("", page.draft); assertFalse(page.sending());
    }
    @Test public void anActualReceiptDoesNotEraseTextEnteredAfterSend() throws Exception {
        MaiCodexConversationPage page = new MaiCodexConversationPage("original-thread");
        page.draft = "first"; page.beginInput("original-request", page.draft); page.draft = "next draft";
        page.apply(new JSONObject().put("type", "receipt").put("requestId", "original-request").put("messageId", "actual-core-user"));
        assertEquals("next draft", page.draft); assertFalse(page.sending());
    }
    @Test public void receiptDoesNotEraseTheSameTextExplicitlyEnteredAgain() throws Exception {
        MaiCodexConversationPage page=new MaiCodexConversationPage("original-thread");
        page.editDraft("same text",1);page.beginInput("original-request",page.draft);
        page.editDraft("same text",2);
        page.apply(new JSONObject().put("type","receipt").put("requestId","original-request").put("messageId","actual-core-user"));
        assertEquals("same text",page.draft);assertFalse(page.sending());
    }
    @Test public void liveSnapshotRestoresAnOffscreenStreamWithoutResending() throws Exception {
        MaiCodexConversationPage page = new MaiCodexConversationPage("original-thread");
        page.apply(new JSONObject().put("type", "history").put("messages", new JSONArray().put(message("actual-message", "first")))
            .put("cursor", "original-cursor").put("hasMore", true));
        page.apply(new JSONObject().put("type", "live").put("messages", new JSONArray().put(message("actual-message", "first middle")))
            .put("removed", new JSONArray()).put("busy", true).put("turnId", "original-turn"));
        assertEquals(1, page.messages.size());
        assertEquals("first middle", page.messages.get("actual-message").getJSONArray("parts").getJSONObject(0).getString("text"));
        assertEquals("original-cursor", page.cursor); assertTrue(page.hasMore); assertTrue(page.busy);
    }
    @Test public void cachedHistoryCannotRestorePermissionAuthority() throws Exception {
        MaiCodexConversationPage page = new MaiCodexConversationPage("original-thread");
        page.apply(new JSONObject().put("type", "approval").put("id", "actual-nonce").put("messageId", "actual-message"));
        assertEquals(1, page.approvals.size()); page.invalidateActions();
        page.apply(new JSONObject().put("type", "history").put("messages", new JSONArray().put(message("actual-message", "body")
            .put("approval", new JSONObject().put("id", "actual-nonce")))));
        assertTrue(page.approvals.isEmpty());
    }
    @Test public void deltaForAnUnmountedPartRequestsOriginalLiveStateInsteadOfInventingABody() throws Exception {
        MaiCodexConversationPage page = new MaiCodexConversationPage("original-thread");
        page.apply(new JSONObject().put("type", "delta").put("messageId", "actual-message").put("partId", "actual-part").put("text", "middle"));
        assertTrue(page.needsLive); assertTrue(page.messages.isEmpty());
    }
    @Test public void retiredRuntimeReleasesUnknownInputTrackingWithoutDiscardingOrResendingDraft() {
        MaiCodexConversationPage page=new MaiCodexConversationPage("original-thread");page.editDraft("unconfirmed",1);
        page.beginInput("original-request",page.draft);assertTrue(page.retireRuntime());
        assertFalse(page.sending());assertEquals("unconfirmed",page.draft);
    }
}

package com.kongshang.maichat;

import static org.junit.Assert.*;
import java.util.Collections;
import org.json.JSONArray;
import org.json.JSONObject;
import org.junit.Test;

public final class MaiCodexPresentationTest {
    @Test public void codexAndMaiAgentUseDistinctScopesWithTheSameRealMessageRowData() throws Exception {
        JSONObject data = new JSONObject().put("remoteImageAccountId", "owned-account")
            .put("remoteImageAccountGeneration", 19).put("sourceBackend", "codex")
            .put("sessions", new JSONArray().put(new JSONObject().put("id", "actual-thread").put("model", "glm-5.4")));
        AIAssistantController.State state = new AIAssistantController.State(data, null, "actual-thread", "",
            "glm-5.4", "on-request", "", "", "", 0, false, true);
        MessagePresentation.Scope scope = AIAssistantMessagePresentation.scope(state);
        assertEquals(MessagePresentation.Channel.CODEX_AGENT, scope.channel);
        assertNotEquals(scope, new MessagePresentation.Scope("owned-account", 19,
            MessagePresentation.Channel.LOCAL_AGENT, "actual-thread", "", ""));
        JSONObject message = new JSONObject().put("id", "actual-core-message").put("role", "assistant")
            .put("created", 1).put("parts", new JSONArray().put(new JSONObject().put("id", "actual-core-part")
                .put("kind", "text").put("text", "owned native body")));
        MessagePresentation row = AIAssistantMessagePresentation.project(state, message, Collections.emptySet(),
            new AIAssistantMessagePresentation.MediaLookup() {
                public MessagePresentation.Media remote(MessagePresentation.Source source, String key, JSONObject part) { return null; }
                public boolean videoCircle(JSONObject part) { return false; }
                public boolean cloudSave() { return false; }
            });
        assertEquals("actual-core-message", row.source.messageId);
        assertEquals("owned native body", row.copyBody);
        assertEquals("owned native body", ((MessagePresentation.Text) row.blocks.get(0)).raw);
    }
}

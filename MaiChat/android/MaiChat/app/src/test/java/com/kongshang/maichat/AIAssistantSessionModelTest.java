// Session projections use the native snapshot; the account default only covers an empty page.
package com.kongshang.maichat;

import static org.junit.Assert.*;
import org.json.JSONArray;
import org.json.JSONObject;
import org.junit.Test;

public final class AIAssistantSessionModelTest {
    private static final String LEGACY_LOCAL = "local:builtin-qwen3.5-2b-q4_k_m";

    @Test public void oldSessionCannotBorrowTheDefaultEndpointOrRewriteHistory() throws Exception {
        for (String id : new String[]{LEGACY_LOCAL, "particle-ai/particle-1:free", "anthropic/claude-opus-5.5"}) {
            JSONObject snapshot = new JSONObject().put("sessions", new JSONArray()
                .put(new JSONObject().put("id", "a").put("model", id)))
                .put("messages", new JSONArray().put(new JSONObject().put("text", "keep me")));
            String before = snapshot.toString();
            AIAssistantController.State value = new AIAssistantController.State(snapshot, null, "a",
                "https://api.deepseek.com", "deepseek-flash", "on-request", "", "", "", 0, false, true);
            assertEquals(id, value.model);
            assertEquals("", value.baseUrl);
            assertEquals(before, value.data.toString());
            assertEquals("set_model", AIAssistantSessionModels.selection("a", "gpt-6.3-astra", "xhigh").getString("op"));
            assertEquals(before, snapshot.toString());
        }
    }

    @Test public void openAiModelAndEffortRequireOwnerConfirmation() throws Exception {
        JSONObject target = owner("pc", "login", "session");
        for (String model : AIAssistantModelSettings.OPENAI.keySet()) {
            for (String effort : new String[]{"low", "medium", "high", "xhigh", "max"}) {
                AIAssistantSessionModels.Remote cache = new AIAssistantSessionModels.Remote();
                JSONObject action = AIAssistantSessionModels.Remote.request(model, effort);
                assertEquals(model, action.getString("model"));
                assertEquals(effort, action.getString("reasoningEffort"));
                AIAssistantSessionModels.Remote.Ticket ticket = cache.begin(target, model, effort);
                assertFalse(cache.project(target).has("model"));
                assertTrue(cache.accept(ticket, receipt("session", model, effort)));
                assertEquals(model, cache.project(target).getString("model"));
                assertEquals(effort, cache.project(target).getString("reasoningEffort"));
            }
        }
    }

    @Test public void retiredOwnerMetadataDisplacesStaleChoiceWithoutAllowingSelection() throws Exception {
        for (String id : new String[]{"local:old", "particle-ai/particle-1:free", "anthropic/claude-fable-5.2"}) {
            AIAssistantSessionModels.Remote cache = new AIAssistantSessionModels.Remote();
            JSONObject target = owner("pc", "login", "old");
            assertTrue(cache.accept(cache.begin(target, null), receipt("old", "deepseek-flash", "high")));
            assertTrue(cache.accept(cache.begin(target, null), receipt("old", id, "high").put("wire", "")));
            assertEquals(id, cache.project(target).getString("model"));
            if (id.startsWith("anthropic/")) {
                assertTrue(cache.accept(cache.begin(target, null), receipt("old", id, "xhigh")));
                assertEquals("high", cache.project(target).getString("reasoningEffort"));
                assertThrows(IllegalStateException.class, () -> AIAssistantSessionModels.requireActive(id));
            }
            assertThrows(IllegalArgumentException.class, () -> cache.begin(target, id));
            assertThrows(IllegalArgumentException.class, () -> AIAssistantSessionModels.selection("", id, null));
        }
    }

    @Test public void cloudReceiptsRejectForeignWireBeforeCommittingTheRequestedPair() throws Exception {
        for (String wire : new String[]{"unsupported_wire", "local"}) {
            AIAssistantSessionModels.Remote cache = new AIAssistantSessionModels.Remote();
            JSONObject owner = owner("mac", "login-wire-guard", "wire-session");
            assertTrue(cache.accept(cache.begin(owner, null), receipt("wire-session", "deepseek-flash", "high")));
            try {
                cache.accept(cache.begin(owner, "gpt-6.2-astra", "medium"),
                    receipt("wire-session", "gpt-6.2-astra", "medium").put("wire", wire));
                fail("A correlated Astra medium ACK must still use the catalog's Responses wire");
            } catch (IllegalStateException expected) { }
            assertEquals("deepseek-flash", cache.project(owner).getString("model"));
            assertEquals("high", cache.project(owner).getString("reasoningEffort"));
            assertEquals("responses", cache.project(owner).getString("wire"));
            assertTrue(cache.accept(cache.begin(owner, "gpt-6.2-astra", "medium"),
                receipt("wire-session", "gpt-6.2-astra", "medium")));
            assertEquals("medium", cache.project(owner).getString("reasoningEffort"));
        }
    }

    @Test public void localReceiptsRejectCloudWireAndKeepThePreviousOwnerConfiguration() throws Exception {
        for (String wire : new String[]{"responses", "unsupported_wire"}) {
            AIAssistantSessionModels.Remote cache = new AIAssistantSessionModels.Remote();
            JSONObject owner = owner("mac", "login-local-wire", "local-session");
            assertTrue(cache.accept(cache.begin(owner, null),
                receipt("local-session", "gpt-6.2-astra", "medium")));
            try {
                cache.accept(cache.begin(owner, null),
                    receipt("local-session", LEGACY_LOCAL, "high").put("wire", wire));
                fail("A local model ACK must use its local wire");
            } catch (IllegalStateException expected) { }
            assertEquals("gpt-6.2-astra", cache.project(owner).getString("model"));
            assertEquals("medium", cache.project(owner).getString("reasoningEffort"));
            assertEquals("responses", cache.project(owner).getString("wire"));
            assertTrue(cache.accept(cache.begin(owner, null),
                receipt("local-session", LEGACY_LOCAL, "high").put("wire", "local")));
            assertEquals(LEGACY_LOCAL, cache.project(owner).getString("model"));
            assertEquals("local", cache.project(owner).getString("wire"));
        }
    }

    @Test public void effortValidationIsBoundToTheRequestedModelAndPreservesInheritance() throws Exception {
        for (String effort : new String[]{"low", "medium", "high", "xhigh", "max"}) {
            JSONObject choice = AIAssistantSessionModels.selection("astra", "gpt-6.2-astra", effort);
            assertEquals(effort, choice.getString("reasoningEffort"));
        }
        for (String model : new String[]{"glm-5.4", "deepseek-flash"})
            for (String effort : new String[]{"medium", "xhigh"}) {
                try {
                    AIAssistantSessionModels.selection("other", model, effort);
                    fail("Explicit Astra-only effort must be rejected for another model");
                } catch (IllegalArgumentException expected) { }
            }
        assertFalse(AIAssistantSessionModels.selection("astra", "deepseek-flash", null).has("reasoningEffort"));
        assertEquals("", AIAssistantSessionModels.selection("astra", "gpt-6.2-astra", "")
            .getString("reasoningEffort"));
    }

    @Test public void remoteModelAndNormalizedEffortCommitTogetherOnlyAfterOwnerAck() throws Exception {
        for (String effort : new String[]{"medium", "xhigh"}) {
            AIAssistantSessionModels.Remote cache = new AIAssistantSessionModels.Remote();
            JSONObject owner = owner("mac", "login-five-efforts", "astra");
            assertTrue(cache.accept(cache.begin(owner, null), receipt("astra", "gpt-6.2-astra", effort)));
            JSONObject choice = AIAssistantSessionModels.Remote.request("deepseek-flash", null);
            assertFalse(choice.has("reasoningEffort"));
            AIAssistantSessionModels.Remote.Ticket pending = cache.begin(owner, "deepseek-flash", null);
            assertEquals("gpt-6.2-astra", cache.project(owner).getString("model"));
            assertEquals(effort, cache.project(owner).getString("reasoningEffort"));
            assertTrue(cache.accept(pending, receipt("astra", "deepseek-flash", "high")));
            assertEquals("deepseek-flash", cache.project(owner).getString("model"));
            assertEquals("high", cache.project(owner).getString("reasoningEffort"));
            try {
                cache.accept(cache.begin(owner, null), receipt("astra", "deepseek-flash", effort));
                fail("An invalid model/effort pair cannot replace the acknowledged configuration");
            } catch (IllegalStateException expected) { }
            assertEquals("deepseek-flash", cache.project(owner).getString("model"));
            assertEquals("high", cache.project(owner).getString("reasoningEffort"));
            assertTrue(cache.accept(cache.begin(owner, "gpt-6.2-astra", effort),
                receipt("astra", "gpt-6.2-astra", effort)));
        }
    }

    @Test public void openRouterSessionUsesItsOwnEndpointAndExactSelection() throws Exception {
        JSONObject snapshot = new JSONObject().put("sessions", new JSONArray()
            .put(new JSONObject().put("id", "astra").put("model", "gpt-6.2-astra")
                .put("reasoningEffort", "max").put("wire", "responses")));
        assertEquals("gpt-6.2-astra", state(snapshot, "astra").model);
        assertEquals("https://api.openai.com/v1", state(snapshot, "astra").baseUrl);
        assertEquals("max", state(snapshot, "astra").reasoningEffort);
        JSONObject selection = AIAssistantSessionModels.selection("astra", "gpt-6.2-astra", "low");
        assertEquals("astra", selection.getString("session"));
        assertEquals("gpt-6.2-astra", selection.getString("model"));
        assertFalse(selection.has("apiKey"));
        assertFalse(selection.has("baseUrl"));
        assertEquals("deepseek-flash", state(snapshot, "").model);
    }

    @Test public void anUnreadRemoteModelIsUnknownRatherThanThePhonesAccountDefault() throws Exception {
        JSONObject owner = new JSONObject().put("id", "remote-a").put("device_slot", "mac")
            .put("login_session_id", "login-a");
        AIAssistantController.State shown = new AIAssistantController.State(new JSONObject(), owner,
            "remote-a", "https://api.deepseek.com", "deepseek-flash", "on-request", "", "", "", 0,
            false, true);
        assertEquals("The phone default cannot identify an unread owner model", "", shown.model);
    }

    private AIAssistantController.State state(JSONObject snapshot, String session) {
        return new AIAssistantController.State(snapshot, null, session, "https://api.deepseek.com",
            "deepseek-flash", "on-request", "", "", "", 0, false, true);
    }

    @Test public void selectingAnotherSessionRestoresItsOwnExactModel() throws Exception {
        JSONObject snapshot = new JSONObject().put("sessions", new JSONArray()
            .put(new JSONObject().put("id", "a").put("model", "glm-5.3-flash")
                .put("reasoningEffort", "max").put("wire", "responses"))
            .put(new JSONObject().put("id", "b").put("model", "deepseek-v4-pro")
                .put("reasoningEffort", "low").put("wire", "responses")));
        assertEquals("glm-5.3-flash", state(snapshot, "a").model);
        assertEquals("max", state(snapshot, "a").reasoningEffort);
        assertEquals("deepseek-v4-pro", state(snapshot, "b").model);
        assertEquals("low", state(snapshot, "b").reasoningEffort);
        assertEquals("deepseek-flash", state(snapshot, "").model);
        assertEquals("The projection must not mutate the native session rows", "glm-5.3-flash",
            snapshot.getJSONArray("sessions").getJSONObject(0).getString("model"));
    }

    @Test public void selectedTopLevelModelDoesNotChangeAnotherSessionsProjection() throws Exception {
        JSONObject snapshot = new JSONObject().put("selectedModel", "glm-5.4")
            .put("sessions", new JSONArray().put(new JSONObject().put("id", "b")
                .put("model", "deepseek-v4-pro").put("reasoningEffort", "low")));
        assertEquals("deepseek-v4-pro", state(snapshot, "b").model);
    }

    @Test public void changingAnotherPageCannotRetargetAnAlreadyCapturedSelection() throws Exception {
        JSONObject change = AIAssistantSessionModels.selection("a", "glm-5.3-flash", "max");
        assertEquals("set_model", change.getString("op"));
        assertEquals("a", change.getString("session"));
        assertEquals("glm-5.3-flash", change.getString("model"));
        assertEquals("max", change.getString("reasoningEffort"));
        JSONObject other = AIAssistantSessionModels.selection("b", "deepseek-v4-pro", "low");
        assertEquals("a", change.getString("session"));
        assertEquals("b", other.getString("session"));
        assertFalse(change.has("apiKey"));
        assertFalse(change.has("baseUrl"));
    }

    @Test public void emptyPageMakesOneExplicitSessionAndOmittedEffortStaysOmitted() throws Exception {
        JSONObject created = AIAssistantSessionModels.selection("", "gpt-6.2-sol", null);
        assertEquals("create", created.getString("op"));
        assertEquals("gpt-6.2-sol", created.getString("model"));
        assertFalse(created.has("reasoningEffort"));
        assertEquals("", AIAssistantSessionModels.selection("a", "glm-5.4", "")
            .getString("reasoningEffort"));
    }

    @Test public void failedOrWrongSessionReceiptsDoNotConfirmTheSelection() throws Exception {
        for (JSONObject receipt : new JSONObject[]{
                new JSONObject().put("ok", false).put("session", "a").put("model", "glm-5.4"),
                new JSONObject().put("ok", true).put("session", "b").put("model", "glm-5.4"),
                new JSONObject().put("ok", true).put("session", "a").put("model", "deepseek-flash")}) {
            try {
                AIAssistantSessionModels.validateReceipt(receipt, "a", "glm-5.4");
                fail("A failed or unrelated receipt cannot commit a choice");
            } catch (IllegalStateException expected) { }
        }
        AIAssistantSessionModels.validateReceipt(new JSONObject().put("ok", true)
            .put("session", "a").put("model", "glm-5.4"), "a", "glm-5.4");
    }

    @Test public void sessionHistoryProjectionPreservesLocalAndEmptyEffortInheritsOnlyDefault() throws Exception {
        JSONObject snapshot = new JSONObject().put("defaultReasoningEffort", "max")
            .put("sessions", new JSONArray().put(new JSONObject().put("id", "local")
                .put("model", LEGACY_LOCAL).put("reasoningEffort", "")));
        assertEquals(LEGACY_LOCAL, state(snapshot, "local").model);
        assertEquals("max", state(snapshot, "local").reasoningEffort);
        assertEquals("deepseek-flash", state(snapshot, "").model);
    }

    private JSONObject owner(String slot, String login, String session) throws Exception {
        return new JSONObject().put("id", session).put("device_slot", slot)
            .put("login_session_id", login).put("online", true);
    }

    private JSONObject receipt(String session, String model, String effort) throws Exception {
        return new JSONObject().put("ok", true).put("session", session).put("model", model)
            .put("reasoningEffort", effort).put("wire", "responses");
    }

    @Test public void remoteSelectionWaitsForOwnerAckAndFailureRetainsTheCommittedModel() throws Exception {
        AIAssistantSessionModels.Remote cache = new AIAssistantSessionModels.Remote();
        JSONObject owner = owner("mac", "login-a", "a");
        assertFalse(cache.project(owner).has("model"));
        assertTrue(cache.accept(cache.begin(owner, null), receipt("a", "glm-5.3-flash", "max")));
        AIAssistantSessionModels.Remote.Ticket pending = cache.begin(owner, "deepseek-v4-pro");
        assertTrue(cache.changing(owner));
        assertEquals("glm-5.3-flash", cache.project(owner).getString("model"));
        try {
            cache.accept(pending, new JSONObject().put("ok", false).put("error", "busy"));
            fail("The forwarding receipt cannot confirm an owner mutation");
        } catch (IllegalStateException expected) { }
        assertFalse(cache.changing(owner));
        assertEquals("glm-5.3-flash", cache.project(owner).getString("model"));
        assertTrue(cache.accept(cache.begin(owner, "deepseek-v4-pro"), receipt("a", "deepseek-v4-pro", "low")));
        assertEquals("deepseek-v4-pro", cache.project(owner).getString("model"));
        assertEquals("low", cache.project(owner).getString("reasoningEffort"));
    }

    @Test public void remoteOldReadAndOldLoginCannotReplaceTheNewModel() throws Exception {
        AIAssistantSessionModels.Remote cache = new AIAssistantSessionModels.Remote();
        JSONObject first = owner("mac", "old-login", "same-id");
        JSONObject next = owner("mac", "new-login", "same-id");
        AIAssistantSessionModels.Remote.Ticket oldRead = cache.begin(first, null);
        AIAssistantSessionModels.Remote.Ticket current = cache.begin(first, "deepseek-v4-pro");
        assertTrue(cache.accept(current, receipt("same-id", "deepseek-v4-pro", "low")));
        assertFalse(cache.accept(oldRead, receipt("same-id", "glm-5.4", "max")));
        assertEquals("deepseek-v4-pro", cache.project(first).getString("model"));
        assertFalse(cache.project(next).has("model"));
        assertTrue(cache.accept(cache.begin(next, null), receipt("same-id", "glm-5.3-flash", "high")));
        assertEquals("glm-5.3-flash", cache.project(next).getString("model"));
        assertEquals("deepseek-v4-pro", cache.project(first).getString("model"));
        JSONObject envelope = new JSONObject().put("session_id", "same-id").put("from_slot", "mac")
            .put("from_login_session_id", "old-login");
        assertTrue(AIAssistantSessionModels.Remote.matchesOwner(first, envelope));
        assertFalse(AIAssistantSessionModels.Remote.matchesOwner(next, envelope));
        assertFalse(AIAssistantSessionModels.Remote.matchesOwner(owner("windows", "old-login", "same-id"), envelope));
        assertFalse(AIAssistantSessionModels.Remote.matchesOwner(owner("mac", "old-login", "other-id"), envelope));
        assertFalse(AIAssistantSessionModels.Remote.matchesOwner(new JSONObject(), new JSONObject()));
    }

    @Test public void remoteCatalogRefreshAndOfflineViewRetainOnlyThatOwnersAck() throws Exception {
        AIAssistantSessionModels.Remote cache = new AIAssistantSessionModels.Remote();
        JSONObject first = owner("mac", "login-a", "a");
        cache.accept(cache.begin(first, null), receipt("a", "glm-5.4", "max"));
        JSONObject refreshed = owner("mac", "login-a", "a").put("title", "changed").put("online", false);
        JSONObject projected = cache.project(refreshed);
        assertEquals("glm-5.4", projected.getString("model"));
        assertEquals("changed", projected.getString("title"));
        assertFalse(projected.getBoolean("online"));
        assertFalse("Catalog input stays an unmodified owner record", refreshed.has("model"));
        AIAssistantSessionModels.Remote.Ticket request = cache.begin(first, "deepseek-flash");
        cache.finish(request);
        assertFalse(cache.accept(request, receipt("a", "deepseek-flash", "low")));
        assertEquals("glm-5.4", cache.project(first).getString("model"));
    }

    @Test public void remoteWireHasOnlySelectionFieldsAndNeverLocalPreparation() throws Exception {
        JSONObject selection = AIAssistantSessionModels.Remote.request("glm-5.3-flash", "max");
        assertEquals(3, selection.length());
        assertEquals("set_model", selection.getString("action"));
        assertEquals("glm-5.3-flash", selection.getString("model"));
        assertEquals("max", selection.getString("reasoningEffort"));
        assertEquals(2, AIAssistantSessionModels.Remote.request("deepseek-v4-pro", null).length());
        assertEquals(1, AIAssistantSessionModels.Remote.request(null, null).length());
        try {
            AIAssistantSessionModels.Remote.request(LEGACY_LOCAL, "high");
            fail("Remote viewer must not send local preparation or paths");
        } catch (IllegalArgumentException expected) { }
    }

    @Test public void remoteWrongEffortOrIncompleteWireCannotReplaceCommittedConfiguration() throws Exception {
        AIAssistantSessionModels.Remote cache = new AIAssistantSessionModels.Remote();
        JSONObject owner = owner("mac", "login-a", "a");
        cache.accept(cache.begin(owner, null), receipt("a", "glm-5.4", "high"));
        try {
            cache.accept(cache.begin(owner, "glm-5.4", "max"), receipt("a", "glm-5.4", "low"));
            fail("A different actual effort does not confirm this selection");
        } catch (IllegalStateException expected) { }
        assertEquals("high", cache.project(owner).getString("reasoningEffort"));
        try {
            cache.accept(cache.begin(owner, "deepseek-flash"),
                receipt("a", "deepseek-flash", "low").put("wire", "mixed"));
            fail("A route catalog is not an actual per-model wire");
        } catch (IllegalStateException expected) { }
        assertEquals("glm-5.4", cache.project(owner).getString("model"));
        assertFalse("A different account gets a distinct cache instance",
            new AIAssistantSessionModels.Remote().project(owner).has("model"));
    }
}

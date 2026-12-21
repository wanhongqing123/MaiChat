// Protocol expectations mirror the current iOS settings and shared configure contract.
package com.kongshang.maichat;

import static org.junit.Assert.*;

import org.json.JSONObject;
import org.junit.Test;

public final class AIAssistantModelSettingsTest {
    @Test public void retiredSourcesHaveNoEndpointAndCannotBecomePaidFallbacks() throws Exception {
        for (String id : new String[]{"local:old", "particle-ai/particle-1:free",
                "anthropic/claude-fable-5.2", "anthropic/claude-opus-5.5", "vendor/Claude-Future"}) {
            assertTrue(AIAssistantModelSettings.retired(id));
            assertFalse(AIAssistantModelSettings.supportedCloud(id));
            assertThrows(IllegalArgumentException.class,
                () -> AIAssistantModelSettings.defaults().withOptions(id, "on-request", "high"));
            assertEquals("", AIAssistantModelSettings.baseUrlForModel(id));
            JSONObject old = new JSONObject().put("model", id).put("cloudModel", "deepseek-flash");
            assertEquals(id, AIAssistantModelSettings.fromJson(old).model());
            assertThrows(IllegalArgumentException.class, () -> AIAssistantSessionModels.selection("a", id, null));
        }
    }

    @Test public void allOpenAiFiveEffortsUseOpenAiAndSurviveSettingsReopen() throws Exception {
        for (String id : new String[]{"gpt-6.1-sol", "gpt-6.3-astra", "gpt-6.2-astra",
                "gpt-6.2-sol", "gpt-6.1-terra", "gpt-6-luna"}) {
            for (String effort : new String[]{"low", "medium", "high", "xhigh", "max"}) {
                AIAssistantModelSettings settings = AIAssistantModelSettings.defaults()
                    .withOptions(id, "on-request", effort);
                JSONObject config = settings.configuration("synthetic-openai-key");
                assertEquals(id, config.getString("model"));
                assertEquals("https://api.openai.com/v1", config.getString("baseUrl"));
                assertEquals("responses", config.getString("wire"));
                assertEquals("synthetic-openai-key", config.getString("apiKey"));
                AIAssistantModelSettings reopened = AIAssistantModelSettings.fromJson(settings.toJson());
                assertEquals(id, reopened.model());
                assertEquals(effort, reopened.effort);
            }
        }
        assertFalse(AIAssistantModelSettings.supportedCloud("gpt-6.1-sol-preview"));
        assertEquals("deepseek-flash", AIAssistantModelSettings.defaults().model());
    }

    @Test public void allFiveCloudChoicesUseResponsesAndTheirOwnEndpoint() throws Exception {
        for (String model : new String[]{"glm-5.4", "glm-5.3-flash", "deepseek-flash", "deepseek-v4-pro",
                "gpt-6.2-astra"}) {
            AIAssistantModelSettings settings = AIAssistantModelSettings.fromJson(
                new JSONObject().put("model", model));
            assertEquals("The exact session choice must survive", model, settings.model());
            assertEquals("responses", settings.wire());
            assertEquals(model.startsWith("glm-") ? "https://open.bigmodel.cn/api/v1"
                : model.equals("gpt-6.2-astra") ? "https://api.openai.com/v1"
                : "https://api.deepseek.com", settings.baseUrl());
        }
    }

    @Test public void openAiConfigurationKeepsRemoteSourceAndExactSessionChoice() throws Exception {
        for (String effort : new String[]{"low", "medium", "high", "xhigh", "max"}) {
            AIAssistantModelSettings settings = AIAssistantModelSettings.defaults()
                .withOptions("gpt-6.2-astra", "on-request", effort);
            JSONObject config = settings.configuration("synthetic-openai-key");
            assertEquals("remote", config.getString("modelProvider"));
            assertEquals("gpt-6.2-astra", config.getString("model"));
            assertEquals("responses", config.getString("wire"));
            assertEquals("https://api.openai.com/v1", config.getString("baseUrl"));
            assertEquals("synthetic-openai-key", config.getString("apiKey"));
            assertEquals(effort, config.getString("reasoningEffort"));
            assertEquals("gpt-6.2-astra",
                AIAssistantModelSettings.fromJson(settings.toJson()).model());
        }
        assertEquals("deepseek-flash", AIAssistantModelSettings.defaults().model());
    }

    @Test public void astraExtraEffortsSurviveRestoreAndOtherModelsNormalizeOnlyTheirProjection() throws Exception {
        for (String effort : new String[]{"medium", "xhigh"}) {
            JSONObject astra = new JSONObject().put("model", "gpt-6.2-astra")
                .put("reasoningEffort", effort);
            assertEquals(effort, AIAssistantModelSettings.fromJson(astra).effort);
            for (String model : new String[]{"glm-5.4", "glm-5.3-flash", "deepseek-flash", "deepseek-v4-pro"}) {
                JSONObject saved = new JSONObject().put("model", model).put("reasoningEffort", effort);
                assertEquals("high", AIAssistantModelSettings.fromJson(saved).effort);
                assertEquals("Reading settings must not rewrite persisted source", effort,
                    saved.getString("reasoningEffort"));
                try {
                    AIAssistantModelSettings.defaults().withOptions(model, "on-request", effort);
                    fail("An explicit unsupported effort must be rejected for its target model");
                } catch (IllegalArgumentException expected) { }
            }
        }
        for (String effort : new String[]{"low", "high", "max"})
            for (String model : new String[]{"glm-5.4", "deepseek-flash", "gpt-6.2-astra"})
                assertEquals(effort, AIAssistantModelSettings.fromJson(new JSONObject()
                    .put("model", model).put("reasoningEffort", effort)).effort);
    }

    @Test public void legacyProviderIsReadOnlyEvenWithPaidCloudChoice() throws Exception {
        JSONObject old = new JSONObject().put("modelProvider", "llama")
            .put("cloudModel", "gpt-6.1-sol").put("localModelID", "legacy");
        String original = old.toString();
        AIAssistantModelSettings restored = AIAssistantModelSettings.fromJson(old);
        assertEquals("local:legacy", restored.model());
        assertEquals("", restored.baseUrl());
        assertThrows(IllegalStateException.class, () -> restored.configuration("fixture"));
        assertEquals(original, old.toString());
        AIAssistantModelSettings policyOnly = AIAssistantModelSettings.fromJson(
            restored.withPolicy("unless-trusted").toJson());
        assertEquals("unless-trusted", policyOnly.policy);
        assertEquals("local:legacy", policyOnly.model());
        assertThrows(IllegalStateException.class, () -> policyOnly.configuration("fixture"));
        assertEquals("gpt-6.2-astra", restored.withOptions("gpt-6.2-astra", "on-request", "medium").model());
    }

    @Test public void anUnknownPersistedProviderDoesNotSilentlyFallBackToCloud() throws Exception {
        try {
            AIAssistantModelSettings.fromJson(new JSONObject().put("modelProvider", "unknown"));
            fail("Unknown provider must be rejected");
        } catch (IllegalArgumentException expected) { }
    }
}

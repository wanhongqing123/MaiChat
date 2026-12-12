package com.kongshang.maichat;

import static org.junit.Assert.*;
import java.io.IOException;
import org.json.JSONArray;
import org.json.JSONObject;
import org.junit.Test;

public final class MaiAndroidCodexModelRoutesTest {
    private JSONObject catalog() throws Exception {
        String[][] models = {{"glm-5.4", "glm"}, {"glm-5.3-flash", "glm"},
            {"deepseek-flash", "deepseek"}, {"deepseek-v4-pro", "deepseek"},
            {AIAssistantModelSettings.OPENAI_MODEL, "openai"},
            {AIAssistantModelSettings.OPENROUTER_MODEL, "openrouter"},
            {AIAssistantModelSettings.OPUS_MODEL, "openrouter"},
            {AIAssistantModelSettings.PARTICLE_FREE_MODEL, "openrouter"}};
        JSONArray entries = new JSONArray();
        for (String[] model : models) entries.put(new JSONObject().put("id", model[0]).put("provider", model[1])
            .put("context_window", 1048576).put("reasoning_efforts", new JSONArray().put("low").put("high")));
        return new JSONObject().put("ok", true).put("models", entries);
    }
    @Test public void routesPreserveNativeCapabilitiesAndUseOnlyExistingHostEndpoints() throws Exception {
        JSONObject input = catalog();
        JSONArray routes = MaiAndroidCodexBackend.modelRoutes(input);
        assertEquals(8, routes.length());
        assertTrue(input.getJSONArray("models").getJSONObject(0).has("provider"));
        JSONObject route = routes.getJSONObject(0), model = route.getJSONObject("model");
        assertEquals("glm", route.getString("credential_binding"));
        assertEquals(AIAssistantModelSettings.baseUrlForModel("glm-5.4"), model.getString("base_url"));
        assertEquals(1048576, model.getLong("context_window"));
        assertEquals("responses", model.getString("wire_api"));
        assertFalse(model.has("provider"));
    }
    @Test public void conflictingProviderCannotSendOneProviderKeyToAnotherEndpoint() throws Exception {
        JSONObject input = catalog();
        input.getJSONArray("models").getJSONObject(0).put("provider", "deepseek");
        assertThrows(IOException.class, () -> MaiAndroidCodexBackend.modelRoutes(input));
    }
    @Test public void duplicateCatalogIdentityIsNotAcceptedAsEightSupportedModels() throws Exception {
        JSONObject input = catalog();
        JSONArray models = input.getJSONArray("models"); models.put(7, models.getJSONObject(0));
        assertThrows(IOException.class, () -> MaiAndroidCodexBackend.modelRoutes(input));
    }
}

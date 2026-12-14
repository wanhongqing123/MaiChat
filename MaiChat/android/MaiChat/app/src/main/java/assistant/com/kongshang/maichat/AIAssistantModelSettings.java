// Account defaults for newly created sessions. Existing choices live in the shared session DB.
package com.kongshang.maichat;

import java.util.Collections;
import java.util.LinkedHashMap;
import java.util.Map;
import org.json.JSONObject;

final class AIAssistantModelSettings {
    static final String OPENROUTER_MODEL = "anthropic/claude-fable-5.2";
    static final String OPUS_MODEL = "anthropic/claude-opus-5.5";
    static final String RETIRED_MESSAGE = "原模型已下线，请在更多 → 主模型中选择新模型。草稿已保留";
    // Keep menu order and exact route membership together. Never route by a GPT prefix.
    static final Map<String, String> OPENAI;
    static {
        Map<String, String> titles = new LinkedHashMap<>();
        titles.put("gpt-6.3-astra", "GPT-6.3 Astra");
        titles.put("gpt-6.2-astra", "GPT-6.2 Astra");
        titles.put("gpt-6.2-sol", "GPT-6.2 Sol");
        titles.put("gpt-6.1-sol", "GPT-6.1 Sol");
        titles.put("gpt-6.1-terra", "GPT-6.1 Terra");
        titles.put("gpt-6-luna", "GPT-6 Luna");
        OPENAI = Collections.unmodifiableMap(titles);
    }
    final String policy, effort;
    private final String model;

    private AIAssistantModelSettings(String model, String policy, String effort) {
        this.model = model;
        this.policy = policy;
        this.effort = effort;
    }

    static AIAssistantModelSettings defaults() {
        return new AIAssistantModelSettings("deepseek-flash", "on-request", "high");
    }

    // Retired identifiers are history metadata only, including local IDs from older bundles.
    static boolean retired(String name) {
        return name != null && (name.startsWith("local:") || "particle-ai/particle-1:free".equals(name));
    }

    static String title(String name) {
        if (retired(name)) return "已下线，请选择";
        if (OPUS_MODEL.equals(name)) return "Claude Opus 5.5";
        return OPENAI.getOrDefault(name, name);
    }

    static AIAssistantModelSettings fromJson(JSONObject saved) throws Exception {
        String provider = saved.optString("modelProvider", "remote");
        if (!provider.equals("remote") && !provider.equals("llama"))
            throw new IllegalArgumentException("主模型来源不受支持，原设置已保留");
        String selected = restoredCloudModel(saved.optString("model"));
        if (provider.equals("llama") && !selected.startsWith("local:"))
            selected = "local:" + saved.optString("localModelID", "retired");
        if (!retired(selected) && !supportedCloud(selected))
            selected = restoredCloudModel(saved.optString("cloudModel"));
        if (!retired(selected) && !supportedCloud(selected)) selected = defaults().model();
        String policy = saved.optString("policy", "on-request");
        if (!supportedPolicy(policy)) policy = "on-request";
        String effort = normalizeEffortForModel(selected, saved.optString("reasoningEffort", "high"));
        if (!supportedEffortForModel(selected, effort)) effort = "high";
        return new AIAssistantModelSettings(selected, policy, effort);
    }

    static String restoredCloudModel(String model) {
        return "glm-5.3".equals(model) ? "glm-5.4" : model;
    }
    String model() { return model; }
    String baseUrl() { return baseUrlForModel(model); }
    String wire() { return retired(model) ? "" : "responses"; }

    // This is the host's endpoint projection only. Shared native routes own execution,
    // capabilities and request serialization for the same exact cloud model identifiers.
    static String baseUrlForModel(String model) {
        if (OPENAI.containsKey(model)) return "https://api.openai.com/v1";
        if (isOpenRouterModel(model)) return "https://openrouter.ai/api/v1";
        if ("deepseek-flash".equals(model) || "deepseek-v4-pro".equals(model))
            return "https://api.deepseek.com";
        if ("glm-5.4".equals(model) || "glm-5.3-flash".equals(model))
            return "https://open.bigmodel.cn/api/v1";
        return "";
    }

    AIAssistantModelSettings withOptions(String model, String policy, String effort) {
        if (!supportedPolicy(policy)) throw new IllegalArgumentException("请选择受支持的操作权限");
        if (!supportedCloud(model)) throw new IllegalArgumentException("请选择受支持的主模型");
        if (!supportedEffortForModel(model, effort))
            throw new IllegalArgumentException("所选模型不支持此思考强度");
        return new AIAssistantModelSettings(model, policy, effort);
    }

    // Changing an account permission must not choose a model for an archived default.
    AIAssistantModelSettings withPolicy(String nextPolicy) {
        if (!supportedPolicy(nextPolicy)) throw new IllegalArgumentException("请选择受支持的操作权限");
        return new AIAssistantModelSettings(model, nextPolicy, effort);
    }

    JSONObject toJson() throws Exception {
        if (retired(model)) return new JSONObject().put("model", model)
            .put("policy", policy).put("reasoningEffort", effort);
        return new JSONObject().put("modelProvider", "remote").put("cloudModel", model)
            .put("model", model).put("baseUrl", baseUrl()).put("wire", wire())
            .put("policy", policy).put("reasoningEffort", effort);
    }

    JSONObject configuration(String cloudKey) throws Exception {
        if (!supportedCloud(model)) throw new IllegalStateException(RETIRED_MESSAGE);
        JSONObject result = toJson();
        result.remove("cloudModel");
        return result.put("apiKey", cloudKey);
    }

    static boolean supportedCloud(String model) {
        return "deepseek-flash".equals(model) || "deepseek-v4-pro".equals(model)
            || OPENAI.containsKey(model) || "glm-5.4".equals(model) || "glm-5.3-flash".equals(model) || isOpenRouterModel(model);
    }
    // Only active, exact OpenRouter identifiers can use the account credential.
    static boolean isOpenRouterModel(String model) {
        return OPENROUTER_MODEL.equals(model) || OPUS_MODEL.equals(model);
    }
    private static boolean supportedPolicy(String policy) {
        return "on-request".equals(policy) || "unless-trusted".equals(policy) || "never".equals(policy);
    }
    // Mirrors the shared catalog's exact model capability. Empty retains inheritance;
    // unsupported explicit input is rejected before any compatibility normalization.
    static boolean supportedEffortForModel(String model, String effort) {
        return "".equals(effort) || "low".equals(effort) || "high".equals(effort) || "max".equals(effort)
            || ((OPENROUTER_MODEL.equals(model) || OPUS_MODEL.equals(model) || OPENAI.containsKey(model))
                && ("medium".equals(effort) || "xhigh".equals(effort)));
    }
    static String normalizeEffortForModel(String model, String effort) {
        return !OPENROUTER_MODEL.equals(model) && !OPUS_MODEL.equals(model) && !OPENAI.containsKey(model)
            && ("medium".equals(effort) || "xhigh".equals(effort))
            ? "high" : effort;
    }
}

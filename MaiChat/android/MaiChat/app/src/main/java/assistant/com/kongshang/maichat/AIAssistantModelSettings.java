// Account defaults for newly created sessions. Existing choices live in the shared session DB.
package com.kongshang.maichat;

import java.util.Collections;
import java.util.LinkedHashMap;
import java.util.Map;
import org.json.JSONObject;

final class AIAssistantModelSettings {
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
        if (name == null) return false;
        String normalized = name.toLowerCase(java.util.Locale.ROOT);
        return name.startsWith("local:") || "particle-ai/particle-1:free".equals(name)
            || normalized.contains("claude") || normalized.contains("anthropic");
    }

    static String title(String name) {
        if (retired(name)) return "已下线，请选择";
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

    // A single catalog drives provider browsing, model validation and URL projection.
    // Never infer credentials or capabilities from a model name prefix.
    enum Provider {
        DEEPSEEK("DeepSeek", "https://api.deepseek.com", "deepseek-flash", "deepseek-v4-pro"),
        GLM("智谱 GLM", "https://open.bigmodel.cn/api/v1", "glm-5.4", "glm-5.3-flash"),
        OPEN_AI("OpenAI", "https://api.openai.com/v1", OPENAI.keySet().toArray(new String[0]));

        final String title, baseUrl;
        final java.util.List<String> models;

        Provider(String title, String baseUrl, String... models) {
            this.title = title;
            this.baseUrl = baseUrl;
            this.models = Collections.unmodifiableList(java.util.Arrays.asList(models));
        }

        static Provider of(String model) {
            for (Provider provider : values()) if (provider.models.contains(model)) return provider;
            return null;
        }
    }

    static String baseUrlForModel(String model) {
        Provider provider = Provider.of(model);
        return provider == null ? "" : provider.baseUrl;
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
        return Provider.of(model) != null;
    }
    private static boolean supportedPolicy(String policy) {
        return "on-request".equals(policy) || "unless-trusted".equals(policy) || "never".equals(policy);
    }
    // Mirrors the shared catalog's exact model capability. Empty retains inheritance;
    // unsupported explicit input is rejected before any compatibility normalization.
    static boolean supportedEffortForModel(String model, String effort) {
        return "".equals(effort) || "low".equals(effort) || "high".equals(effort) || "max".equals(effort)
            || (OPENAI.containsKey(model)
                && ("medium".equals(effort) || "xhigh".equals(effort)));
    }
    static String normalizeEffortForModel(String model, String effort) {
        return !OPENAI.containsKey(model)
            && ("medium".equals(effort) || "xhigh".equals(effort))
            ? "high" : effort;
    }
}

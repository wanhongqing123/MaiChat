// 文件作用：共享已核官方模型能力，避免桌面与移动宿主各自猜测型号前缀。
#include "MaiCloudModelCatalog.h"

#include <algorithm>

// 只登记已核实的 Responses 型号。不同账号的实际权限仍由供应商决定。
// https://developers.openai.com/api/docs/models
const std::vector<std::string>& maiOpenAiChatModels() {
    static const std::vector<std::string> models{"gpt-6.3-astra", "gpt-6.2-astra", "gpt-6.2-sol",
                                                 "gpt-6.1-sol",   "gpt-6.1-terra", "gpt-6-luna"};
    return models;
}

namespace {
bool isOpenAiChatModel(const std::string& model) {
    const auto& names = maiOpenAiChatModels();
    return std::find(names.begin(), names.end(), model) != names.end();
}

bool hasFiveEfforts(const std::string& model) {
    return isOpenAiChatModel(model) || model == "anthropic/claude-fable-5.2" ||
           model == "anthropic/claude-opus-5.5";
}
}  // namespace

std::optional<MaiCloudModelInfo> maiCloudModelInfo(const std::string& model) {
    // 2026-11-27 官方模型页和 /models 文档；主聊天协议是产品选择，不是 Key 格式推断。
    // 产品云模型统一 Responses；具体账号可用性仍由供应商真实响应决定。
    // https://docs.bigmodel.cn/cn/guide/develop/responses/introduction
    // https://docs.bigmodel.cn/cn/guide/models/glm-5.4
    // https://docs.bigmodel.cn/cn/guide/models/vlm/glm-5.3-flash
    // https://api-docs.deepseek.com/api/list-models/
    if (model == "glm-5.4" || model == "glm-5.3-flash")
        return MaiCloudModelInfo{model, "glm", MaiWireApi::Responses,
                                 true,  true,  {1048576, 131072}};
    if (model == "deepseek-flash" || model == "deepseek-v4-pro")
        return MaiCloudModelInfo{
            model, "deepseek",       MaiWireApi::Responses, model == "deepseek-flash",
            true,  {1048576, 393216}};
    // https://openrouter.ai/anthropic/claude-opus-5.5；两型号均支持图像、工具和五档推理。
    if (model == "anthropic/claude-fable-5.2" || model == "anthropic/claude-opus-5.5")
        return MaiCloudModelInfo{model, "openrouter", MaiWireApi::Responses,
                                 true,  true,         {1000000, 128000}};
    // 免费端点必须保留精确后缀，不能用同名收费型号替代。能力及实际三档由一手文档核对。
    // https://openrouter.ai/particle-ai/particle-1:free
    // https://docs.particle.ai/models
    // https://docs.particle.ai/reasoning
    if (model == "particle-ai/particle-1:free")
        return MaiCloudModelInfo{model, "openrouter", MaiWireApi::Responses,
                                 true,  true,         {1048576, 131072}};
    // 六款模型均支持图像、工具和 105 万上下文，不向未知别名推断能力。
    if (isOpenAiChatModel(model))
        return MaiCloudModelInfo{model, "openai", MaiWireApi::Responses,
                                 true,  true,     {1050000, 128000}};
    return std::nullopt;
}

std::string maiCanonicalCloudModel(const std::string& model) {
    return model == "glm-5.3" ? "glm-5.4" : model;
}

bool maiIsValidReasoningEffort(const std::string& effort) {
    return effort.empty() || effort == "low" || effort == "high" || effort == "max";
}

std::vector<std::string> maiReasoningEffortsForModel(const std::string& model) {
    // 六款 OpenAI 型号统一开放这五档，不下发部分型号拒绝的 none。
    if (hasFiveEfforts(model)) return {"low", "medium", "high", "xhigh", "max"};
    return {"low", "high", "max"};
}

bool maiIsValidReasoningEffortForModel(const std::string& model, const std::string& effort) {
    return maiIsValidReasoningEffort(effort) ||
           (hasFiveEfforts(model) && (effort == "medium" || effort == "xhigh"));
}

std::string maiNormalizeReasoningEffortForModel(const std::string& model,
                                                const std::string& effort) {
    if (!hasFiveEfforts(model) && (effort == "medium" || effort == "xhigh")) return "high";
    return effort;
}

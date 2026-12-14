// 文件作用：每次模型请求读取当前账号 Key，按模型名选供应商地址；不经模型代理。
#include "agent/DesktopAccountModelClient.h"

#include <utility>

#include <QUrl>

#include "MaiCloudModelCatalog.h"
#include "MaiRoutedModelClient.h"
#include "MaiSystemProxy.h"

namespace {

std::string toUtf8(const QString& value) {
    const QByteArray bytes = value.toUtf8();
    return std::string(bytes.constData(), static_cast<std::size_t>(bytes.size()));
}

QString providerBaseUrl(const DesktopAccountModelClient::Config& config, const QString& provider) {
    if (provider == QStringLiteral("glm")) {
        // 旧官方 Chat 地址只在这个明确迁移点归一；自有/测试端点保持用户配置。
        if (config.glmBaseUrl == QStringLiteral("https://open.bigmodel.cn/api/paas/v4") ||
            config.glmBaseUrl == QStringLiteral("https://open.bigmodel.cn/api/paas/v4/"))
            return QStringLiteral("https://open.bigmodel.cn/api/v1");
        return config.glmBaseUrl;
    }
    if (provider == QStringLiteral("deepseek")) return config.deepseekBaseUrl;
    if (provider == QStringLiteral("openrouter")) return config.openrouterBaseUrl;
    if (provider == QStringLiteral("openai")) return config.openaiBaseUrl;
    return {};
}

// 系统代理按目标 URL 查询，每次重定向也重新查询，遵守 PAC 和绕过规则。
// 代理凭据只交给 curl 的代理认证选项，不能写入模型地址或日志。
bool resolveSystemModelProxy(const std::string& url, MaiModelProxy& result) {
    result = {};
    const QUrl target = QUrl::fromEncoded(QByteArray::fromStdString(url));
    if (!target.isValid() || target.host().isEmpty()) return false;
    // 本机测试服务不应把请求和测试令牌送到系统代理，和附件下载保持一致。
    if (target.host() == QStringLiteral("localhost") || target.host() == QStringLiteral("127.0.0.1") ||
        target.host() == QStringLiteral("::1"))
        return true;
    const auto proxy = maiSystemProxyForUrl(url);
    if (proxy.mode == MaiSystemProxyMode::Direct) return true;
    if (proxy.mode != MaiSystemProxyMode::Http && proxy.mode != MaiSystemProxyMode::Socks5) return false;
    QUrl address = QUrl::fromEncoded(QByteArray::fromStdString(proxy.url));
    if (!address.isValid() || address.host().isEmpty()) return false;
    // Core sets the explicit curl authentication fields, so remove userinfo
    // from the address after decoding it into those fields.
    result.username = toUtf8(address.userName(QUrl::FullyDecoded));
    result.password = toUtf8(address.password(QUrl::FullyDecoded));
    address.setUserInfo({});
    result.url = toUtf8(address.toString(QUrl::FullyEncoded));
    return true;
}

}  // namespace

QStringList DesktopAccountModelClient::supportedModels() {
    QStringList models{QStringLiteral("glm-5.4"), QStringLiteral("glm-5.3-flash"),
                       QStringLiteral("deepseek-flash"), QStringLiteral("deepseek-v4-pro"),
                       QStringLiteral("anthropic/claude-fable-5.2"), QStringLiteral("anthropic/claude-opus-5.5")};
    for (const auto& id : maiOpenAiChatModels()) models.append(QString::fromStdString(id));
    return models;
}
QString DesktopAccountModelClient::providerTitle(const QString& model) {
    const auto info = maiCloudModelInfo(model.toStdString());
    if (!info) return {};
    if (info->provider == "openai") return QStringLiteral("OpenAI");
    if (info->provider == "glm") return QStringLiteral("智谱 GLM");
    if (info->provider == "deepseek") return QStringLiteral("DeepSeek");
    // Show the same model family as iOS. The account route remains OpenRouter.
    if (info->provider == "openrouter") return model.startsWith("anthropic/") ? QStringLiteral("Claude")
                                                                             : QStringLiteral("OpenRouter");
    return {};
}
QString DesktopAccountModelClient::displayName(const QString& model) {
    // Only registered IDs get a friendly label. Never infer routing from a prefix.
    const auto info = maiCloudModelInfo(model.toStdString());
    if (!info || info->provider != "openai") return model;
    const auto suffix = model.lastIndexOf('-');
    return model.left(suffix).toUpper() + " " + model.mid(suffix + 1, 1).toUpper() + model.mid(suffix + 2);
}
QString DesktopAccountModelClient::baseUrlForProvider(const Config& config, const QString& provider) {
    return providerBaseUrl(config, provider);
}

DesktopAccountModelClient::DesktopAccountModelClient(Config config) : config_(std::move(config)) {
    MaiRoutedModelConfig routed;
    // 这里只列产品提供的型号，供应商、协议和能力统一来自 Core 目录。
    // 每条 route 的凭据回调在 stream 时执行，不能捕获构造时的旧 Key。
    for (const auto& model : supportedModels()) {
        const auto info = maiCloudModelInfo(toUtf8(model));
        if (!info) continue;
        const QString provider = QString::fromStdString(info->provider);
        MaiModelRoute route;
        route.modelNames = {info->model};
        route.config.baseUrl = toUtf8(providerBaseUrl(config_, provider));
        route.config.wire = info->wire;
        route.config.contextLimits = [modelName = info->model, limits = info->contextLimits](const std::string& model) {
            return model == modelName ? limits : MaiModelContextLimits{};
        };
        route.config.prepareImage = config_.prepareImage;
        route.config.proxyResolver = config_.proxyResolver ? config_.proxyResolver : resolveSystemModelProxy;
        route.apiKeyProvider = [provider, keyProvider = config_.keyProvider,
                                baseConfigured = !route.config.baseUrl.empty()] {
            return baseConfigured && keyProvider ? toUtf8(keyProvider(provider)) : std::string();
        };
        routed.routes.push_back(std::move(route));
    }
    routed_ = makeMaiRoutedModelClient(std::move(routed));
}

MaiWireApi DesktopAccountModelClient::wireApi() const {
    return routed_->wireApi();
}

std::optional<MaiWireApi> DesktopAccountModelClient::wireApiForModel(const std::string& model) const {
    return routed_->wireApiForModel(model);
}

MaiModelContextLimits DesktopAccountModelClient::contextLimits(const std::string& model) const {
    return routed_->contextLimits(model);
}

std::string DesktopAccountModelClient::usageProviderForModel(const std::string& model) const {
    // 仅查询无凭据的路由身份，不读取账号 Key；与实际采样、冷历史校验共用同一来源。
    return routed_->usageProviderForModel(model);
}

MaiResult<std::size_t> DesktopAccountModelClient::requestBodyBytes(const MaiModelRequest& request) {
    return routed_->requestBodyBytes(request);
}

bool DesktopAccountModelClient::isConfiguredForModel(const std::string& model) const {
    const auto info = maiCloudModelInfo(model);
    if (!info || !config_.keyProvider) return false;
    const QString provider = QString::fromStdString(info->provider);
    const QString baseUrl = providerBaseUrl(config_, provider);
    return !baseUrl.isEmpty() && !config_.keyProvider(provider).isEmpty();
}

bool DesktopAccountModelClient::canAcquireCredentialForModel(const std::string& model) const {
    const auto info = maiCloudModelInfo(model);
    return info && routed_->wireApiForModel(model).has_value() &&
        !providerBaseUrl(config_, QString::fromStdString(info->provider)).isEmpty() &&
        config_.acquireCredential &&
        (!config_.credentialAcquisitionAvailable || config_.credentialAcquisitionAvailable());
}

MaiError DesktopAccountModelClient::stream(const MaiModelRequest& request, const MaiStreamSink& sink,
                                           const std::atomic<bool>& cancel) {
    if (cancel.load()) return {MaiErrorCode::Canceled, "Model request canceled."};
    if (canAcquireCredentialForModel(request.model)) {
        const auto info = maiCloudModelInfo(request.model);
        bool acquired = false;
        try {
            // The host checks login lifetime even when its key is cached. Only
            // a missing selected key can start one control-plane acquisition.
            // Nothing has reached a provider yet, and this request is not
            // restarted after routed_->stream (including partial/error output).
            acquired = config_.acquireCredential(QString::fromStdString(info->provider), cancel);
        } catch (...) {}
        if (cancel.load()) return {MaiErrorCode::Canceled, "Model request canceled."};
        if (!acquired)
            return {MaiErrorCode::NotConfigured, "The selected provider credential is unavailable."};
    }
    return routed_->stream(request, sink, cancel);
}

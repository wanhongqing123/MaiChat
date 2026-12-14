// 文件作用：按会话的固定型号选择共享路由，将原生协议请求直连对应供应商。
// 账号 Key 回调在模型工作线程调用；宿主须保证回调线程安全且不记录密钥。
#pragma once

#include <QString>
#include <QStringList>
#include <functional>
#include <memory>
#include <optional>

#include "MaiModelClient.h"

class DesktopAccountModelClient final : public MaiModelClient {
public:
    struct Config {
        QString glmBaseUrl;
        QString deepseekBaseUrl;
        QString openrouterBaseUrl;
        // OpenAI shares the Responses route; each request reads its current account key.
        QString openaiBaseUrl = QStringLiteral("https://api.openai.com/v1");
        // 只读取宿主缓存，不发网络请求；纯配置查询也可在 UI 线程调用。
        std::function<QString(const QString&)> keyProvider;
        // Invoked on the model worker before this request's first transport;
        // it validates login lifetime and acquires only the selected provider.
        // Availability remains a pure query; it is separate from configured.
        std::function<bool(const QString&, const std::atomic<bool>&)> acquireCredential;
        std::function<bool()> credentialAcquisitionAvailable;
        MaiModelImagePreparer prepareImage;
        // 测试可注入确定的逐跳网络路由；正式配置为空时在模型工作线程查询系统代理。
        std::function<bool(const std::string&, MaiModelProxy&)> proxyResolver;
    };

    // One desktop offer list for routing and both creation-center backends.
    // Pure metadata queries: no credentials, transport or storage access.
    static QStringList supportedModels();
    static QString providerTitle(const QString& model);
    static QString displayName(const QString& model);
    static QString baseUrlForProvider(const Config& config, const QString& provider);
    explicit DesktopAccountModelClient(Config config);
    MaiError stream(const MaiModelRequest& request, const MaiStreamSink& sink,
                    const std::atomic<bool>& cancel) override;
    MaiWireApi wireApi() const override;
    std::optional<MaiWireApi> wireApiForModel(const std::string& model) const override;
    MaiModelContextLimits contextLimits(const std::string& model) const override;
    std::string usageProviderForModel(const std::string& model) const override;
    MaiResult<std::size_t> requestBodyBytes(const MaiModelRequest& request) override;
    bool isConfiguredForModel(const std::string& model) const;
    bool canAcquireCredentialForModel(const std::string& model) const;

private:
    Config config_;
    std::unique_ptr<MaiModelClient> routed_;
};

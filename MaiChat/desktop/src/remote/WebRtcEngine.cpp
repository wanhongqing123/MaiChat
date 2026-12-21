// 远控只允许原生 WebRTC。没有平台引擎的构建明确禁用入口和屏幕共享。
#include "remote/WebRtcEngine.h"

namespace RemoteDesktop {
#if defined(MAICHAT_REMOTE_WEBRTC) && defined(Q_OS_WIN)
IWebRtcEngine* createWebRtcEngineWindows();
#elif defined(MAICHAT_REMOTE_WEBRTC) && defined(Q_OS_MACOS)
IWebRtcEngine* createWebRtcEngineMac();
#else
namespace {
class NullWebRtcEngine final : public IWebRtcEngine {
public:
    bool canShareScreen() const override { return false; }
    void setRemoteVideoCallback(RemoteVideoCallback) override {}
    void setErrorCallback(ErrorCallback) override {}
    void setCustomMessageCallback(CustomMessageCallback) override {}
    void setRemoteVideoSizeCallback(RemoteVideoSizeCallback) override {}
    bool sendCustomMessage(int, const QByteArray&, bool, bool) override { return false; }
    void bindRemoteView(const QString&, void*) override {}
    QString sdkVersion() const override { return QString(); }
    bool startScreenShare(const WebRtcSessionParams&) override { return false; }
    std::optional<CaptureGeometry> localCaptureGeometry() const override {
        return std::nullopt;
    }
    bool startViewing(const WebRtcSessionParams&, void*) override { return false; }
    void stop() override {}
    bool isActive() const override { return false; }
};
}  // namespace
#endif

bool isWebRtcAvailable() {
#if defined(MAICHAT_REMOTE_WEBRTC) && (defined(Q_OS_MACOS) || defined(Q_OS_WIN))
    return true;
#else
    return false;
#endif
}

IWebRtcEngine* createWebRtcEngine() {
#if defined(MAICHAT_REMOTE_WEBRTC) && defined(Q_OS_WIN)
    return createWebRtcEngineWindows();
#elif defined(MAICHAT_REMOTE_WEBRTC) && defined(Q_OS_MACOS)
    return createWebRtcEngineMac();
#else
    return new NullWebRtcEngine();
#endif
}
}  // namespace RemoteDesktop

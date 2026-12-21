// WebRTC 远程桌面引擎。平台实现负责视频轨、数据通道和主线程回调。
#pragma once

#include <QByteArray>
#include <QString>
#include <functional>
#include <optional>

#include "remote/CaptureGeometry.h"

// Existing engine interface shared by the platform adapters. The controller
// supplies the peer identity only after verifying the accepted device pair.
namespace RemoteDesktop {

struct WebRtcSessionParams {
    QString userId;
    QString roomId;
    QString peerUserId;
    QString iceServers;  // Ephemeral TURN configuration, never sent to the peer.
};

class IWebRtcEngine {
public:
    // 远端画面可用性变化。SDK 回调来自其内部线程，实现方负责切回主线程，
    // 调用方可以直接碰 UI。
    using RemoteVideoCallback = std::function<void(const QString& userId, bool available)>;
    // 协商或推流失败。空实现平台不会触发。
    using ErrorCallback = std::function<void(int code, const QString& message)>;
    // 收到对端自定义消息（远程输入）。同样已切回主线程。
    using CustomMessageCallback =
        std::function<void(const QString& userId, int cmdId, const QByteArray& payload)>;
    // 接收端解码到的编码帧像素尺寸。首帧到达时给一次，之后编码参数变化再给。
    //
    // 它只描述编码帧，不等于被控屏幕。控制端先按它算 Qt surface 的外层 Fit，
    // 再结合 Accept 的 CaptureGeometry 排除编码帧内部补边。
    using RemoteVideoSizeCallback =
        std::function<void(const QString& userId, int width, int height)>;

    virtual ~IWebRtcEngine() = default;
    virtual bool canShareScreen() const { return true; }

    // SDP stays on the authenticated MaiIM stream.
    virtual void setDescriptionHandler(std::function<void(const QString&)>) {}
    virtual void receiveDescription(const QString&) {}

    virtual void setRemoteVideoCallback(RemoteVideoCallback callback) = 0;
    virtual void setErrorCallback(ErrorCallback callback) = 0;
    virtual void setCustomMessageCallback(CustomMessageCallback callback) = 0;
    virtual void setRemoteVideoSizeCallback(RemoteVideoSizeCallback callback) = 0;

    // 仅通过已协商的数据通道发送输入。
    virtual bool sendCustomMessage(int cmdId, const QByteArray& payload, bool reliable,
                                   bool ordered) = 0;

    // 把远端画面绑定到原生窗口句柄。已知远端 userId 后即可调用；实现方在
    // 协商成功后应用订阅。渲染窗口可能晚于协商才创建，故与 startViewing 分开。
    virtual void bindRemoteView(const QString& userId, void* renderWindow) = 0;

    // SDK 版本号；取不到返回空串。用于启动自检与问题上报。
    virtual QString sdkVersion() const = 0;

    // 被控端：发布屏幕轨道。
    virtual bool startScreenShare(const WebRtcSessionParams& params) = 0;

    // 最近一次成功选定的本地采集坐标系。只在 startScreenShare 成功后读取；
    // 拿不到时返回 nullopt，Accept 不带扩展字段，让对端保持旧映射。
    virtual std::optional<CaptureGeometry> localCaptureGeometry() const = 0;

    // 控制端：订阅远端屏幕轨道，渲染到给定原生窗口句柄。
    virtual bool startViewing(const WebRtcSessionParams& params, void* renderWindow) = 0;

    // 两端通用：关闭连接并停止一切采集/渲染。可重复调用。
    virtual void stop() = 0;

    virtual bool isActive() const = 0;
};

// Whether a platform remote engine is available. With desktop support off,
// UI 应据此隐藏或禁用远程桌面入口。
bool isWebRtcAvailable();

// 创建引擎实例。SDK 不可用时返回一个所有操作都失败的空实现，
// 而不是 nullptr——调用方不必到处判空。
IWebRtcEngine* createWebRtcEngine();

}  // namespace RemoteDesktop

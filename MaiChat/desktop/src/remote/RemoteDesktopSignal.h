// 文件作用：桌面端远程桌面连接与控制；RemoteDesktopSignal 负责信令载荷与状态转换，本文件给出其声明。
// 对外边界：本文件给出 RemoteDesktopSignal 的类型和函数声明；参数、返回值和对象生命周期以此为准。
// 直接依赖：remote/CaptureGeometry.h；实现与这些接口协作。
#pragma once

#include <QString>
#include <optional>

#include "remote/CaptureGeometry.h"

// 远程桌面信令：借道现有 IM 文本消息通道传输，不新增 IM 消息类型。
//
// 载荷形如：<不可见前缀>[remote-desktop]{"v":2,"type":"invite",...}
// 不可见前缀让信令不污染聊天记录展示；应用层识别后直接转交控制器，
// 既不入库也不产生未读红点。
namespace RemoteDesktopSignals {

enum class Type {
    Unknown,  // 不是信令（普通聊天文本），或版本/格式不被支持
    Invite,   // 控制端 → 被控端：请求查看屏幕
    Accept,   // 被控端 → 控制端：同意，附房间号
    Reject,   // 被控端 → 控制端：拒绝，附原因
    Stop,     // 任一端 → 对端：结束会话
    Discover, // IM 设备发现；不创建远控会话或触发授权弹窗
    Device,   // 设备能力响应，仅回给发起发现的设备
    Notice    // 被控端 → 控制端：会话中的状态播报，附 noticeCode
};

// Notice 的取值。传码不传文案：文案属于展示层，控制端可以自己决定怎么呈现，
// 而且将来改文案不必要求两端同时升级。
namespace NoticeCodes {
// 被控端切到了安全桌面（UAC 提权框 / 锁屏 / Ctrl+Alt+Del）。
// 此时画面采不到、输入注不进，远程表现为"卡住 + 点不动"——必须告诉控制端
// 这是在等人操作，而不是断网或崩溃。
extern const char kSecureDesktopEntered[];
extern const char kSecureDesktopLeft[];
// Mac 的屏幕录制、辅助功能分别授权。观看正常时也可能不能控制。
extern const char kMacAccessibilityDenied[];
extern const char kMacAccessibilityRestored[];
}  // namespace NoticeCodes

struct Signal {
    Type type = Type::Unknown;
    QString sessionId;
    QString roomId;
    // 无人值守模式下的密码证明；有人值守模式可空。明文密码永不出现在信令里。
    QString authProof;
    QString reason;
    // 仅 Notice 使用，取 NoticeCodes 里的常量。
    QString noticeCode;
    // 仅 Accept 使用。v1 的可选扩展：老端会忽略这个 JSON 对象，新端在字段
    // 缺失或校验失败时也保持旧的“按编码帧直接归一化”行为。
    std::optional<RemoteDesktop::CaptureGeometry> captureGeometry;
    // v2 将账号内的具体端点绑定到整个连接生命周期。v1 仅能解析，不能驱动连接。
    QString sourceDeviceId;
    QString targetDeviceId;
    QString deviceName;
    QString platform;
    bool canShareScreen = false;
    bool available = false;
    int protocolVersion = 2;
    QString sdp;  // Only valid for directed offer/answer notices on MaiIM.
};

// v2 必须按设备定向。解析保留 v1 的只读兼容，但控制器不得据无端点的 v1 建连。
constexpr int kProtocolVersion = 2;

// 便于测试与排错：允许调用方拿到裸前缀。
QString signalPrefix();
// 与账号服务及 iOS 使用同一个远控设备标识，不能取代账号和会话授权。
QString mediaUserId(const QString &ownerUserId, const QString &deviceId);

// 这段文本是否是远程桌面信令（只看前缀，不做完整解析）。
bool isSignalText(const QString& text);

QString encodeSignal(const Signal& signal);

// 任何无法可靠解析的输入都返回 type=Unknown，绝不抛异常：
// 这个函数直接吃用户可控的 IM 文本，必须对畸形输入免疫。
Signal decodeSignal(const QString& text);

}  // namespace RemoteDesktopSignals

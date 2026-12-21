// 文件作用：桌面端远程桌面连接与控制；RemoteInputProtocol 负责协议字段、编码解码及版本兼容，本文件给出其声明。
// 对外边界：本文件给出 RemoteInputProtocol 的类型和函数声明；参数、返回值和对象生命周期以此为准。
#pragma once

#include <QByteArray>
#include <QString>
#include <QVector>

// 远程输入协议：控制端 → 被控端的鼠标/键盘事件编解码。
//
// 走 WebRTC 数据通道，按可靠性分两条通道（cmdID 见 kCmdIdUnreliable /
// kCmdIdReliable）。本文件只做纯粹的编解码，不碰传输、不碰注入，便于单测。
//
// 坐标一律归一化到 [0,1]（相对被控端被采集的那块屏幕），不传像素：
// 两端分辨率、DPI 缩放、控制端窗口大小都可以不一致。
namespace RemoteInput {

constexpr int kProtocolVersion = 1;

// 移动走不可靠不有序（丢了下一包就纠正回来）；按键/滚轮/文本走可靠有序
// （丢一条会留下"按下没抬起"的悬空状态）。同一 cmdID 内 reliable/ordered
// 由两端预协商相同的通道编号。
constexpr int kCmdIdUnreliable = 2;
constexpr int kCmdIdReliable = 3;

// 客户端沿用跨端约定的 1 KiB 输入包上限。
constexpr int kMaxPacketBytes = 1024;

// 两条通道共用应用层发送预算，优先保证按键释放。
constexpr int kMaxMessagesPerSecond = 30;
constexpr int kMaxBytesPerSecond = 16 * 1024;

// 包从哪条通道走。两条通道的丢包语义完全不同（不可靠通道丢包是设计的一部分，
// 可靠通道丢包说明出事了），收发两端的处理策略都要据此分开，所以放协议层。
enum class Channel {
    Unreliable,  // 移动：丢了下一包就纠正回来
    Reliable     // 按键/滚轮/文本：丢了会留下悬空状态
};

enum class EventType {
    Unknown,      // 解析不出来的事件：跳过，不让整包报废
    MouseMove,
    MouseButton,
    MouseWheel,
    Key,
    Text,
    ReleaseAll    // 全部抬起：会话收尾与看门狗兜底用
};

enum class MouseButton { Left, Right, Middle };

struct Event {
    EventType type = EventType::Unknown;
    // 归一化坐标，鼠标类事件有效。
    double x = 0.0;
    double y = 0.0;
    MouseButton button = MouseButton::Left;
    // 按下为 true，抬起为 false。MouseButton / Key 有效。
    bool pressed = false;
    // 滚轮增量，一格 120，正数向上。
    int wheelDelta = 0;
    // 平台虚拟键码（Windows VK_*）。
    quint32 keyCode = 0;
    // 已上屏的文本（IME 成词结果、手机软键盘输入）。
    QString text;
};

struct Packet {
    int protocolVersion = 0;
    // 绑定会话：被控端据此拒收上一场会话的残留输入。
    QString sessionId;
    // 自增序号。被控端发现跳号跨度过大时先全抬再继续，避免悬空按键。
    quint32 sequence = 0;
    QVector<Event> events;
};

QByteArray encodePacket(const Packet& packet);

// 任何无法可靠解析的输入都返回 false 并保持 out 不变。这个函数直接吃网络
// 来的字节，必须对畸形输入免疫：坏包一律丢弃，绝不半解析后驱动注入。
bool decodePacket(const QByteArray& payload, Packet* out);

// 编出来的包是否塞得进单个 WebRTC 包。发送方据此决定是否拆分。
bool fitsInOnePacket(const Packet& packet);

// 坐标钳到 [0,1]。编解码两侧都会调用：坏包不该把光标甩到屏幕外。
double clampNormalized(double value);

}  // namespace RemoteInput

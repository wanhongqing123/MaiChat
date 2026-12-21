// 文件作用：桌面端运行日志；AppLog 负责应用日志记录与输出，本文件给出其声明。
// 对外边界：本文件给出 AppLog 的类型和函数声明；参数、返回值和对象生命周期以此为准。
#pragma once

#include <QString>

// 应用日志文件。默认开启，无需任何开关。
//
// 存在的理由：这个应用的问题大多发生在"用户那台机器上、装完的正式包里"——
// 跨机远程桌面、IM 连接、WebRTC 进房。而 Windows 上 exe 是 GUI 子系统
// （/SUBSYSTEM:WINDOWS），双击启动时 stderr 没有去处，qWarning 写了等于没写；
// macOS 双击 .app 同理。没有落盘的日志，排障就只能靠反复追问用户现象。
//
// install() 会接管 Qt 的消息处理器，因此**所有** qDebug / qInfo / qWarning /
// qCritical（包括 Qt 自身发出的）都会自动进这个文件，不需要改调用方。
// 消息内的 CR/LF 以可见转义保存，每条 Qt 消息始终只占一条物理记录。
//
// 文件命名与留存：
//
//   maichat-20260731.log         今天，正在写的那个
//   maichat-20260731.1.log       今天写满 5MB 滚出来的第一段（序号按时间递增）
//   maichat-20260730.log         昨天
//   maichat-20260731-p8124.log   同机第二个实例（见下）
//
// 按天分文件是因为用户描述问题时给的是时间——"昨天下午连不上"，能直接定位到
// 文件，而不是在一个大文件里翻。单个文件超过 5MB 再按序号滚，保留 7 天。
//
// 同机双开是这个产品的正常用法。两个
// 进程往同一个文件里追加会交错，轮转还会互相改名对方的文件——一份两个账号
// 混在一起的日志比没有日志更误导人。所以第一个实例用干净的文件名，之后的
// 实例各自带 -p<pid> 后缀。
namespace AppLog {

// 在 main() 里尽早调用，且必须在 setApplicationName / setOrganizationName
// 之后——日志目录是按这两个名字推导出来的。重复调用无副作用。
void install();

// 当前日志文件的完整路径。跨天或按大小滚动后仍指向正在写的那个。
QString filePath();

// 日志目录。出问题时让用户整个目录打包发过来最省事。
QString directoryPath();

struct ReadResult {
    bool available = false;
    QString text;
    int lineCount = 0;
    bool truncated = false;
    int redactedRecords = 0;
};

// 在工作线程读取本进程正在使用的日志文件；只读取本次打开后追加的记录，
// 排除此前同日运行留下的旧格式内容。打开偏移会随跨日或大小轮转重新设置。
// 不隐式安装日志器、不创建目录、不扫描轮转文件，也不接受任意文件路径。
// 最多读取该范围的64KiB尾部、返回至多200行；舍弃不完整记录，含凭据标记的
// 整条消息（含转义后的多行内容）脱敏。不请求对端日志、不读取账号数据库、不自动发送。
ReadResult readCurrentTail(int maximumLines = 100);

}  // namespace AppLog

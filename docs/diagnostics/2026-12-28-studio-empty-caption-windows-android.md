# 工作站附件空配文收发

2026-12-28 20:06–20:20（北京时间）。基线 57253d824，MaiIM b4761bc6f，Qt 和 Android 004a4d888。

## 复现与预期

本人进入已授权的工作站会话，空编辑器分别拖入图片、文件并发送。在 Android 直接发送录音，另一次通过文字输入发送带空格和换行的配文。检查发送帧、同账号另一安装收到的副本、下载完成后的确认以及重开后的原件。预期无配文时只有附件和显式空串，有配文时保留原文。无附件且无正文时拒绝发送。

旧代码中 Qt 的 StudioSessions::send 和 Android 的 StudioFrame.input 自动补图片或文件提示，StudioDialog 直接录音分支指定回复指令。基线新增断言复现了 Qt 拖放帧正文非空、Android 两个默认配文和 SDK CreateFileMessage 拒绝有效附件空正文。

## 改动边界

- 仅本人 owner/inbox 到工作站非 catalog 会话的 input 可以携带有效附件与字符串 text=""。发送端把仅空白的附件配文归一为空串。缺字段、非字符串、纯空白帧、无附件空消息、空的工作站回复和工作站互发空正文仍拒绝。授权、附件下载和确认沿用原路径。
- 同账号副本和本地恢复使用原附件。工作站发回的旧语音提示仍按旧规则隐藏。本人输入不按文案猜测意图，手写同名配文保留。旧版发送端已经写入的提示可能在本人历史中可见，未回填或改写。
- 首次使用需协调服务、工作站和客户端版本。未给旧接收方重新拼接指令，未改普通 IM、远程 Session 语音识别或只读历史接口。

## 本地验证

- Windows 11 x64，MSVC 2022，Qt 6.12.0 Release。复用构建缓存，沿用已有 LF 构建清单，按基线 CMake 补入 MaiReceivedCommand.cpp。MaiIM build-sdk.py --target win32-x64 的 CTest 4/4。覆盖 JSON 路由、上传、投递、下载请求、字段类型和工作站互发限制。MaiIM.lib SHA-256 为 9d982af33655dc95fc73acb208993ed48653e6f649d66daa554e1a38ed66084b。
- 隔离桌面 MainWindowLayoutTest 在 100% 和 150% 各 13/13（含初始化和清理）。studioAttachmentOnlyInput 验证副本下载、重复投递、无效元数据及原文。studioSessionsUseOrdinaryComposer 验证拖放、逐字节比对、恢复及旧语音播放。检查两档 recent-open 截图，无自动配文。
- 本地便携包 004a4d888 共 134 个文件，暂存与解压内容一致。两处以仅系统 PATH 运行 --smoke，进程 29836、49612 均加载包内 WebRTC 并返回 0。maichat.exe SHA-256 为 7f0cd90cf89bc1059d4b5a4679810956af324ef3746d4cb04018d72ead662f04。ZIP SHA-256 为 ba49a17279f1f32a537af98874a7ac207fcafcf5f641f89d50c05bc51bba8965。
- Android 复用 Gradle 缓存，源集指向本次检出。Windows 下缩短 JVM 临时路径后，离线 Studio 测试含本地模拟服务 33/33，无跳过。验证 SQLite 重开、原件字节、旧提示同名配文和语音时长。API 29 x86_64 只读模拟器运行不含 ARM JNI 的测试包，workstationM4aContainsOriginalSamples 1/1，合成 AAC 经 M4A 封装后仍为 32 帧、16 kHz、单声道，副本正文为空、时长 2 秒。未验证 Android ARM 真机或线上跨端投递。
- 全用合成数据。未替换现装，未部署或发布。保留本地日志、截图、便携 ZIP 和交接增量用于复核。

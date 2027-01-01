# 桌面语音输入和 iOS 工作站会话图标

2027-01-02，北京时间 05:45 至 06:28。两处都使用合成输入或虚构目录，没有登录真实聊天账号进行测试。

## 桌面输入栏

复现时进入私聊或 MaiStudio 会话，底部命令按钮右侧无录音入口。Windows 采集文件已存在，但原构建未引入。预期点击麦克风后可取消、在原光标处转写或直接发语音。发原声时保留文字和待发送附件，切换会话后不处理上个会话的识别结果。

- 采集约定 `e82151386`，Windows WASAPI `e211ef8a1`，共用界面及 macOS 采集 `8fb76b90f`，补充回归 `c6f93ce7b`。普通私聊发单个声音元素，工作站沿用移动端的语音文件格式。仅用户选择转文字时才使用语音识别临时凭据，PCM 从客户端直发识别服务。
- macOS arm64、Qt 6.12 Cocoa，复用本地构建的 bin/MaiChat.app，隔离目录运行 --smoke，PID 16781，正常退出。可执行文件 SHA-256 为 `3263e0c02c177af8272ccccbbe6de96fc9926b7dc7596096ca29e92287bd5311`，已检查麦克风用途说明。合成测试 desktop_voice_input_test 三档各 4/4。afinfo 确认单声道 AAC、16 kHz、1 秒。检查 640 和 400 宽录音栏以及主窗口实际编辑器截图。
- 腾讯 SDK 模拟发送和回执测试 57/57，应用 89/89。main_window_layout_test 的 commandButtonStaysAvailableWithoutLegacyBinding、studioAttachmentOnlyInput、studioSessionsUseOrdinaryComposer、studioComposerDragAndActivity 在 1、1.5、2.25 倍各 6/6，计数含初始化和清理。
- Windows 协作者回报同源 MSVC Release 整包 137 项解包比对通过，暂存和解包各自启动 PID 50500、54652 正常退出。两个 CTest 目标通过，三档合成和模拟 COM 均通过。未使用真实麦克风、在线识别或真实收件人，未安装或发布桌面应用。

## 工作站目录

进入包含不同助手的同一设备。原目录只发会话名称和 ID，手机只能按 ID 选机器人颜色。预期同名会话也能按真实助手显示独立图标，不加可见文字。

- MaiStudio maistudio/main `9f1bea7f9` 发送可选 agent。MaiChat main `599aabf95` 在匹配目录结束帧后发布来源映射，原 titles 和排队授权判断保持原状。iOS 以设备与会话 ID 读取，缓存离线快照，未知值或旧版使用原机器人。图标沿用 MaiStudio 的两个 SVG。
- MaiStudio 主进程类型检查通过。旧缓存 7.1.22 的原生 SDK 在附件大小边界测试失败。核验本机 7.1.28 发布包摘要，独立重建 Node 桥接后 tests/electron/studio 22 个文件共 231 项通过。服务 studio-directory、studio、studio-stream 三组 53 项通过。test-studio-inbox.sh 覆盖两个设备相同会话 ID、旧响应、目录结束、缓存恢复。
- iOS Release 7.1.4（412），原应用标识和开发签名，推送预检通过。二进制 SHA-256 为 `9015061ccdcc7b0a083600da89284bcfb8be3f70e4e1a1248601d32f86513aba`。assetutil 验证两套矢量资源。用同一 SwiftUI 图标组件在 Mac 渲染浅色和深色样例。iPhone 14 Pro Max 原位覆盖 411 后回读 412，原数据容器可访问，工作站目录原有 10 项均保留。此检查只比对目录项名称。系统锁屏拒绝启动，独立验收程序已移除，未卸载 MaiChat。未部署线上目录服务或替换现有 MaiStudio 进程，真实新版工作站的端到端显示仍待验证。

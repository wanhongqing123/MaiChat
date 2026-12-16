# 桌面与 iOS 远端工具记录、指令和附件

2026-12-16 上海时间 16:50 至 17:23。Mac 源起点 88a24b098，合入 6140e4ce8 的桌面任务入口。Qt 改动 6649904b8，iOS 230b407c0，CodexAgent 固定到 b6cf5879c。使用自有测试消息、隔离临时目录、测试账号和回环服务。未执行截图中的定时任务。

## 复现和定位

1. 打开 Windows 自研 Agent 的远端会话，在一轮里连续调用两次 Shell 和两次内置工具，查看实时消息、翻历史并展开最后一次调用。旧 Qt 同一用例生成四张卡，每条时间另占一行。旧 iOS 解码时未保留原始轮次，展示层只会合并单条消息内部的工具。
2. 所属电脑的 DesktopCodexSyncHost 只给独立连接器的命令发布了可读详情标识。自研后端能在本机读存储，但没有接受同账号设备的对应查询。只改接收端分组无法显示字段。
3. 在连接器执行 /status，旧版 ConnectorCommandButton 单独创建 QDialog。输入器还把文件导入能力绑在加号控件上。本机连接器拒收非图片，远端连接器也把全部引用当图片读取。

## 行为

- Qt RemoteAgentPanel 和 iOS AIMessage 数据投影把同一轮相邻的独立工具合并。文本、提问、媒体及不同轮次保持边界。每个成员保留原始消息标识，展开成员才查询输入、输出和错误。普通消息同步仅附带元数据，Core 的存储游标留在所属电脑，查询不恢复已关闭的执行器。旧宿主未提供内容的记录需要更新宿主并重新同步。
- iOS 的 IM 由 ChatView 组装，创作中心由 AIAssistantMessageList、AIMessageRow、AICreatorMessageProjection 组装，工具头和正文共用 ConversationToolGroupHeader 和 ConversationMessageView。iOS 查看桌面连接器会话走同一远端行，未在手机启动独立 Codex。长命令预览只占一行，详情可选取完整参数。
- 桌面输入区只留终端按钮。可粘贴、拖放，或在输入框使用系统打开快捷键选择文件。保留设备栏的新建加号、手机附件面板。本机普通文件使用可编辑路径引用。远端连接器从已授权的会话附件读图片，其他文件保存到所属电脑的真实工作区 .maichat/session-attachments 下，指令仅引用相对路径。未提供可写工作区时拒绝导入文件。
- 斜杠命令和回复显示为当前界面内的临时消息，不写入模型历史，不发给 IM 联系人。保留清空确认。自研桌面会话支持 /status、/plan、/build、/models、/model、/diff、/interrupt、/compact、/help，本机另有 /permissions 和 /clear。草稿、移动端所属会话按能力缩减。/goal 和 /btw 仍限独立连接器，不以普通提示词模拟。/compact 只回报请求是否提交，未用真实付费模型运行压缩。

## 验证

- Mac arm64 27.2，复用 mac-local-history-20261209/build。修复前 remoteNativeToolRunKeepsEachSource 实际 4 张，期望 1 张。修复后折叠、逐项展开、文本和轮次边界通过。核对展开截图，末项显示自己的参数与输出。宿主工具 64、运行时 27、会话视图 33、会话同步选例 18、安装目录布局 48 和 150% 布局 4、连接器选例 8 均通过，数字含初始化和清理。扩展布局回归发现模型菜单锚点偏移，恢复到可见的更多按钮后重跑通过。
- Rust 独立字段分页测试通过。Qt 通过真实内嵌库和回环模型检查工具冷、热读取与 Plan/Build 切换，未增加模型请求。连接器 WSS 加 HTTPS 三轮覆盖图文、纯图、PNG 加 Markdown 文件，核对落盘字节、相对路径、账号切换和重复投递。官方 CLI 回环独立、附加与并行均通过。
- iOS 26.5 模拟器，复用 ios-current。录屏和截图覆盖远端四项工具、点击第四项的三次只读请求、长字段转横屏后变宽变矮和回到竖屏，以及本机工具流式增量和分隔线、IM 长命令与结构化字段，共 5 项。另跑独立连接器真实样本回放 1 项通过。横屏以录屏核验，单张 App 截图有方向裁切。未覆盖真机或实际 Windows 联机。
- 本地 macOS 6.0.4 验证包在 .cache/remote-tools-1216/mac/MaiChat-macos-arm64/MaiChat.app，保留供确认后覆盖测试。主程序 SHA-256 为 fbf9fe07b43cf22807bdf458260eeb4a62f2e287d0c4edf0b21ef0d84729603a，严格深度签名和 Cocoa --smoke 通过。日常 /Applications/MaiChat.app 仍为进程 77218。未覆盖安装、发布或改服务。

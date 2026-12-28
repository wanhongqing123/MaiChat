# Windows 工作站会话与 Codex 连接器编辑器

2026-12-28，Windows x64，MSVC Release、Qt 6.12.0。基线 `c593fd803`，工作站入口 `ade33dfcb`，命令和连接器 `bb5594c1e`。采用项目固定的 Qt Windows 补丁，CodexAgent `c55f9e0c9`。

## 复现和判断

1. 从最近消息点击已有工作站会话。原先和通讯录设备入口一样，先隐藏普通会话列表再请求目录，`studioSessionsUseOrdinaryComposer` 在列表可见性断言失败。现在按设备和会话键直接选中有本地记录的有效会话，保留普通列表、选中行和右侧历史。切回好友核对草稿、未读和选中项。另用两台设备相同会话 ID 检查隔离。
2. 从通讯录打开设备。之前使用单独的系统返回箭头和刷新按钮。现在共用会话栏标题和分隔线，只留线框刷新图标，原有消息导航仍可用。
3. 打开工作站编辑器。原先将命令图标替换为加号，图标断言失败。现在沿用普通 IM 的终端按钮，菜单保留原图和文件选择。MaiStudio v1 的 input.text 会交给模型，receipt 只说明接收。菜单仅在本地展示 /status 和 /help，禁用缺少远端协议支持的动作。换会话使旧菜单失效。普通 IM 仍按原逻辑处理命令。
4. 在本机和远端连接器模拟任务开始。原先左侧出现停止按钮，右侧仍是发送，两个用例都未等到右侧停止动作。现在复用右下角按钮，中断目标仍为当前任务，草稿独立，回车可追加输入。回答明确提问时允许提交回答。任务结束恢复箭头，按下与松开之间收到完成事件也不会误送草稿。非连接器维持原交互。

## 验证

- Windows 原生隔离桌面分别设置 QT_SCALE_FACTOR 为 1 和 1.5。两轮各通过主窗布局 23 项、远端会话 10 项、对话视图 48 项，不含初始化和清理。仅限隔离剪贴板的 pastedImageStaysInItsDraft 在 offscreen 单独通过。已检查两种比例下的列表、目录、菜单、两端停止按钮和草稿截图。
- 定向回归包括 studioSessionsUseOrdinaryComposer、studioMaiIMUsesInstalledRouteAndAck、stopWaitsForPrompt、remoteConnectorUsesOneCornerAction、runningInputEcho 和 connectorEchoesBeforeReceipt。工作站用例设置 MAICHAT_TEST_STUDIO_AAC 指向 7s.m4a。合并 8b8895bab 后桌面树仍为 `412d77a776a96f8040e940e7ccd57bb76edaa2d8`，复跑入口和按钮相关用例通过。
- 本地验证包 `MaiChat-win64-v7.1.16-20261228-bb5594c1e.zip`，499412133 字节，SHA256 `93b3309646dc809e270247715cff992db059df949e5fce8831a3afe07e0b5dbf`。这是本轮测试构建，沿用仓库版本号，未替换公开资产。
- Qt 部署检查覆盖 38 个二进制、504 个 PE 导入项，连接器 46 个文件校验通过。打包目录与 ZIP 解压目录 134 个文件逐一比对一致，maichat.exe 的 SHA256 为 `764203b9a72a6ea908c8ee96ee3448cbb9c825009c229e16883d4cdb2e8d19ce`。仅保留系统 PATH，运行 --smoke 的进程 28892、45292 均从各自包内加载 maichat_webrtc.dll，退出码均为 0，未出现缺库弹窗。

窗口用例使用单独的 Windows 桌面、临时用户目录、合成会话和模拟回执。实际便携包仅做启动和运行库检查。没有连接真实好友、替换已安装应用、执行真实远端命令或发布。

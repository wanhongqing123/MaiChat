# MaiChat + Codex 工具事件协议续验（2026-12-02）

## 验证操作与预期

继续验证 Codex 工具开始、输出增量、完成事件，经 Multi-AI Code 当前发送端编码后，
能够由 MaiChat 当前共用 C++ 接收器归并成一张工具卡片。成功与失败退出码、原始参数和
输出、session/thread/turn/item/reply/task 标识必须保留；重复、分片、历史恢复和账号切换
不得串会话、重复新增聊天行或触发 Agent 执行。完成快照是最终输出的依据。

本轮时间为 2026-12-02 01:31–01:35（Asia/Shanghai），平台为 macOS 27.2 arm64。

## 源码与运行产物

| 项目 | 实际验证对象 |
| --- | --- |
| MaiChat | `/Users/hongqingwan/OpenSource/MaiChat`，HEAD `36ea750b9576361a84ae41cf6906a8e4a86a5b08` 加现有未提交协议/卡片工作树 |
| Multi-AI Code | `/Users/hongqingwan/OpenSource/multi-ai-code`，HEAD `efbd707a45e1f2a371f27c03f4bca19c25199388` 加现有未提交发送/投递工作树 |
| Codex 子模块 | `0d9fd1cd1684d28f470769552113c23a4bb377f8`，工作区干净 |
| Codex 执行文件 | Multi-AI Code `.cache/tool-ipc-20261201/target/debug/codex`，`codex-cli 0.172.0+multi-ai.3d86e43b07` |
| Codex SHA-256 | `0ec78a1dbd43f730c3307bc81e8b8bc77544781d1d296883da15fde76a43569e` |
| MaiChat 执行文件 | `.cache/remote-tool-cards-20261202/build/bin/MaiChat.app/Contents/MacOS/MaiChat`，预览版 5.0.2 / Qt 6.12.0 |
| MaiChat SHA-256 | `c8123d98a47c2b6552fd713583eb906f57ad3c9bb693e9423676a011faf548fa` |

HEAD 不是完整待验证改动；本轮开始时记录既有改动文件 SHA-256，结束时核对它们没有
变化，见下方 `baseline.json` 与 `workspace-verification.json`。本轮未修改产品源码、
提交、推送或替换安装版。验证期间出现的根目录 AGENTS/CLAUDE 清理约定更新来自其他任务，
保留原样。构建复用已有 `remote-tool-cards-20261202/build`，增量构建退出 0；链接仍有
既有重复库及 macOS 最低版本不匹配警告，不作为零警告构建报告。

## 新执行结果

| 验证 | 结果 |
| --- | --- |
| 宿主 TS 转发、投递、Tencent SDK 适配、preload、IPC 解析 | 6 个文件，89 条通过 |
| TypeScript 类型检查 | node 与 web 均退出 0 |
| 共用 `MaiRemoteToolEvents` | 10 cases 通过，覆盖九类工具、分片、限制、去重、截断和恢复 |
| 共用历史快照 | 16 groups，0 failures |
| ChatState / SQLite / SDK 接收 / 应用归并 / 工具详情 | 分别 20 / 40 / 48 / 53 / 39 passed，合计 200 passed |
| 主窗口工具卡片原位更新 | `remoteImToolCardUpdatesInPlaceAndRetainsDisclosure` 通过，包括展开状态、文本选择、失败退出码及会话切换 |
| 主窗口扩展全量集合 | 191 passed / 2 failed / 7 skipped，详见下一节 |
| 当前 MaiChat 预览产物 `--smoke` | 独立 HOME/CFFIXED_USER_HOME 与 offscreen QPA，退出 0，2.353 秒 |
| 新运行真实 Codex 成功 Shell | 4 个工具事件，退出码 0，完整输出回到后续模型请求，内核自然退出且 PID 已回收 |
| 新运行真实 Codex 失败 Shell | 4 个工具事件，退出码 7，完成快照状态为 failed，完整输出回到后续模型请求，内核自然退出且 PID 已回收 |

真实内核通过安装版 Electron 的 Node 模式和 node-pty 获得 PTY。模型决策由仅绑定
`127.0.0.1` 的 Responses SSE fixture 提供，不读取真实模型账号、不发远端模型请求。
宿主 bridge 与 wire encoder 从当前产品 TS 源码重新 bundle 到本轮证据目录，避免使用
旧 acceptance 中已经过期的 encoder bundle。

真实内核事件再输入当前 TS `encodeRemoteImToolFrames` 和实际 C++ 接收器：

- 成功、失败各一次：phase、退出码、原始 item、完整输出与全部路由标识一致。
- 两条真实事件流分别重发开始事件：最终 item 保持一致。
- 135000 UTF-8 字节中文/Emoji 输出拆为 29 帧后逆序交付：完整还原。
- 截断完成快照：卡片明确保持 incomplete 状态。

上述六项跨语言用例全部通过。SDK 接收、分页补齐、账号/连接代际隔离、SQLite 持久化
和工具卡片交互另外由当前 C++/Qt 测试覆盖；本轮跨语言进程之间未经过真实腾讯云服务。

## 全量主窗口测试的两项失败

两项失败均断言 `tray && tray->isVisible()`：

- `doNotDisturbReadsLatestPreferenceAndRetainsIncomingMessages`
- `doNotDisturbSwitchPersistsAndClearsNotificationDeliveryState`

本轮 QPA 为 offscreen，日志明确报告 system tray unavailable。失败涉及系统托盘通知，
仍需原生桌面环境验收；不将主窗口全量集合记为通过。相关工具卡片用例在同一轮已通过。
七项 skip 包括 Windows 标题栏专用项、未提供 live avatar URL、未开启原生录屏取证项。

## 回执、保留用途与边界

本轮原始证据目录：
`/Users/hongqingwan/OpenSource/MaiChat/.cache/remote-tool-cards-20261202/resume-013137/`。

- `real-kernel-runs.json` 与 `success/acceptance.json`、`failure/acceptance.json`：真实内核事件与退出回执。
- `verify-live-wire.cjs`、`live-wire-results.json` 与 `*-wire.json`：当前 TS 到 C++ 的可复现输入和归并结果。
- `cpp-tests.json`、各测试日志、`host-tests.json`：本轮测试结果；宿主结果按本轮工具 stdout/退出码记录。
- `product-smoke.json`、`product-smoke.log`：当前预览产物身份与启动结果。
- `baseline.json`、`workspace-verification.json`：待验证工作树身份与既有改动保护。

这些回执和原始协议事件保留用于下一轮真实 IM 联调；自建测试 HOME、模型 fixture 的
Codex HOME/SQLite 与工作目录验收后清理，不复制构建树、内核、安装包或用户资料。

当前结论是本地实内核、发送编码和接收归并链路通过。腾讯云真实双账号投递、实际安装版
更新、iOS/Android/Windows 实机未在本轮执行。已询问测试收发账号与真实消息发送授权；
在用户明确之前不发送真实 IM 消息、不替换正在运行的客户端。

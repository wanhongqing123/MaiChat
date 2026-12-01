# 远端 IM 工具卡片接入与 Mac 验证

## 范围及基线

用户要求 MaiChat 接收类似 Codex 的折叠工具调用内容。平台问题未收到选择后，已
说明先按 Mac Desktop 推进，共用 C++ 协议留给移动端复用。真实 SDK 双账号测试
用户名仍待指定，不复用/踢下线当前登录中的真实账号。

- MaiChat 基线：`36ea750b9576361a84ae41cf6906a8e4a86a5b08`。
- Multi-AI Code 基线：`efbd707a45e1f2a371f27c03f4bca19c25199388`。
- Codex 发送基础：`0d9fd1cd1684d28f470769552113c23a4bb377f8`，本轮未再改子模块。
- 平台：macOS 27.2 arm64 / Apple clang 21 / vendored Qt 6.12.0。

复现目标：收到 start 显示一条折叠摘要，点箭头展开命令/参数，输出在同一卡片
追加；completed 保留成功/失败及退出码；跨会话/账号不串卡，重连/重启仍可恢复。
原聊天、审批和本地/远程 Agent 工具视图需继续工作。

## 完成的链路

Codex 工具 IPC → 独立宿主订阅 → 精确授权路由 → renderer 工具队列 → SDK 持久
custom 分片 → Native SDK 实时/漫游 → 共用 C++ 重组归并 → 本地 upsert →
ChatState → MainWindow 原位工具卡。

复用 AgentToolGroupWidget，并把原 RemoteAgentPanel 的详情行抽成共用
AgentToolDetailRow，避免维护两套参数/输出布局。新卡默认折叠，一次展开即可看
内容，保留选择及展开状态，空错误区段不占位。

[完整协议和预算](../design/remote-im-tool-cards.md)。

## 关键验证与修正

1. 新帧先按 5 KiB 原始字节/8 KiB custom data 分片。TS 与真实 C++ CLI 互操作：
   实际新 Codex Shell 成功/退出7事件还原一致；77,000字节中文/emoji被分成17片，
   倒序到达后原文一致。后续补齐 canonical Base64/非零 padding bits、非空白/256字节
   身份、孤立 surrogate 与64层 JSON 预算；预算内深层参数实际 native CLI 可接收。
2. Review发现单页20条无法恢复21–52片大终态，已改为缺片时有界续页；真实 fake SDK
   请求回归覆盖约220 KiB/三页终态、原始anchor、普通单页、重复anchor、页/字节预算、
   同账号重连和换账号旧回调。
3. Review发现先LIMIT4096再物化大卡绕过32 MiB核心预算；查询现在先按SQLite实际
   UTF-8字节累计，再构造QString。小预算/中文emoji/零负预算/完整历史不删均回归。
4. Review发现恢复错误槽可以析构或重连App；增加 QPointer/原代际/ready/scope复核，
   私有SQLite触发器覆盖disconnect/delete/同账号重连/入站恢复析构，不碰用户库。
5. 第一次截图在Qt排队布局/重绘前抓取，出现空白和旧几何；取证等待正常LayoutRequest
   和重绘后，原控件48px折叠、展开大小正确。增加可见性和高度断言，不把只找到对象
   当画面成功。原生产布局没有靠重建消息页掩盖刷新。
6. 录屏首轮区域越过屏幕边界，作失败取证保留；正式录屏把自有测试窗放到主屏并验证
   非负区域，10.008s / 2200x1584。已逐段查看开始、展开输出、失败与折叠，会话切换
   和选择保持均有断言；最终录像/四张截图在本任务acceptance目录，不上传用户画面。

## 构建和测试

复用既有 Qt SDK；当前主仓没有可直接复用的 Desktop 主源码构建缓存（现有临时
发布缓存均指向别的冻结源码副本），所以使用自有
`.cache/remote-tool-cards-20261202/build` 作为本轮及后续增量目录。
Release / MAICHAT_LOCAL_PREVIEW=ON，只隔离应用身份，不改变工具渲染实现。

首次全新配置的FFmpeg导出include目录尚未生成；创建本次自有输出目录后正常生成，
之后真正构建所有headers/archives，未伪造依赖完成标记。另有继承的Qt5 LDFLAGS及
可选curl库查找路径缺失，独立构建重置为当前依赖的实际目录，未改系统环境或新增库。

中途修正了公共头泄漏和新增Qt测试definition遗漏；这些是本轮实现过程的构建失败，
未把旧产物当新通过。最终所有指定目标编译退出0。保留弃用、FFmpeg/系统可选库
最低系统版本不一致警告，不宣称零警告或旧系统兼容发布包。

已实际通过：

- Multi-AI Code：类型检查、生产host build，IM 50文件/520通过/2跳过。
- MaiChat：chat_state、SDK、local database、application 四模块完整CTest。
- Shared Core：10组；IM History Snapshot：16组，包含旧schema兼容及工具排除。
- 原 RemoteToolDetailTest：39通过，抽取共用控件后原分页/传输替换/缓存行为保留。
- 新 MainWindow case：实际Cocoa窗口、点击、增量、失败退出码7、同widget更新、
  选择保持、会话返回、收起与宽度/高度；并查看正常帧与正式录屏。
- 新 MaiChat Preview 正常程序 `--smoke`：退出0，没有替换 `/Applications/MaiChat.app`。

实际测试产物与记录在 `.cache/remote-tool-cards-20261202/acceptance/`；构建目录保留
用于增量复验。正式录屏和截图是本任务合成数据，不是网络双账号成功证明。

## 未验证边界

真实腾讯云两测试账号的收发仍待用户名/本地授权配置；已明确不能另开当前真实身份
SDK连接造成踢下线。iOS/Android界面、设备安装、Windows/旧macOS运行、模型/付费
任务与发布均未做。当前用户正在运行的MaiChat和Multi-AI Code未替换。

# 共用 IM 消息行源码检查点

2026-12-08，macOS arm64 / Qt6.12.0。用户要求创作中心与 IM 共用消息界面，样式以 IM 为准，去掉逐条“引用”等冗余标签，并对齐消息菜单。本检查点从普通 IM 实际代码抽取整条消息行；Creator/Remote 由 Windows 端唯一适配，本提交不改其六个源文件，不称两入口迁移已全部完成。

## 复现和预期

同一段文本、附件、工具输出和时间在两个入口应由同一类组装；修改一处后不需要维护第二份气泡/菜单/宽度代码。原文复制必须保留 Markdown 源语法。流式文本、工具输出或迟到配文更新应保留消息/附件/时间控件的身份。菜单回复等业务动作交还原控制器，渲染器不发送另一条 IM、不落库、不调用模型或执行工具。

## 实际迁移

`ui/ConversationMessageView.{h,cpp}` 从 MainWindow 移入原有 IM 行壳、收发方向样式、Markdown 正文、图片/视频/语音/文件、配文、时间、引用块、审批按钮、工具卡及宽度规则。MainWindow 的 createMessageBubble 现在只准备 Presentation 与 Actions；原 QWidget objectName、时间属性、divider 和 compact/full-width 几何约定保留。此前 viewport Resize 在首绘前同步校准宽度的 b356修复保留，宽度计算也只剩共用实现。

`ui/ConversationMessageActions.{h,cpp}` 共用 IM 的动作顺序、图标和 ActionPopup。正文与媒体使用同一入口，不再新增附件 QMenu；MainWindow 其他相同动作图标也委托该实现。图片复制的原图解码、文件复制的可用性检查移到后台，剪贴板发布回到存活消息行；失败反馈归所属顶层窗口，避免刷新临时行时成为其子栈对话框。媒体解码继续使用已有 MessageImageLoader，没有增加第三方库或第二个解析器。

该类不生成 Creator 的逐条“↩ 引用”footer，回复由菜单回调提供；实际旧 footer 仍须在 Creator 源适配迁移时删除。点击消息自身的引用快照仍可定位原消息，这与移除冗余动作标签不同。

## 给源适配器的接口

- 789初版仍将实现放在 `remote_im_desktop_ui`；后续独立分层已改为链接 `maichat_conversation_presentation`，包含 `ui/ConversationMessageView.h`。见 `2026-12-08-conversation-presentation-layers.md`，不可为复用消息行而让 agent 反链整个 remoteUI。
- Presentation.message 直接使用既有 RemoteIMMessage 展示 DTO；message.id 是稳定 fragment/part ID，logicalMessageId 是动作针对的原消息 ID。多 part 源按原顺序投影，不伪造 SDK 消息或新持久化记录。
- timestamp 由源准备，空值省略时间；toolCard 是源 worker 已解码的现有工具卡对象；approval 是权威审批状态；toolExpanded 是 UI 偏好；availableWidth 使用当前实际行宽。
- Actions 只传 reply/forward/preview/save/openQuote/approve 和展开偏好回调。宿主须在保留页面的回调中核验当前 session/account 代际；控件存活本身不等于源仍有效。
- 同一 fragment 使用 updateText、updateToolCard、setAvailableWidth 原位更新。工具卡保留展开和控件身份；图片/文件的迟到配文插入原气泡，保留附件和时间。页面销毁由原容器负责，不重建控制器或 Core。

该接口替代先前仅在 cache 中的草案；它已有实际 IM 消费者，不是要求 Creator 回调 MainWindow 的工厂，也没有 Creator 样式开关。Qt 的通用行接口不改变移动端原生控制器职责。

## 已跑检查和明确边界

复用正常 Release、fake OFF、preview OFF 构建目录。`maichat`、MainWindow、Creator retry、Agent panel 和新增消息行测试目标编译成功；GUI 目标只编译，未执行。

`conversation_message_view_test` 使用未 show 控件和 offscreen 平台，最终18/0、零 skip：正文和内联时间、更新后原文复制、六种收发附件内置时间与宽度、引用快照、工具卡更新/展开、五审批态、菜单顺序与 owner 销毁、后台图片/文件复制、迟到配文保留控件。初版测试在异步复制返回前直接解引用 Qt offscreen 清空后的 null mimeData 而中止；修正观测条件为非空且具有对应数据，保留实际图片尺寸和文件 URL 断言。原失败日志保留，未将其报成产品 App 崩溃。中间17/0后补配文契约得到最终18/0。

同时消费正式695f0cf80 Core timing/Codec源，在 Mac 重构建八套 Core、Codec及选择器。八套从首轮使用 canonical TMPDIR 均退出0；Codec、retry-backoff、TLS-retry、retry-domain、stream-recovery 也退出0。它们都是自有 loopback/CLI，没有重发真实供应商请求。此前 b22 的初次6/2和同物理目录 canonical重查记录仍原样保留，不与本轮混写。

证据在 `.cache/shared-message-view-20261208/`：抽取前 MainWindow 源、构建日志、contracts-first/second/final 和 core695-cli/results.json。没有打开窗口、屏幕抓取或真实 App启动。原生布局、滚动锚点和菜单操作仍须在用户允许占用桌面后验收，不能用本次逻辑测试替代。文本排版仍使用既有 QWidget/Markdown 路径，本提交不宣称消除全部 UI 排版成本。

冻结私有 hotfix 仍是 a9857208 exact，未加入本次共享行、Skill roots或200ms timing新源，未重新发布或覆盖公开5.0.6。当前用户 App 未替换/重启。Qt Markdown 的 D:/文件引用策略和畸形反引号容错尚未在本提交修改。

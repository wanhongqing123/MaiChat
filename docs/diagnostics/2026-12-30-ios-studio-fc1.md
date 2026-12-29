# 工作站 FC1 单文件卡片及 iOS 收件

2026-12-30 01:36 起，上海时间。起点为本地 main 678891871，包含远端 main 957351781。范围为共享 Conversation、SessionIM 与 iOS，其他端和服务由对应协作者负责。

## 复现与预期

使用授权测试账号，从工作站会话分别接收手机发起的实时工具和桌面发起的历史工具。同一轮返回多个文件，然后追加消息。每个文件独立成行，默认折叠，点整行展开，再点收起，其他行和新增消息不影响选择。观察文件名、类型、增删数、改名前后路径、增删及上下文的颜色、等宽行号和长行横向滚动。新增和删除使用原文。失败、取消、拒绝不显示为成功。缺失详情重新展开可重试，授权变化时丢弃在途结果，历史重放不改变条目标识。普通 IM 的 HTML 附件预览保持完整性校验，不展示专属 Diff 界面。

## 定位与实现

- 原生最小用例在加入 file 后解码失败。原有 Wire 规范化时丢弃了 file，往返比对失败。共享提交 a9ddfb7d3 加入只读摘要、相对路径与计数校验，保留无 file 的旧工具。沿用两个 C 接口，按已发布卡片的类型区分命令和文件详情。参数中不传待访问的文件路径。
- 旧 iOS 收件排除了带 kind 的桌面历史，查询也只查找手机原始输入。实时消息已有 stamp 时直接跳过，晚到的历史详情无法补上。8c2615101 让两个来源经过同一原生合并器，保留已展示的 UUID，在当前授权下接受匹配的归档详情。读取前后校验登录、设备、授权、会话、轮次与条目，授权撤回丢弃结果。历史只缓存验证后的投影，避免视图刷新时反复解析大段正文。
- 文件卡片不进入连续工具分组，沿用逐消息展开状态。文件详情每 120 行分页。新增和删除保留原文，修改和改名只在 unified diff 区块解释行前缀。录屏中通用成功色显示为灰色，已给新增行与计数设置单独的深浅绿色。HTML 只保留旧文件名摘要的校验，不按文件名选择 UI。

## 验证环境

- macOS 本地 clang++ C++17 编译并运行 MaiConversationWireTests 和 MaiStudioConversationTest。TypeScript 严格检查 MaiConversationWire.d.ts。运行 iOS scripts/test-studio-inbox.sh，包含错误授权、缺失详情重试、桌面历史、手机实时、晚到详情去重、读取时撤回、命令兼容和授权轮换。远端 main 957351781 使用旧版收件合并循环，另在独立索引适配该处上下文并重跑收件测试。
- 使用现有 VoiceSim.xcworkspace 和 ios-sim-voice-dd，iPhone 14 Pro Max 模拟器 iOS 26.5。构建和已安装的 Debug MaiChat.debug.dylib SHA256 均为 a37852c11a13bd896ff64bbd298d986fcf69657198d2b3fcd330bc4241c791d3，运行时核对进程 27363。使用本地合成消息和授权，导航经过好友、工作站和会话列表。两次测试进程并发抢占同一模拟器的结果作废，以串行测试为准。
- MaiChatCoreTests 的 FC1 行号、原文与分组，旧 HTML 摘要和命令投影 3 项通过。最终 MaiChatUITests 串行运行 testInvalidIMHTMLDiffDoesNotGenerateThumbnail、testStudioComposerFromContactsOwnsBottomEdge 和 testStudioFileChanges，3 项通过。核看录屏和截图，确认两张卡片在新消息到达后保持展开、长行可横滚到末尾、改名展示前后路径、删除显示旧正文和截断提示、拒绝与失败不显示成功计数。无效 HTML 不生成预览缩略图，点击仍显示通用文件校验失败说明。
- 模拟器验证的是本地 main 的实际构建。远端基线适配补丁单独验证应用和收件测试，未重建该基线的完整 App。原始工作区服务端仍拒绝 desktop 详情，跨端真实账号及服务端联调需相应实现。未触及真机、现装、部署、发布、Android 和 Qt。

## 按动作分类补验

2026-12-30 01:56，基于 eae223701。让同一工作站发送已有 Existing.swift，修改 Login.swift 后再发送同名文件，并发送旧 HTML 报告。检查只有实际 fileChange 显示变更卡片，普通文件可独立打开且不触发详情请求。实时和历史两种顺序下，同一附件应去重，不同动作保持各自的消息标识。

原始收件测试在 Existing.swift 失败。独立分享的历史匹配仅允许 image，导致没有父输入时普通 file 无法恢复。现复用独立附件匹配逻辑，按已验证的 attachment 和条目标识去重。带附件元数据的行不能作为工具摘要。客户端仅根据授权工作站发布的工具步骤识别变更，AI 动作真实性由生产端负责。

共享 SessionIM 测试和两版 iOS 收件脚本通过，覆盖现有源码文件、同名文件、旧 HTML、实时与历史到达顺序、重放和查询隔离。01:59 串行通过 testStudioFileSharesStaySeparateFromChanges、testStudioFileChanges 和 testInvalidIMHTMLDiffDoesNotGenerateThumbnail。核看截图和录屏，只有 Login.swift 修改记录是变更卡片，三个发送记录都可分别打开，关闭后原卡片仍展开。同一模拟器运行进程 30109，安装与构建的 Debug 动态库 SHA256 均为 c4004ac8c9889d0a347eda6a4f3d3dd31aadcee6e35a1d31285104ba9bb1aa5c。使用模拟工作站，未触发真实模型或服务。能否从服务器恢复独立文件取决于服务端是否归档该附件。

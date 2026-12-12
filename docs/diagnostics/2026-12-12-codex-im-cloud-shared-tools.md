# CodexAgent 接入已批准的 14 个 IM / 云盘工具

日期：2026-12-12；本端：macOS arm64。用户本轮明确批准 IM 查询 6 个、IM 发送 3 个、
云盘 5 个，其他候选未开放。主仓库基点 `979fd6bb4d3ef0a4139a25e15c29cb0a96873624`；
模块基点 `2e90c3a7af9e4a0f7381d48ca8139559bba34028`，本次正式模块提交
`ef8e9266a6f3aa1a9aec98bea436a08d31b85531`。主仓库由包含本文的提交固定该 gitlink。

## 验收操作与预期

在自有 IM 账号替身、本地 SQLite 和 loopback 模型供应商中，模型发起每个真实工具名，
宿主执行原有工具实现，将结果送回 Codex 原始等待句柄，模型再次请求并生成回答。
写入动作须先停在审批；拒绝、停止、账号失效或换号不应执行。关闭再打开会话应重新
取得仍存活的审批，不以历史重建权限；已进入 I/O 的调用应观察到停止信号。

本轮未读取真实用户聊天，未向真实联系人发消息或往真实云盘上传，也未操作用户窗口。

## 已接入范围

| 类别 | 现有工具名 |
| --- | --- |
| IM 查询 6 | `maichat_get_current_account`、`maichat_list_contacts`、`maichat_list_conversations`、`maichat_get_unread_summary`、`maichat_get_messages`、`maichat_search_messages` |
| IM 发送 3 | `maichat_send_text`、`maichat_send_media`、`maichat_reply_message` |
| 云盘 5 | `maichat_cloud_drive_list_media`、`maichat_cloud_drive_search_media`、`maichat_cloud_drive_list_folders`、`maichat_cloud_drive_download_media`、`maichat_cloud_drive_upload_media` |

云盘沿用已有图片/视频范围，不新增任意文件上传。`send_media` 仍按原合同支持图片、
视频、音频/普通文件卡片。发送的 queued 和上传的 accepted 都不是送达/上传完成；
上传工具在本后端的说明只指向已开放的素材列表，未暗中增加上传任务管理工具。
群聊、群发、账号修改、设备操作、联网检索、付费生成、本地媒体处理等未新增到 Codex。
Codex 自身已有的原生工具保持原有配置。

## 代码与所有权

```text
自研 Agent 的工具适配 ─┐
                     ├→ 同账号 MaiSharedToolService → 原 IM / 云盘工具 → 原普通客户端
Codex 原始动态工具回调 ─┘
```

- 新增 `MaiChat/MaiChatTools/MaiSharedToolService.{h,cpp}`，使用标准 C++。
  注册表在构造后不可变；自研 Agent 使用代理访问同一工具实例，Codex 目录只导出
  明确批准的 14 个名字。没有创建 MaiAgent 实例、伪造其 Session 或启动第二次推理。
- `MainWindow` 只装配一次当前账号的 IM/云盘工具与上传状态；普通自研 registrar
  重建继续借用它。平台 QObject 由共享服务单独持有，无 QObject 父对象提前析构的问题；
  最后一个工作调用释放后才结束平台上下文。退出/换号先撤销服务和调用取消标志。
- 桌面后端在宿主线程检查真实账号 owner；调用前及结果发布前均验证。模型参数不能
  提供账号、审批权威或会话执行宿主。工作区来自宿主配置，路径继续使用原工具守卫。
- Codex 的 `host_tools` 是显式配置，直接使用原 Core dynamic-tool registry。
  新的 `DynamicToolReply` 保留原始 oneshot 和原调用 CancellationToken，按真实活动
  turn/call 一次 claim。取消走原事件信号，没有新增等待审批的轮询线程。
- 原生适配器生成一次性 `host-tool-*` 身份，保护写入的实时审批；批准后才发布执行
  请求，并给出宿主专用 `approval_granted` 标记。C++ 再按工具原审批声明核对标记，
  缺失时拒绝。历史、模型 call ID、显示缓存或模型参数不能恢复这份权限。
- 结果只消费原始等待句柄一次。停止、关闭或原调用取消会撤回待决审批与执行绑定；
  取消不被解释为已经撤销此前 SDK 入队的副作用。
- 原始工具行先于其审批发布，控制附着到同一行。没有修改共享 Row / Markdown 渲染器。
  自有 offscreen 控制验证了按钮确在该行上、命中测试可见，并实际点击完成审批。

没有新增第三方依赖，没有产品 app-server / 进程间 RPC / MCP 工具桥；
没有修改 `MaiAgent/` 的产品实现、App/DB 的 IM 查询实现或普通云盘客户端。

## 预算与失败语义

- 原生配置最多 64 个工具，产品实际 14 个；每会话最多 64 个实时宿主等待。
- 桌面最多 8 个执行工作、64 个待提交绑定。原有消息队列与权限生命周期不因切视图重建。
- 普通命令仍限 64 KiB；宿主结果信封单独限 512 KiB。原结果超过 32 KiB 时使用明确的
  `output_truncated` 包装和有界前缀，不伪称完整内容，不建议为取输出而重复写入。
- 仅重试 busy 的结果提交，复用同一信封；不重试工具执行。账号失效或调用撤销后
  丢弃晚到结果，不能迁移给另一调用或另一个账号。

## 实际验证

复用 `.cache/mac-local-history-20261209/build`；正常 App 及相关 target 最终构建 0。
所有模型请求均发给自建 loopback fixture，供应商 Key、IM 客户端和聊天内容都是合成数据。

| 检查 | 本端结果与边界 |
| --- | --- |
| 新工具完整链路 | **24/0/0，16,256 ms**：14 个工具逐项模型调用/回传/续写，目录排除项、同实例状态、拒绝、停止前审批、重开、账号撤销、owner 改变、执行中 I/O 停止、大输出截断；含共用界面真实按钮命中与点击 |
| 原 Codex 原生库/真实 helper 回归 | **17/0/0，8,539 ms**；正常 bundle 内的实际库与 helper，保留历史、凭据刷新、原生审批/问答、模型和重开控制 |
| MainWindow 生命周期定点 | **5/0/0，1,166 ms**；型号菜单、同账号 registrar 重建保页、不同账号丢弃旧来源 |
| 原 IM 工具完整回归 | **33/0/0，12,112 ms**；使用原 App/Fake SDK/本地数据库 |
| 原云盘工具合同 | 退出 0；原 5 个工具的参数/路径/审批合同保留 |
| 原云盘本地 TLS 生命周期 | 退出 0，`Desktop cloud Agent local TLS lifecycle PASS`；正常上传完成、下载、文件夹/媒体查询及原有控制；不是只验证 queued/accepted |
| 公共 SourceView | **15/0/0**，offscreen；不冒称用户原生 GUI |
| Rust Core 新取消句柄 | **3/0**，其他 3,204 项仅编译而未运行 |
| 原 Rust SDK 完整组 | 最终 **22/0**，原断言/超时不变；中间一次 native_question 有两项 20 秒超时，随后同并发组 5/0、完整组 22/0，未归因，也未宣称已消除其间歇性 |
| 标准 C++ 接口 | 原独立 executable 5 个控制通过，只链接系统库；共享工具服务 iOS arm64 simulator syntax-check 0，无 Qt include 路径 |
| 来源清单 | 模块 6,386 个记录逐项大小/SHA256 精等 |

原生 dylib 与 helper 的 strict 签名检查均为 0，三个 Mach-O 的 minOS 均为 14.4。
正常 build 目录里的完整 App 还不是可发行包：资源封装检查未通过，尝试补根签名时
发现既有 TRTC framework 未签名，原始回执保留。本轮没有把它记作 App 签名/打包
验收通过，也未对已发包重签；后续发行仍须走既有 staging 签名与资源闭包流程。

新链路的云盘接收器复用原工具解析/路径合同并记录调用，未使用真实云端；
实际云盘字节传输另由上述原本地 TLS 全流程验证。没有把前者当真实线上云盘验收。
截图 `host-tools-review-approval.png` 已查看；原先独立审批面板截图与修后同一工具行
截图均保留，未用仅能程序触发的隐藏按钮充当可交互验收。

## 首轮失败与校准

- 中间库缺少宿主授权标记时，新的 C++ 检查拒绝写入，记录为 17/5 的中间状态，
  不是最终候选结果。上传首轮使用普通 `.txt`，原工具正确拒绝；换用自建有效 PNG
  作为正向素材，保留原媒体约束。
- 原 IM fixture 固定“未打开仅预览 1、打开 40、库共 65”时，被既有可选 150 条
  预热抢先填入 65，完整组为 32/1。仅给该自有 fixture 设置一个原 query worker，
  关闭可选预热，原 **1/40/65 与跨页数据库搜索断言逐字保留**，后完整 33/0。
  没有修改预热产品逻辑或减小正常默认并发。
- 手工云盘 TLS 命令最初传相对素材路径，导致在工作区下重复拼路径，先得到 NotFound。
  排查中曾错误地试改为异步可用性门禁预期；核源码确认上传前已有同步 gate 后，
  两个云盘 fixture 文件已逐字节恢复原 HEAD。使用绝对 binary/media 路径，原 fixture
  完整通过。初始失败和中间诊断日志保留，没有提交这次试改。
- 调整原生事件顺序时的 Rust moved-value 编译错误、测试对象 cast 编译错误等
  首轮日志均保留；最终正常构建与原期限回归通过，没有倒填早期日志。

## 证据与交付限制

原始记录在 `.cache/codex-agent-module-20261212/`，主要为：
`host-tools-commit-build.log`、`host-tools-review-24-controls.log`、
`host-tools-review-native-17.log`、`host-tools-review-mainwindow.log`、
`host-tools-im-after-fixture.log`、`host-tools-cloud-contract.log`、
`host-tools-original-cloud-tls-final.log`、`host-tools-core-reply-tests.log`、
`host-tools-sdk-complete-retry.log`、`host-tools-portable-tests.log`、
`host-tools-ios-interface.json`、`host-tools-module-push.log`；另保留全部首轮失败和截图。
产物 SHA/签名/minOS 与输入文件清单写入同目录的 `host-tools-final-receipt.json`。
验后仅清本轮自建中间 dylib 193,027,344 B，先留 SHA 库存；编译原件、最终 bundle
及截图/日志保留，不清其他任务缓存或正式包。

本轮交付为源码与自建环境验证，未安装、停止或替换用户当前 App；没有改版本、tag、
发布资产或 5.0.9 发行包。Windows / Android 待对应端独立消费，iOS 这里只做了
共享 C++ 编译检查，未完成移动端 Codex 链接、实机或用户账号验收。

## 并发 main 集成复核

功能提交 `f49f3a0bfed37929447895f3bd600959d92dd0cc` 首次推送遇 fetch-first 拒绝，
没有强推。核对远端 `2ac90f65d` 的 Windows 打包/smoke 隔离、SourceView 缓存恢复
修复及文档后，三方合并为 `d93a23d50c98f0fefd259b268739fa00050d3288`，无冲突，
模块仍为 `ef8e9266a6f3aa1a9aec98bea436a08d31b85531`。

合并树重新正常 build 0，并实际重跑：工具链 **24/0/0，16,971 ms**；原生库/真实
helper **17/0/0，10,390 ms**；含远端新缓存控制的 SourceView **16/0/0，294 ms**；
MainWindow 定点 **5/0/0，1,120 ms**。未借功能提交的结果代报合并树通过。
记录为 `host-tools-integrated-{build,24-controls,native-17,source-view,mainwindow}.log`；
合并产物/源码身份另存 `host-tools-integrated-receipt.json`。本节所在后续提交仅补文档。

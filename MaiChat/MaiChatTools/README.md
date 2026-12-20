# MaiChat 账号工具接入

MaiAgent 和 CodexAgent 共用账号工具的函数名、说明、输入参数和业务实现。桌面通过 Codex 原生动态函数接入，移动端通过 MaiAgent 工具注册表接入。两端都由当前登录账号提供服务。Shell、补丁等引擎原生工具继续由各引擎负责。

## 新增共享函数

1. 先确定业务接口、输入 JSON 对象和返回结果。普通界面与 Agent 工具复用同一个业务接口。IM 函数的公共定义在 `MaiImToolDefinitions.h`，账号资料和云盘工具分别在 `MaiAccountTools.cpp`、`MaiCloudDriveTools.cpp`。尽量复用已有实现，不在不同平台复制参数声明。
2. 用稳定的函数名、用途说明和对象类型的 JSON Schema 描述函数。必填字段放进 `required`。不把审批结果或账号身份作为模型可授予的参数。执行端仍须校验参数、文件路径和账号归属。Codex 的动态函数格式会丢弃部分数值和长度限制，桌面适配器把这些值也写入对应参数的说明。
3. 在桌面和移动宿主分别接好平台回调。经确认向两个 Agent 共同开放的函数列入 `MaiSharedToolService::accountToolNames()`。目前开放 IM 查询 6 项、发送 3 项和云盘 5 项。移动端专属能力保留在原有注册表。
4. 按执行结果区分成功、失败、取消。发送进入队列只报告已入队，上传受理后返回任务编号，不能提前宣称已送达或已上传。
5. 增加正常、拒绝、取消、切换账号和错误输入测试。使用自有模拟账号和回环模型服务。检查实际发出的函数定义、原调用编号对应的结果，以及两个调用乱序完成时的归属。

## 接入位置

| 阶段 | 桌面 CodexAgent | 移动端 MaiAgent |
| --- | --- | --- |
| 注册 | `DesktopCodexBackend` 从 `codexSpecs()` 读取函数，交给原生 `DynamicToolSpec::Function` | `maiMobileAddAgentToolProxies` 将账号工具交给 `MaiToolRegistry` |
| 执行 | `host_tool_request` 经 `executeCodex` 进入工具 | `SharedToolProxy` 调用同一工具实例 |
| 结果 | `complete_host_tool` 将结果交还该次原生调用 | `MaiTurnRunner` 按该轮工具调用返回结果 |

模型提供的调用 ID 可以跨轮重复。桌面宿主使用与原始等待对象绑定的一次性编号。原调用取消后，旧结果和旧审批都必须失效。不得依据会话历史重建执行权限。

## 审批边界

上传到当前账号的私有云盘时，Agent 在对话中确认文件或目录、筛选条件、子目录和目标账号。用户已明确指定范围时直接处理该批次，范围不清或扩大时先询问。上传工具不逐个文件弹出审批卡。范围确认由对话指令引导，执行端仍独立核对账号、工作区路径、媒体类型和文件字节数。续传也须在已确认范围内。当前账号的云盘工具在所有权限模式下均不弹工具审批，包括中止上传、永久删除媒体和删除空目录。删除目标不明确时先在对话中问清。非空目录仍不能删除。

MaiChat 账号工具中，只有向他人发消息的工具在所有权限模式下都需要用户对本次调用单独确认。好友申请和建群不弹工具审批，仍需满足好友关系、成员和账号校验。文字、附件、引用回复、群聊和群发通过 `MaiImTools::isMessageSend` 声明 `requiresMandatoryApproval`。群发按本次完整收件人列表和正文确认。完全访问、会话授权和先前同意均不能代替本次确认。手动发送和在当前 AI 对话展示附件不受影响。

按用户要求修改本人昵称或头像、在工作区生成二维码或人像蒙版、创建日历事件和打开 Android 注销表单时，省去额外的工具审批。清理本会话已停止的相机或屏幕采集批次也不弹工具审批。系统权限、账号验证、路径检查、最终注销确认及第三方模型付费确认仍各自生效。

## 云盘原件

iOS 从相册备份实况照片时，调用 `mobile_export_photo_original` 或 `mobile_export_media_original` 并省略 `component`。只把返回的 `path` 提交给上传工具一次。预览工具返回的 JPEG 不用于备份。两份资源先经系统配对校验，然后分别保存到可续传队列，返回两个任务 ID。确认静图和 MOV 都出现在云盘后才能报告备份完成。单独请求 `component=photo` 或 `video` 时只导出对应资源。

静图和视频各自占用云盘空间。iOS 打开带配对标识的静图时，按同一导出 UUID 查找 MOV，由 Photos 还原实况并可长按播放。单独重命名或删除一个文件会影响配对。历史上传只有静图时，需要从系统相册重新导出原始实况照片。

## 回归入口

- 桌面 `DesktopCodexHostToolsTest` 与 `MaiChatHostToolsTest`，使用当前构建的原生库。
- 移动端 `MaiMobileToolProxyRoutingTests`、`MaiMobileToolHostBorrowTests`、`MaiMobileAgentTests --session-im-binding-only`、`MaiMobileAgentTests --history-display-only`。

## 会话工具与账号工具分开注册

桌面使用 Codex 原生 `DynamicToolSpec` 声明函数，适配层接收调用事件并通过 `Op::DynamicToolResult` 返回结果。新增业务函数在宿主注册和执行，无需往 Codex Core 写分支。桌面不为原生线程再创建一个 MaiAgent 会话，也不改写原生线程 ID。

`DesktopCodexBackend::appendSessionTools` 从共享注册表取得声明。宿主按当前登录、调用线程、轮次、工具调用和审批结果派发。会话工具与 14 个账号工具分别注册。配置完整的桌面端有以下 17 个会话函数。

所有会话工具在「请求批准」「帮我批准」「完全访问」下都不触发工具审批，包括删除历史、跨会话输入、跨设备操作和定时任务管理。桌面 CodexAgent 和 MaiAgent 使用工具本身的审批声明。执行前仍校验调用、账号、目标归属、参数和取消状态。跨会话输入或定时任务触发的新一轮对话，按目标会话的权限处理后续工具调用。

| 能力 | 函数 | 桌面执行边界 |
| --- | --- | --- |
| 本机目录 | `session_list` | 返回当前会话 ID 和本机顶层会话。使用 offset 继续分页 |
| 当前状态 | `session_status` | 查询当前轮或本次运行中缓存的近期结果，重启后可能查不到旧轮次 |
| 当前历史 | `session_history` | 使用原生游标逐页查询展示文本和工具摘要。search 在当前页筛选。没有 MaiAgent 文件偏移量或原始工具参数 |
| 改名 | `session_rename` | 只接受 title，按调用所在会话改名，等待原生持久化回执 |
| 新建、删除 | `session_create`、`session_delete` | 新建不切换前台。只允许删除本机其他空闲会话，保留工作目录。收到删除成功回执才清理同步房间 |
| 输入 | `session_send_input` | 目标必须是本机其他顶层会话。user_message_id 只表示接收成功。同一登录期间缓存近期 request_id 回执 |
| 设置目录 | `session_set_workspace` | 使用本机绝对路径。当前会话只报告已排队，轮次取消时丢弃，其他会话等待原生回执 |
| 跨设备 | `maichat_remote_session_` 加 list、create、delete、set_workspace | 复用 DesktopSessionSyncCoordinator，由所属设备处理并返回结果 |
| 定时任务 | `maichat_session_task_` 加 list、create、update、cancel | 复用 DesktopCodexSyncHost 正在轮询的任务库，未就绪时返回失败 |
| 会话附件 | `maichat_session_attachment_open` | 复用附件工具，按调用会话及当前账号验证访问权限 |

接入时在 `DesktopCodexHostToolsTest` 检查发送给回环模型的声明、审批及真实调用结果。默认使用「请求批准」，可用 `MAICHAT_TEST_SESSION_POLICY=assisted` 或 `full` 重跑会话用例。远端会话 ID 不可用作本机操作的授权。好友消息只进入 IM，不自动转入创作会话或自动回复。旧绑定不再恢复，已存聊天与已导入的会话历史仍可查看。

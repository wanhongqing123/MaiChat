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

当前两端对发送和上传均声明逐次审批。移动端完全访问会免除非付费操作的确认，桌面现有完全访问授权仍保留这四项的确认。工具声明和用户授权是两个层次，不通过改工具描述扩大已有授权。

## 回归入口

- 桌面 `DesktopCodexHostToolsTest` 与 `MaiChatHostToolsTest`，使用当前构建的原生库。
- 移动端 `MaiMobileToolProxyRoutingTests`、`MaiMobileToolHostBorrowTests`、`MaiMobileSessionIMTests`、`MaiMobileSessionIMBindingToolTests`。

## 会话工具与账号工具分开注册

桌面入口 `DesktopCodexBackend` 从 `registerMaiSessionTools` 读取当前对话改名的声明。模型只能提供 `title`。实际线程由本次动态工具调用确定，用户确认后复用侧栏的原生 `manage_session`，以原生持久化回执为准。其他会话工具不会随注册表一起开放。

| 能力 | MaiAgent 工具 | 桌面 CodexAgent 模型入口 |
| --- | --- | --- |
| 本地查询 | `session_list`、`session_status`、`session_history` | 未注册。桌面已有目录、运行事件及分页历史 |
| 当前会话改名 | `session_rename` | 已注册。原生线程，无需 MaiAgent 实例 |
| 新建、删除、跨会话输入 | `session_create`、`session_delete`、`session_send_input` | 未注册。不能把模型参数当作会话所有权证明 |
| 本地工作目录 | `session_set_workspace` | 未注册。移动端也关闭本地目录切换 |
| 跨设备 | `maichat_remote_session_` 前缀的 list、create、delete、set_workspace | 未注册。远程命令由所属设备按账号和设备会话处理 |
| 定时任务 | `maichat_session_task_` 前缀的 create、list、update、cancel | 未注册。已有跨设备任务管理与桌面原生线程任务存储 |
| IM 绑定 | `maichat_session_im_binding` | 未注册。原绑定回调依赖 MaiAgent 实例和账号状态 |
| 会话附件 | `maichat_session_attachment_open` | 未注册。属于附件访问能力，独立于历史读取和发送附件 |

适配其他工具时，沿用原函数的作用域。例如历史只能查当前会话。保留 Codex 原生成员的线程编号，避免将 UUID 转成 `ses_` 或把其他设备的会话直接交给本机引擎。界面已经支持的能力，仍需单独完成模型端的注册、审批与结果验证。

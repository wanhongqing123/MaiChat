# 连接器共用工具与同账号通信

2027-01-01，Windows，基线 25a59f1e3。复现时只连 Google，在新建和恢复会话内查看工具，调用 session_list，再同时打开 Codex 并互发任务。期望同账号同一份白名单生效，未授权请求被拒绝，发送审批只生效一次，结果按发起会话和目标轮次匹配，撤销共享或断开后不再放行。原版 Google 在 session/new 和 session/load 均发送空 mcpServers。Codex 工具目录和执行依赖 HostCodexConnection，远端新建固定选择 Codex。

## 实施和边界

复现时间为 23:27。Windows 测试端通过模拟的 ACP 子进程读取会话参数，旧实现返回 Missing tool endpoint。账号服务的新增用例也先失败，原因是 session_create 只接受 host-codex。原有发送重试在检查回执前遇到目标忙，现已提前查重。跨设备委派使用 mct- 和 UUID，仅对连接器 prompt 识别此前缀，其他命令仍校验原有 UUID。

ConnectorTools 由桌面账号持有，两个适配器共用 20 个工具的声明、验证、发送审批、调度和执行。Codex 保留托管会话限制。Google 只在 CLI 声明支持 HTTP 后按会话挂载本机入口，授权只驻留内存。断开或取消时释放等待，旧版 CLI 可继续聊天并显示工具不可用提示。未引入依赖，未改动内嵌 Agent。

远端新建使用设备登录、指定连接器、目录和目标端确认，打开后重查授权。既有 Google 会话仍需单独开启共享。列表中的连接器名称仅用于展示，路由按实际共享标识和设备登录校验。输入回执与执行结果分开。发起会话用 session_status 的 task_ref 查询原轮次结果，终态只返回至多 2048 个 UTF-16 单元的可见助手文本。只在内存保留有限记录，不自动向模型发送新一轮输入。受托任务禁止再次委派和创建或修改定时任务。撤销共享会销毁该授权下的结果，查询失败不自动重发。

## 验证记录

2027-01-01 23:56，Windows x64，Qt 6.12.0，复用 Release 缓存增量编译。本记录所在提交对应受测源码，基线见上。隔离构建目录位于 .cache/agy31/build，未覆盖正在使用的客户端。

- MainWindowLayoutTest 在双连接状态验证 Google 新建与恢复、工具目录、无凭据请求、伪造参数、跨连接器输入及结果、禁止转发、草稿隔离、独立断开、远端选择和一次确认。Google 使用模拟 ACP 进程发起真实回环 HTTP 请求，反向使用公共层的模拟 Codex 调用方。
- DesktopCodexHostToolsTest 与 run_connector_host_tools.py 使用真实 Codex CLI 和本地模拟 Responses，验证 20 个工具、允许和拒绝、去重、定时任务、当前会话历史和本机及模拟远端的 task_ref 查询。另测审批排队期间取消、撤权和图片回显。
- run_connector_session_sync.cjs --same-account 用真实本地 WSS 同步服务和两端临时身份跑通四种消息组合。覆盖接收回执、任务结果查询、长度上限、共享撤销、拒绝 Google 新建时不回退到 Codex。测试脚本使用临时 Qt 插件路径和独立测试输出。Windows 桌面合计 37 次用例执行通过，排除初始化与清理，包含四组 WSS 和 20 项菜单等回归。
- 账号服务使用 node --test 执行 maiim-actions、maiim-session、maiim-edge、maiim-mailbox 四组，41 项通过。
- Windows 7.1.28 测试构建校验 38 个二进制和 505 个 PE 导入及 Qt 插件。fileStage 和 fileUnzip 中 maichat.exe 的 --smoke 进程 53320 和 58028 均以 0 退出。两份主程序 SHA-256 一致，为 6385B672273632A61E9F1EDC86130B5B1CB9337F5A28F5DFC43CDD3D6EA4341D。ctEvidence 保留本轮测试摘要供复核。
- 未使用真实 Google 账号或线上服务，未做 macOS 实机及两台物理设备联调。账号服务允许 Google 远端新建的变更需随服务部署，未执行线上部署、安装或发布。

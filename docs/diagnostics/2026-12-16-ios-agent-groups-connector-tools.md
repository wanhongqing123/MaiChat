# iOS 远端 Agent 分组与 Codex 工作目录

2026-12-16 上海时间 14:09 起，基线 e67a5f0a4。iPhone 14 Pro Max 模拟器 iOS 26.5，复用 ios-current 和 opus55-20261122/device-derived。复现步骤、界面录屏、自动化结果与回环测试日志保存在本机 .cache/ios-agent-groups-1216。

## 操作和表现

打开创作中心的对话抽屉，原先电脑名旁的加号创建普通会话，普通会话未分组，只有 Codex 拥有独立分组。现在 Mac、Windows 设备标题只显示在线状态、名称及总数。MaiChat Agent 和 Codex 分别显示数量和加号，折叠按设备和来源隔离。无会话时保留首次创建入口，离线不可创建。手机仍使用原单层目录。

MaiChat Agent 加号直接新建，保留原工作目录编辑菜单。Codex 创建时确认电脑与默认目录或指定目录。指定时输入目标电脑上的绝对路径，电脑核验目录是否存在。路径错误时保留面板和输入，不退回默认。当前 DesktopCodexSyncHost 只在 connector_create 时接受 workspace，拒绝对 hcx_ 房间发送 session_set_workspace。没有改变这一约定。

## 同一目录并发与恢复

macOS 使用本机 codex-cli 0.177.4 和隔离 CODEX_HOME。运行 tests/run_host_codex_loopback.py 的 --parallel，两个 thread/start 使用同一临时路径，A 的本机回环响应暂停，同账号端 B 先完成，释放 A 后收到独立回复。81d64aeee 加入断线重连、目录规范化比较、两个原生 ID 各出现一次、分别恢复历史并比较 Answer A 和 Answer B。更新后连续三次通过。--attach 也通过。仅连接本机测试供应端，没有使用用户登录或付费模型。多会话共用目录时文件和 Git 工作树仍共享；未验证 Windows 原生并发或文件写入冲突。

## 由电脑端自有品牌 Agent 调用连接器

7069767a4 新增 maichat_codex_connector_create。用户在 iPhone 选中设备下的 MaiChat Agent 并要求在具体目录创建 Codex 对话。工具由电脑端内置 Agent 调用，只接受 workspace_path，复用当前已连接的官方 CLI 创建回调。校验账号、登录、绝对路径、目录存在性、非根目录及 hcx_ 共享结果。没有新建进程代理、改写自有 Agent 的会话工具、自动选择新会话或向新会话发送提示。项目名匹配由当前 Agent 结合用户指令与本机查找工具处理，遇到歧义应先确认。没有添加设备目录扫描或目录历史同步。

DesktopCodexHostToolsTest 用模拟手机命令进入桌面同步收件箱，由包内真实 Agent、回环 Responses 工具调用和独立临时 CODEX_HOME 内的本机官方 CLI 创建，核验同步列表同时含原会话和新共享房间。未连接、目录缺失、夹带设备参数三个失败场景与原本机、远端创建工具回归通过。主窗口连接器测试和 Mac Release --smoke 通过。应用摘要 516ee6a9a47d0205d58e32ba8c50df2778c457c701a3a579b4a86d550bad19d2。日常 Mac 进程 30352 仍使用 /Applications/MaiChat.app，摘要前缀 8b3204a660be。

## iOS 准备与验证

使用隔离桌面目录数据和本机 WSS 测试服务。初次联调发现旧坐标点到了云盘，改用“创作中心”真实按钮。最初无效目录改正后，旧提示会短暂残留在新会话里。现在目录错误仅由创建面板显示。复跑确认原地改正路径并创建成功，第二次选默认目录未带上次路径，普通 Agent 的创建、取消删除及删除仍能完成。测试账号的 IM SDK 显示无效测试凭据提示，此测试不依赖 IM，未使用线上账号。查看 sheet、wire 和 retry 录屏及分组和工作目录截图。

真机 Release 4.0.4 (271) 构建及严格签名校验通过，主程序 SHA-256 为 4a830ba0e603d777ee83d6c1991002b6db6efaea40833cc0adad04cba31b2715。配对 iPhone 正在运行 4.0.4 (273)，PID 49696，未覆盖安装。以上为分段验证，没有在个人账号上发起真实模型调用或从真机发起跨端端到端测试，未发版。

iOS 提交 4506b1e20。模拟器应用调试库 SHA-256 为 cf8d5bb2bc7366799344e294ba214cd8e6ff03a79a584aa08c12e9896d6c1a7d，安装与构建一致。validated 三项和 retry 两项均通过。

# CodexAgent 通用工具接入候选清单

核对日期：2026-12-12。主仓库源码
`647ec5307805c607797ea6b3f855a0dc928038c5`；CodexAgent
`2e90c3a7af9e4a0f7381d48ca8139559bba34028`。

用户要求先讨论具体接哪些工具。本轮检查源码、注册入口和声明，没有调用任何真实工具、
读取用户消息或操作窗口，也没有修改工具注册、产品版本或发行资产。
下列均为待用户讨论的候选，不表示已经接入 Codex 或取得工具执行授权。

## 建议首批：账号与 IM、云盘、文件处理

| 能力 | 现有工具名 | 用途与现有边界 |
| --- | --- | --- |
| 当前账号 | `maichat_get_current_account` | 读取当前宿主登录身份；不接 Codex 登录，不向模型交付账号凭据 |
| 联系人、会话、未读 | `maichat_list_contacts`、`maichat_list_conversations`、`maichat_get_unread_summary` | MaiChat 自身联系人与会话；不等同手机系统通讯录 |
| 消息读取与搜索 | `maichat_get_messages`、`maichat_search_messages` | 本地持久化单聊历史，分页、时间与方向筛选；本地覆盖不等于完整云端历史 |
| 发送与回复 | `maichat_send_text`、`maichat_send_media`、`maichat_reply_message` | 文字、图片、视频、音频/普通文件及引用回复；沿用发送审批，入队不等于送达 |
| 云盘查询 | `maichat_cloud_drive_list_media`、`maichat_cloud_drive_search_media`、`maichat_cloud_drive_list_folders` | 现有私有云盘图片/视频及文件夹；不宣传为任意文件云盘 |
| 云盘传输 | `maichat_cloud_drive_download_media`、`maichat_cloud_drive_upload_media` | 下载到授权工作区、上传已有图片/视频；复用原客户端和上传任务状态，上传接受不等于完成 |
| 媒体信息与处理 | `ffprobe`、`ffmpeg` | 媒体信息、转码、剪辑、抽帧、音轨处理；沿用同一进程内执行核心、路径与取消策略 |
| OCR | `ocr_image` | 现有桌面本地图片文字识别与位置返回；当前未发现 MobileAgentAdapter 中同名 OCR 注册，手机端需接能力后才开放 |
| 二维码生成 | `maichat_generate_qr_code` | UTF-8 文字生成 PNG；现有此工具不提供二维码识别 |
| PDF | `generate_pdf` | Markdown 生成 A4 PDF；现有平台渲染器及私有密码表单复用，非 PDF 阅读/编辑工具 |

上述共 19 个已有工具名。这一批可覆盖：查消息找到素材 → 从 IM/云盘取文件 →
识字或媒体处理 → 生成文件 → 发送给联系人。具体名单仍需与用户协商。
IM、云盘、FFmpeg、二维码和 PDF 可在当前桌面与 MobileAgentAdapter 的注册源码中找到；
这只是源码可复用性核对，没有冒称 Codex 在 iOS/Android 已运行通过。

## 可随后补充的已有能力

| 组别 | 现有工具例子 | 接入前需明确 |
| --- | --- | --- |
| 群聊 | `maichat_list_groups`、`maichat_get_group_messages`、`maichat_send_group_text`、`maichat_create_group` | 加入群的身份与发言/建群审批；现有群消息接口与单聊历史能力不同 |
| 完整上传控制 | `maichat_cloud_drive_list_pending_uploads`、`maichat_cloud_drive_pause_upload`、`maichat_cloud_drive_resume_upload`、`maichat_cloud_drive_abort_upload` | 继续复用同一个账号上传队列，保留逐次审批和取消结果 |
| 云盘整理 | `maichat_cloud_drive_create_folder`、`maichat_cloud_drive_update_folder`、`maichat_cloud_drive_delete_folder`、`maichat_cloud_drive_move_media`、`maichat_cloud_drive_rename_media`、`maichat_cloud_drive_delete_media` | 文件夹、移动、重命名和删除等写入动作的授权范围 |
| 图像/视频分析 | `cv_scene_detect`、`cv_motion_detect`、`cv_image_quality`、`cv_image_compare`、`cv_document_corners` 等 | 构建能力和返回语义；场景变化、运动、质量并非剧情或人物身份理解 |
| 时间与设备信息 | `current_time`、`system_resources`、`network_ip` | 时间/资源与外网查询各自边界；平台不支持的能力不注册 |
| 本地基础工具 | `curl`、`openssl`、压缩/解压 | 与 Codex 原生执行能力的分工、路径及网络限制；同一执行核心复用 |
| 日历 | `maichat_calendar_create_event` | 宿主 OS 权限、平台导入交互，以及当前 Codex 会话的真实身份映射 |
| 本地视觉/人像 | `detect_faces`、`segment_person`、`mobile_beautify_image`、`mobile_reshape_body` 等 | 平台能力、模型资源和宿主适配；不借桌面实现宣称所有端已具备 |

## 需要另行讨论的组别

- 联网检索：`web_search`、`web_fetch`。现有实现走 GLM Web Search / Reader，
  声明明确为供应商计费；这不是纯本地工具。接入需确认供应商、费用和与 Codex
  可能提供的同名工具如何选用唯一执行路径，不能静默覆盖。
- 设备交互：截图、键鼠、手机相机/相册/浏览器、播放控制、SSH。
  涉及当前设备宿主能力、OS 权限和可能的界面操作，不能通过通用注册顺手开放。
- 图像/视频生成：已有供应商工具的费用、启用状态和平台注册不同。
  桌面存在多个 `addInternal` 旧任务恢复入口，不能因源码有工厂就全部对 Codex 开放。
- 账号修改、加好友、群发：现有头像、昵称、改密码、好友申请与群发等工具先列为
  独立讨论范围；首批当前账号查询不包含这些写入能力。

## Agent 自有状态与重复能力

Codex 原生已有命令执行/持续输入、补丁与看图等实现；本轮保留其现有路径，
不为同一能力再注册第二套 `exec_command`、`write_stdin`、`apply_patch` 或 `view_image`。
是否随特定模型/配置开放，以实际 Codex tool plan 为准，不能仅凭源码文件存在下结论。

MaiAgent 的 `session_*`、子 Agent、问答、工具输出读取、待办等管理工具依赖本后端
生命周期/存储/回调。它们的 `MaiAgent*`、`MaiSessionStore*` 和子 Agent 宿主不能
直接借给 Codex。定时任务 `maichat_session_task_*` 和会话 IM 绑定也需要真实后端
身份与执行调度设计，不伪造 MaiAgent Session 来凑现成接口。
`maichat_session_attachment_open` 会绑定 `context.sessionId`，先待该身份设计完成；
首批私有云盘下载不等于启用了这个会话附件入口。

共用工具的执行入口须接收宿主授予的账号/会话/调用身份、工作区、权限与取消，
在原有进程内 worker 执行并把结果返回原 Codex dynamic-tool 回调；不通过 MCP
或第二个 MaiAgent 推理循环。未选中的工具不进入模型目录；返回附件与大输出
还需原始调用身份、大小和生命周期控制。

## 本轮核对的主要源码

- `MaiChat/desktop/src/agent/AgentController.cpp`：桌面通用工具、构建开关与内部生成入口。
- `MaiChat/desktop/src/ui/MainWindow.cpp`：账号 IM、云盘、远程会话、SSH、播放宿主注册。
- `MaiChat/desktop/src/MaiChatTools/MaiChatHostTools.cpp`：IM 工具名、范围及审批。
- `MaiChat/MaiChatTools/MaiCloudDriveTools.cpp`、`.h`：三端共用云盘声明与当前账号回调。
- `MaiChat/MobileAgentAdapter/MaiMobileAgent.cpp`：移动端工具注册和共享工厂调用。
- `MaiChat/MaiChatTools/MaiMobileHostTools.cpp`：移动端 IM、相册/相机/浏览器等宿主边界。
- `MaiChat/desktop/src/MaiChatTools/DesktopOcrTools.cpp`：本地 OCR 的实际桌面路径。
- `MaiChat/MaiChatTools/MaiQrCode.cpp`、`MaiAgent/AgentTools/MaiPdfTool.cpp`：生成范围。
- `MaiAgent/AgentTools/MaiGlmWebTools.cpp`：GLM 检索及计费声明。
- `MaiAgent/include/MaiTool.h`：通用执行环境与后端专用依赖。
- `CodexAgent/codex-rs/core/src/tools/spec_plan.rs`、`handlers/shell_spec.rs`、
  `handlers/apply_patch_spec.rs`：Codex 原生及 dynamic tool 注册路径。

本轮是工具范围审阅，没有运行产品工具测试，也没有把已有测试文件的存在报成通过。

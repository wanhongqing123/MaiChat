# Windows 创作中心所属端收到远端图片后只显示路径

2026-12-17 上海时间 11:17 至 11:24。Windows 11 x64，MSVC 2022 Release，Qt 6.12.0 原生 windows 平台。复用 6.0.6 的 `bdcab451691c1394c3a0eee70a113c43c7e93d93` 构建，CodexAgent 为 `b6cf5879c1960a905afd1ca233f21da338f418e8`，实际加载的 `codex_maichat_agent.dll` SHA-256 为 `32aac139e84ae65a91a33066d774d129e5263f65d0037e72fe5ca4d3242fd261`。

## 复现

1. 在独立 Windows 桌面和临时账号目录中运行 `DesktopCodexHostToolsTest` 的 `sync-actions` 缓存副本。沿用本地 HTTPS 存储、模拟模型和真实内置后端，打开该线程的 `ConversationSourceView`。
2. 由 `mac` 来源的模拟会话命令经 `acceptInbox` 依次在独立夹具中测试纯 PNG、文字加 PNG、文字加 PNG 和 TXT。命令仅传附件 ID。混发时为 TXT 单独模拟已上传对象，避免原单对象存储夹具复用图片 ID。
3. 检查工作区、同步发布的消息片段及本机用户气泡。销毁视图，再从同一后端重开同一线程。预期两次均可见图片缩略图，保留原文和普通文件。

## 基线证据

三组 PNG 均能解码为 156×100，混发的 TXT 内容与夹具一致。每组图片只取一次，混发另取一次文档。同步记录均含带附件 ID 的 `image` 片段，混发另有 `file`。逐张查看六张截图，本机实时和重开均显示 `[附件] .maichat/session-attachments/…-owned.png`，三个场景的 `messageImageLabel` 数量均为零。混发另有一行 TXT 路径。

`DesktopCodexSyncHost.cpp` 第 1255–1265 行把所有附件的相对路径追加到输入正文，同时另传图片路径。第 1084–1100 行为同步消息构造带类型的片段，第 996 行发布时再写入这些片段。由此可区分附件读取成功、同步端持有图片信息与所属端只显示路径三种观察结果。

## 共享修复后的同场景复测

11:27 至 11:29，同一构建目录增量编译 `6845b141933b2cb4ceb4afcd69a99e4246332e46`。CodexAgent DLL 摘要不变。主程序构建后的运行库检查通过，覆盖 38 个二进制和 503 个 PE 导入。测试副本的可执行文件 SHA-256 为 `b6c93c3333042977d18bcd0a2b7567b77cbf51e6223789987f01c2c0adba7cf0`。

| 新发内容 | 实时缩略图数 | 重开缩略图数 | 实看结果 |
| --- | ---: | ---: | --- |
| PNG | 1 | 1 | 仅图片，无 PNG 路径 |
| 文字和 PNG | 1 | 1 | 原文字和图片均可见 |
| 文字、PNG 和 TXT | 1 | 1 | 保留文字和 TXT 附件路径，仅图片恢复为缩略图 |

六张截图中的蓝色图片均可见，六个对应控件的位图均非空。每次经 `DesktopCodexBackend::source` 创建数据源，核对账号、会话工作目录及导入记录对应的实际文件和非空附件 ID。模型夹具仍收到相对路径。仓库的 `importedImagesStayScopedAcrossLiveAndHistory` 和 `historyResultDoesNotCrossReopen` 均通过。

另跑 `conversation_source_view_test` 时，原生、离屏均在 `toolRowsOmitTimeButKeepTextTimestamps` 第 270 行失败。截图中工具之前的正文缺少时间，之后的正文有时间。基线离屏记录中该项通过。这是单独的时间显示问题。

## Session Sync 所属端全套对照

11:30 至 11:34，核对 `desktop_session_sync_host_test.exe` 的 6.0.6 原件与该版构建回执，SHA-256 为 `5827a66762a1d6b0e2d68c87e1bd940e9226f5e369e86da3f0ff4519e1f07b23`。修复版重新链接后的 SHA-256 为 `66aac905caaf1df1197c6e33d0ee4e67fb4ebdd2e05f55478b5bc4525e3a88f8`。原发布回归只选择了部分用例，本次对两版均不传函数筛选。

| 运行条件 | 两版各自通过 | 失败 | 跳过 |
| --- | ---: | ---: | ---: |
| Windows 原生 | 100 | 12 | 2 |
| offscreen 隔离剪贴板 | 101 | 12 | 1 |
| offscreen 全套启用本地 TLS 夹具 | 100 | 14 | 0 |

同条件逐项比较，两版失败名称和行号一致。常规 12 项失败在 `DesktopSessionSyncHostTest.cpp` 第 2206、3745、4533、4588、4693、4918、5042、5093、5247、5334、5535、5612 行。原生另跳过剪贴板用例，该项在离屏通过。

常规测试跳过的 `temporaryImageLocalTlsCachesAcrossExpiryAndOwnerOffline` 在基线单独补跑 TLS 时，第 1373 行未找到 `remoteSessionImage`，与常规失败合计 13 个不同用例。整套设置 TLS 还会切换 `explicitImagePreparationWaitsForPendingAckWithoutModelOrHistoryScan` 的分支，第 1107 行下载失败。单独记录本地服务响应为 HTTP 404 `binding_mismatch`，夹具限定的 `mac` 和 `session_a` 与运行时设备和会话均不匹配。未改动夹具绑定规则。以上对照仅确定这些失败在 Windows 基线已有，未逐项比对 Mac 日志。

验证范围为 Windows 所属端原生视图和同进程重开。未使用真实 Mac、线上账号或付费模型，未执行安装或发版。未修改共享实现或仓库测试。保留隔离日志与前后截图用于核对，临时二进制和测试账号目录在验收后清理。

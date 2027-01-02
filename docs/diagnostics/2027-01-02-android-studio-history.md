# Android 工作站历史补拉与 Windows 同源复测

2027-01-02 北京时间 11:02 至 11:21。Android 提交 `c7ce603dd`，Windows 使用共用 Qt 提交 `a17606fe5`。参见[跨端问题与服务端样本](2027-01-02-studio-history-batch.md)。

## 复现与预期

在隔离账号中写入多会话历史，穿插工具步骤和另一端发出的输入、答复与追问。冷启动、关闭后重开，先检查最近会话，再等待旧记录补齐。预期不发送新任务，预览不推进正向游标，重放不重复。到达行数或字节边界后应能继续，失败时不跳过原游标，不反复请求被拒绝的授权。

## 定位与改动

原 Android 请求只带 `after` 和 `chat_version`。工作站 HTTP 历史走账号 JNI，默认 1 MiB。修改前的合成回环在两种历史路径接收 12 MiB 时都返回 curl 63。普通 IM 的本地历史读取和工作站的带授权增量读取仍分别按原有协议运行。

- 批量请求带 `history_batch:1`，首次和此后间隔至少 15 秒请求 `recent_desktop:true`。以有效页的 `next` 续拉，遇 `more` 立即继续。预览及正常记录共用去重键，每页最多 10000 行。
- 大页失败等待 1 秒，同游标用旧页预算重试，成功后恢复批量。鉴权、限流或小页失败保留原有退避。附件仍在末页后单独下载，详情沿用原请求路径。
- 仅工作站历史 POST 设为解压后 12 MiB 上限、35 秒超时。运行时确认 libcurl 具备 zlib 才协商 gzip。未变更依赖配置，现有两 ABI 的 curl_config.h 均未启用 HAVE_LIBZ。

## 验收与边界

- Android Gradle 离线测试 Debug 9 组 80 项、Release 3 组 35 项通过，均无跳过。Debug 使用仓库 studio-local 内存服务及两个 Node 测试生成的合成样本。回放 `STUDIO_BATCH_SAMPLE` 的 4787091 字节、7473 行响应，冷开和重开各一批。旧版 `STUDIO_CHAT_PREVIEW_SAMPLE` 游标 20、52、83，第一页可见 mac-input、mac-final 和 follow-up，三页补齐后没有重复。另验 10001 行续拉及超限拒绝、重复页、游标停滞、降级恢复、401/403/429 和末页附件下载。
- NDK 27.3 编译修改后的 JNI 源文件，arm64-v8a 与 armeabi-v7a 均通过。Windows 本地 JNI 和 libcurl 回环用 7 条路径、两种方法、上限及多一字节验证。默认 identity 28/28，隔离编译仓库 libcurl 并使用已有 zlib 的对照组 28/28，其中仅两种历史路径的 4 个 POST 协商 gzip。超限没有发布部分正文。未构建或安装到设备，未访问线上服务。
- Windows x64 MSVC Release，Qt 6.12，100%、150%、225% 隔离桌面历史回归各 10/10（含初始化清理）。首轮脚本在 Windows PowerShell 5.1 解析失败，核对相同文本后使用带 BOM 的临时脚本复验。137 个便携目录与 ZIP 解包文件一致，主程序 SHA-256 为 `58a12bccec8726433c2f949decb176cabd21eb9cf728518de11306d443b5874b`，仅系统 PATH 下 PID 52496、64076 均正常退出。
- 额外的 studioDraftKeepsHistory 在 150% 第 1612 行、225% 第 1574 行分别出现过磁盘读回失败，隔离复测各档 3/3。已核对 Qt Windows 的 QFile 共享标志不含 FILE_SHARE_DELETE。另用 QTemporaryDir 连续 5 轮持有只读句柄，QSaveFile 提交均失败且原值保持，Qt RenameError 为 10。同一条件调用 MoveFileExW(MOVEFILE_REPLACE_EXISTING) 后立即读取 GetLastError 为 5。关闭句柄后替换与新建 QSaveFile 提交均成功，错误为 0。该实验复现了写入受阻条件。草稿处理由共用 Qt 协作者跟进，未在本次 Android 变更中修改。

# Windows 连接器启动与账号状态验收

2026-12-16 上海时间。初始自编译对照使用 `7b32e5c11`，验收入口来自 `9fe5d94f9`。用户确认改用官方完整包后，分发实现与最终验收基线为 `354695006`。内置 CodexAgent 的 gitlink 未变。

## 版本来源

Windows 的外部 CLI 来自 [OpenAI Codex 0.177.4](https://github.com/openai/codex/releases/tag/rust-v0.177.4) ，发布提交为 `50c90d2e9294930c2a5ee77eb106498f1e2a096e`。曾使用的旧快照位于 `wanhongqing123/codex` 的 `maichat/agent` 历史。相对上游 `3b6d3cf858`，旧快照有下列四个 12 月 9 日的提交。它们早于 12 月 16 日的 Windows 打包工作。

| 提交 | 作用 |
| --- | --- |
| `538bb4db2` | 增加原生库 C ABI 验证和 SwiftUI iOS 测试 App |
| `a95199f00` | 允许嵌入方设置客户端身份及专用请求头开关 |
| `3f33001ea` | 更新身份配置和两轮对话验证文档 |
| `ae5b4edba` | 调整 iOS 测试 App 的身份为 maichat，更新文档 |

## 可复现检查

进入 MaiChat/desktop，构建完成后运行 `python -B tests/check_codex_connector_runtime.py <目录>/connector/bin/codex.exe`。验收脚本在空白目录中使用独立的文件凭据存储，限制 Windows PATH，核对版本和 login status。按连接器实际 clientInfo 初始化 stdio，验证返回的 User-Agent 含目标版本、codexHome 指向隔离目录、account/read 处于未登录状态、thread/list 为空，最后确认子进程正常退出。

Mac 本机安装的 0.177.4 已通过该检查。临时 CMake 工程的测试注册与命令路径校验通过，执行时使用 Mac CLI。5 项发布脚本单元测试通过。本机日志在 `.cache/connector-acceptance-1216/`。这项检查没有读取用户登录状态，也没有发起订阅登录或模型请求。

## 包内组件的区分

- `maichat/agent` 的历史提交 `ae5b4edba` 仍保留 `codex-rs/cli/Cargo.toml` 和 `codex-rs/app-server/Cargo.toml`。12 月 12 日的 `cc4de40c2` 裁剪了独立前端。当前 gitlink `dde8c2540` 用来构建内置库与工具执行助手。
- 6.0.3（`09f3df73c`）在 Windows 上打包 `codex_maichat_agent.dll` 和 `maichat-codex-helper.exe`，连接器仍查找系统安装。12 月 16 日 `830e546e8` 才引入从裁剪前提交导出 CLI 的构建方案，未据此发布安装包。
- `175dbdb4c` 将连接器源码换成 OpenAI 正式标签，使用独立的 Cargo 目标目录。普通 Windows 构建复制 `codex.exe`、`codex-code-mode-host.exe`、`codex-command-runner.exe`、`codex-windows-sandbox-setup.exe`、`codex-exec-server.exe` 和清单、许可文件到 `connector/`。ZIP 与 NSIS 从同一个暂存目录取文件。

## 直接分发官方完整包

用户明确要求包含全部组件，后续构建直接下载 [Codex Windows x64 官方包](https://github.com/openai/codex/releases/download/rust-v0.177.4/codex-package-x86_64-pc-windows-msvc.tar.gz)。源码构建的五件不进入最终产品。归档为 201811489 字节，SHA-256 为 `16e5d6075f1df947e1df994eef322f18b5fadba095ea61ad60b70d4553c8526a`。

- 先核对归档哈希，再按仓库清单核对每一个文件。保留根目录 codex-package.json 和 bin、codex-path、codex-resources 三个子目录。46 个文件共 579134177 字节，含 7 个 EXE、26 个 DLL 和 13 个清单、许可及其他说明文件。源码包的 LICENSE 和 NOTICE 与现有 ThirdPartyLicenses 中 Codex 原文一致。
- Mac 新缓存下载、含空格路径、已缓存的重复构建均通过。在一次性 CMake 目录的展开副本中移除 codex-path/rg.exe，再构建检测并修复缺失。随后全部 46 个文件与原包逐项一致。LLVM 检查 33 个 PE 均为 x64，按每个二进制文件对导入名称去重后共 363 项。通过 7 项清单回归及 Mac 系统 CLI 隔离回环。
- Windows 协作端回报 `354695006` 隔离组装得到相同 46 项，逐项 SHA-256 匹配，7 项单元测试通过。主程序签名 OpenAI OpCo, LLC 为 Valid，CLI 0.177.4、rg 16.0.0。空白配置的 login status、初始化、account/read、thread/list 均通过。
- Windows 端另完成了五件自行编译程序的隔离对照，均为 x64，正式版本和握手检查通过。仅作对照。正式打包使用官方包，未采用自编译五件。
- Windows 正常 Release 构建、嵌套依赖检查（38 个二进制，503 项导入）、暂存目录和 ZIP 解压目录启动通过。ZIP 内 46 项与官方清单一致，无旧版平铺文件。两端均按上游语音组件清单复核了 39 个摘要。
- 原隔离脚本遇到 Windows 清理临时目录失败。占用对象是临时 codex 目录，进程为默认插件同步启动的 Git。上游 core-plugins 的 manager.rs 受 plugins_enabled 控制，startup_sync.rs 使用 Codex 目录作为 Git 的工作目录。Windows 原样 CTest 重跑通过，Qt 连接器 8/8。单独在临时配置中设置 plugins = false 后 Windows 对照三轮退出和清理均通过，Mac 同配置三轮通过。`2326322d1` 只修改验收脚本，不改产品或用户插件策略。

## 最终验收与边界

11:27，Windows 协作端完成两处暂存、ZIP 与 NSIS 独立解包核验。四处的 connector 均为 46 个原版文件且逐项 SHA-256 一致，应用根目录与 connector 根目录均未出现旧的平铺副本。四处 PE 检查均覆盖 38 个二进制、503 个导入。两种包的 136 项应用文件仅使用说明不同，NSIS 另有 6 个安装支持文件。使用精简 PATH 时，暂存、ZIP、NSIS 解包目录下的 MaiChat --smoke 均退出 0。

`2326322d1` 的脚本直接检查 NSIS 解包目录的 `connector/bin/codex.exe`，0.29 秒退出 0，临时目录无残留。首轮的 Git 进程自然释放占用后，协作端仅清理了空测试目录。NSIS 报简体中文 LegalCopyright 字段警告。没有在用户目录执行安装、覆盖升级、登录订阅、调用真实模型或发布 GitHub Release。若手动部署过平铺试验版，本次全新解包检查不能证明升级时会移除其遗留文件。

内置 CodexAgent 保留通用会话全文检索逻辑。它先尝试 ripgrep，找不到可执行文件时使用内置扫描。MaiChat 的 maichat-agent 常规目录读取指定 search_term 为 None 且 use_state_db_only 为 true。连接器的 codex-path 归独立 CLI 使用，本次改动没有将此目录写进全局或内置 Agent 的 PATH。

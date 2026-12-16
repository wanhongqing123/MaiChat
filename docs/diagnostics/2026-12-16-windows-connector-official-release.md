# Windows 连接器固定使用官方 Codex 0.177.4

2026-12-16 上海时间 10:02 至 10:08。基线 `fd8ccdefd`，实现 `175dbdb4c`。在 macOS arm64 上检验源码与构建条件。

## 问题与修改

原脚本从内置模块的 `maichat/agent` 历史导出 `ae5b4edba`。该提交包含客户端身份定制，Cargo 工作区版本为 `0.0.0`，打包只检查版本输出非空。此前选择这个提交是为了复用完整的 CLI 源码，遗漏了连接器对上游发行身份和版本的要求。

Windows 连接器现在直接获取 [OpenAI 的 rust-v0.177.4](https://github.com/openai/codex/releases/tag/rust-v0.177.4)，与本机 Mac 验证的系统 CLI 对齐。标签指向提交 `50c90d2e9294930c2a5ee77eb106498f1e2a096e`。固化标签、提交、源码 ZIP 及锁文件摘要。每次在干净目录中解压，Cargo 产物按标签隔离。内置 CodexAgent 的 gitlink、身份和凭据逻辑均未变。

官方标签的工作区版本为 `0.177.4`。参照上游发布流程执行 `cargo update --workspace` 后核对 Cargo.lock，再使用 `--release --locked` 编译。源码校验覆盖 CLI 和四个辅助程序。构建与打包阶段均要求实际程序输出 `codex-cli 0.177.4`，防止旧包或自定义后缀混入。上游 login 模块的 User-Agent 读取编译期包版本。没有以实际账号验证订阅，无法由此确定订阅失败的具体原因。

## 复核记录

- 在 MaiChat/desktop 运行 `python3 scripts/build-windows-connector.py --cache <目录> --check-source`，空缓存与复用缓存均通过。Python 客户端首次下载出现不完整响应，改用系统 curl 后多次得到相同 SHA-256。版本清单见 `scripts/windows-connector-release.json`。
- 本机 Rust 1.99.1 的离线 Cargo 校验仅更新了 180 个本地包的版本号，外部依赖和校验和无改动。五个目标元数据版本均为 0.177.4。CMake 和 Ninja 空跑确认版本清单变化会触发重新构建。
- `python3 -B tests/test_windows_connector_release.py` 五项通过。额外使用 Mac 已安装 CLI 验证版本输出与隔离回环，使用临时工作目录和本地模型响应。证据保存在本机 `.cache/windows-official-codex-1216/`。
- 当前环境没有 Windows MSVC。尚未验证 Windows 二进制、PowerShell 打包、安装器、官方账号登录或订阅请求。未发布新包。

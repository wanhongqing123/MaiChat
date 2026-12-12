# Codex 公共 C++ 接口去 Qt 与工具范围协商

日期：2026-12-12；平台：macOS arm64；父仓库起点
`ad8237cc47ab9fd9deada85b915f78306cfc8083`。
Codex 模块起点 `3a27ba966f472304f2dce0c0e185901acc004a16`，本次模块正式提交
`2e90c3a7af9e4a0f7381d48ca8139559bba34028`，已推用户 fork 的 `maichat/agent` 并独立读回。
父仓库由包含本文的提交固定该 gitlink。

## 用户需求与验收操作

用户要求未来 iOS、Android 也能调用 CodexAgent，不能把 QObject、QString 等
Qt 类型当成跨端公共 Agent 接口；另明确要求接入哪些通用工具必须先与其协商。

本轮验证操作为：仅使用系统 C++ 工具链构建公共接口并运行自有 ABI fixture；
在已有桌面构建中让正常产品与 Qt 适配调用同一份接口，再使用本地供应商 fixture
验证凭据、会话、审批、历史及关闭。预期不需要 Qt 才能构建公共库，不复制执行核心，
也不因界面退出而提前释放原生回调上下文。没有操作用户的窗口或读取真实聊天。

## 实现边界

```text
桌面 Qt / 后续 iOS、Android 平台适配
                    ↓
CodexAgent/cpp：标准 C++ Runtime + Credentials
                    ↓
原有 C ABI → 进程内 Rust Codex
```

- `CodexAgent/cpp` 提供 C++17 的 `Runtime`、`NativeApi`、`Credentials`，不依赖 Qt、
  MaiAgent 实例、网络供应商客户端或界面线程。平台提供已解析符号及模块寿命令牌，
  也可直接静态绑定函数表。没有新增第三方依赖。
- 从 `DesktopCodexRuntime` 移出原生 handle、凭据路由、撤销、回调保活与事件队列。
  桌面只保留 QLibrary 加载、Qt 类型转换和主线程投递；原有 Qt 定时收尾器调用
  公共接口的非阻塞 shutdown poll，不再有第二份原生生命周期实现。
- 原有凭据实现移入模块；`MaiCodexCredentialBridge` 仅是源码名称别名，删除其旧
  `.cpp` 实现。`MainWindow.h` 仅把旧 class 前置声明改为 include，不改业务逻辑。
- 事件保持原顺序，每批最多 128 条、8 MiB，只为当前待投递批次唤醒一次宿主。
  超限清掉整批并报告投递错误，不交付残缺记录；普通命令停用，显式 Stop 仍可提交。
  `beginShutdown` 立即撤销凭据与投递；只有 native destroy 成功后才能释放上下文。
  析构时仍 busy 的错误宿主使用方式保留上下文至进程退出，不能误报已关闭。
- 公共接口传递原生后端 JSON，业务无关的强类型会话协议仍在
  `MaiChat/Conversation`。桌面模型菜单、账号服务适配和界面仍使用 Qt；
  这次没有把它们宣称为已完成的 iOS/Android 产品接入。
- Codex 登录、供应商请求、MCP 与原生工具的现有路径未改；没有注册新的宿主通用工具。

## 验证与原始证据

复用 `.cache/mac-local-history-20261209/build` 和
`.cache/codex-embedding-20261211/protocol-build`；独立公共 C++ 的首次小构建目录为
`.cache/codex-agent-module-20261212/cpp-build`。

| 检查 | 本端实际结果 |
| --- | --- |
| 独立标准 C++ 可执行文件 | 5 个控制通过，涵盖工作线程顺序、128 条/8 MiB 边界、积压时 Stop、未知/换号路由、等待获取凭据时取消及 busy 保活 |
| 会话/凭据公共层 CTest | 5/5；保留原凭据读取与代际断言 |
| 正常桌面产品及两个测试目标 | 最终 build 0，Rust 原件未变 |
| 实际 bundle 原生库及 executor helper、本地供应商 | 完整 17/0/0，原生刷新/提问/审批/模型切换/恢复与关闭控制通过 |
| 公共界面 source view | offscreen 15/0/0；不当用户原生 GUI 验收 |
| iOS arm64 simulator 编译 | Runtime.cpp、Credentials.cpp 均 syntax-check 0；未做 Rust 移动端链接或设备运行 |
| 动态依赖 | 独立 C++ 测试只有 libc++、libSystem，没有 Qt |
| 来源清单 | 6,385 个记录逐文件大小/SHA256 精等，新 C++ 与改动文档已纳入 |

首轮桌面构建暴露 `MainWindow.h` 旧 class 前置声明与新 alias 冲突，7 个编译错误；
已修成 include 并完整重建。首轮原生测试漏传 helper 环境变量为 15/0/2，随后带实际
helper 和历史硬断言完整运行 17/0/0；原始失败与 skip 日志均保留，没有倒填。

证据目录 `.cache/codex-agent-module-20261212/`：
`cpp-desktop-build.log`、`cpp-desktop-build-retry.log`、`cpp-desktop-build-final.log`、
`cpp-native-runtime-test.log`、`cpp-native-runtime-full-test.log`、
`cpp-native-runtime-final-test.log`、`cpp-source-view-test.log`、
`cpp-protocol-tests-final.log`、`cpp-ios-compile.json`、`cpp-manifest-check.json`、
`cpp-verification.json`、`cpp-module-push.log`。保留供后续 Windows 独立消费。

## 通用工具待用户选定

已提出首批候选：① 本地 OCR、二维码、FFprobe、FFmpeg；② IM 联系人/会话/消息查询、
发文字/媒体/文件及回复。用户可选一组或两组；云盘、联网搜索、设备控制和付费生成
另行协商。未收到选择前不注册这些工具，不把本轮公共接口验证算作通用工具完成。
后续接入必须复用同一工具执行核心、账号、路径、审批和取消机制，不能再启动一个
MaiAgent 推理循环，也不能用 MCP 绕接。

未运行真实用户 App 的 GUI/smoke/安装/重启；未调用付费供应商；未改版本、tag 或
5.0.9 正式资产。iOS/Android 产品接入和 Windows 运行结果均不在本端本轮结论内。

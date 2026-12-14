# Windows 独立宿主 Codex 连接器验收

2026-12-14 21:25 至 21:28，Windows 11 x64，MSVC 14.44.35207、Qt 6.12.0。主仓 `ba4ee6990be6dd4decf9a6cfbf5b6bd214d39d50`，CodexAgent `7477da95fef44cd1247f4995f61e1b38509da8ae`。复用独立检出 `.cache/r311/src` 和 `.cache/r311/build-msvc`，保留既有 Qt 键盘补丁。Release 的 MAICHAT_USE_FAKE_CLIENT 与 MAICHAT_LOCAL_PREVIEW 均为 OFF。

## 构建与复现

构建 maichat、host_codex_connector_test、main_window_layout_test 成功，部署检查覆盖 5 个二进制、138 项 PE 导入和 Qt 插件。通过 scripts/run-tests-windows.ps1 在隔离的用户目录和 CODEX_HOME 中运行。Qt 使用 offscreen，主窗口测试注入模拟 IM 客户端。仅用测试 EXE 自身作为独立宿主，未登录、未调用已安装的 Codex、未连接线上服务、未打包。

| 操作 | 预期与实测 |
| --- | --- |
| host_codex_connector_test 的 missingProgram、independentHostRoundTrip | 拒绝相对路径。测试进程通过标准输入输出完成目录、历史、流式响应、拒绝审批、问答、追加、停止与重连。旧请求未生效。两项通过，含初始化与清理 4/0，662 ms。 |
| main_window_layout_test 的 connectorHasIndependentDesktopEntry | 设置 MAICHAT_CONNECTOR_TEST_FIXTURE 为同一次构建的 host_codex_connector_test.exe 绝对路径。入口在创作中心与联系人之间，首次点击才创建页面，未实例化内置后端。选中 Fixture，发送输入后显示流式文本与审批。切换联系人再返回保留线程，断开后页面和子进程清理通过。含初始化与清理 3/0，742 ms。 |
| 同一主窗口用例的补充对照 | 不设夹具，输入 invalid，验证错误提示和页面复用，330 ms。指定夹具并设 QT_SCALE_FACTOR=1.5 复跑，805 ms。两次均通过，所有运行均无跳过。 |

## 截图观察与边界

在 1160×820 逻辑窗口中，查看连接页和发送后的截图。100% 和 150% 下，独立审批区域出现横向滚动条，按钮下沿被裁切，文字可读。可复查 ConversationSourceView.cpp 第 436 行的高度上限及第 1464 行计算独立审批宽度时使用的外层宽度。现有用例没有断言按钮完整可见，未确认系统窗口下的表现，未修改共用布局。未验真实宿主账户、套接字代理或安装包。

本次截图、日志和二进制摘要保留在 `.cache/host-connector-1214` 供布局复查。以下为运行测试及同次构建程序的 SHA-256。

| 产物 | SHA-256 |
| --- | --- |
| host_codex_connector_test.exe | 60dce0e11b66ee779c0d0c6f3205ba2b65f312f95293d8192ba0ab95532d9941 |
| main_window_layout_test.exe | 51c9ec27cd56675de7b5bbf08d3a6288a2013ff7b58dda55ab512994caca5c18 |
| maichat.exe | b7f5f8f046d6770c3566c0862f3f32817c83b6b379a57e94c9a5c8bccc761d44 |

## 21:31 审批区修复回归

2026-12-14，Windows 11 x64，固定提交 `64d2c8cbadd620204e9f16b0b945338ff5bdf835`，子仓仍为 7477da95f。原 Release 目录增量构建成功。部署检查通过 5 个二进制、138 项 PE 导入和 Qt 插件。

MAICHAT_CONNECTOR_TEST_FIXTURE 指向同目录 host_codex_connector_test.exe。使用 Qt offscreen，清除 QT_SCALE_FACTOR，按顺序设置 MAICHAT_CONNECTOR_ZOOM 为 100 和 150，分别运行 main_window_layout_test 的 connectorHasIndependentDesktopEntry。这里测试应用内缩放。两档均核对实时截图，审批按钮边框完整，下沿不再被滚动条遮挡。全部可见审批按钮的矩形均在视口内，中心点命中对应按钮。

| 应用缩放 | 审批视口与内容尺寸 | 拒绝按钮位置和尺寸 | 横向、纵向滚动上限 | 复跑结果 |
| --- | --- | --- | --- | --- |
| 100% | 829×197 | (412,145)，391×38 | 0、0 | 通过，719 ms |
| 150% | 974×287 | (483,209)，452×57 | 0、0 | 通过，755 ms |

首轮三组进程均退出 0。额外的 SourceView 测试在汇总脚本中漏列了二进制摘要，修正本地记录脚本后按同一顺序重跑。两档主窗口用例各 3 项通过，SourceView 22 项通过，均含初始化和清理，零失败、零跳过。未连接真实账号或发包。

测试程序 main_window_layout_test.exe 的 SHA-256 为 90a50836690b4024e9322d2a3c0481ebe9a7fa4d7b4ee688b1e4b408681604f9。夹具哈希与上次一致。日志和截图位于 `.cache/host-connector-1214/hc14-repeat-*`。

## 23:17 至 23:30 同连接并发与 Windows npm 定位

Windows 11 x64，MSVC 14.44.35207、Qt 6.12.0 Release，子仓仍为 7477da95f。先在 `e361c64d8c767fcf5b405df1c97ff370dfcc1150` 验证，再对 Windows 定位修复 `11c8acbbd86ef3acce2c97ea6c033f08e515202b` 复跑。两次正常客户端和指定测试均增量构建成功。未操作用户实例、账号或发布。

| 用例 | 原提交 | 修正后 |
| --- | --- | --- |
| host_codex_connector_test 的 missingProgram、independentHostRoundTrip、parallelApprovalsAndStops | 5 项通过，1121 ms | 5 项通过，1209 ms |
| main_window_layout_test 的 connectorHasIndependentDesktopEntry，100% | 3 项通过，900 ms | 3 项通过，916 ms |
| 同上，150% | 3 项通过，940 ms | 3 项通过，957 ms |

统计含初始化和清理，零失败、零跳过。MAICHAT_CONNECTOR_TEST_FIXTURE 为当次 host_codex_connector_test.exe 绝对路径，MAICHAT_CONNECTOR_ZOOM 依次为 100、150。查看两档 offscreen 并发与结束截图。A、B 同时等待审批，跨会话审批和错误轮次停止均被拒绝。切换及刷新保留 A 草稿，停止 B 后 A 仍等待审批，允许 A 后分别显示已完成、已停止。审批区横纵滚动上限均为 0，按钮可见和中心命中断言通过。

### 自动定位复现

本机用户的 npm 全局目录没有 Codex。使用 npm install 的独立临时 prefix 和 cache、禁用安装脚本，安装 @openai/codex@0.172.0。只把临时 prefix 加入隔离探针的程序查找路径，保留 Qt 与系统依赖。实际路径相对 prefix 为 `node_modules/@openai/codex/node_modules/@openai/codex-win32-x64/vendor/x86_64-pc-windows-msvc/bin/codex.exe`。该文件 416707888 字节，SHA-256 为 3f42b12274b353ecb3ec555e6c8d0a43f6c6cb29c3a546179bc12dee4855deb6。

分别链接修正前后的 maichat_host_connector.lib 调用 HostCodexTransport::locate。旧版仅探测 vendor 下的 codex 子目录，在真实临时安装和模拟的嵌套、同级、内置三种 bin 布局中均返回空。修正后四种均找到预期绝对路径。旧嵌套和内置路径、PATH 直接命中优先、无程序返回空的对照通过。仅改 Windows 分支。未实测 ARM64。

### 安装版回环与清理

使用 WindowsApps OpenAI.Codex 26.1209.2433.0 的 codex.exe，临时 CODEX_HOME、工作目录和 127.0.0.1 Responses 服务。A 的响应被挂起，B 先完成并拿到自己的答复，再释放 A，两个线程分别收口。旧 Python 脚本在 QTest 退出 0 后清理 host 目录时遇到 WinError 32。初步诊断用的独立副本仅用于观察文件占用。

同步 `6bde3ea05f509841dbffcb92b78e9f0cb7ca5258` 后，独立检出 2a3c16f63 的 run_host_codex_loopback.py 与该提交的 Git blob 均为 d781c98a4d8684fa38e580304c1d5733675415e3。原样运行 --parallel，未外加等待或改写脚本。QTest 进程 17652 退出 0，isolatedInstalledCli 通过，含初始化清理 3 项、886 ms。观测到临时目录创建并消失。再次直接运行脚本核验退出码为 0，1.613 秒。另用临时 npm 0.172.0 原件直接运行同一脚本，退出 0，3.033 秒。各次新版运行后临时根目录内均为 0 项。

本次修正后 host_codex_connector_test.exe 的 SHA-256 为 efb6170683ae549ef0ab7c5535cb5e9ae50d043d78f4a4afa77e3b9553e66342。复核日志、截图及二进制摘要位于 `.cache/host-connector-1214` 的 hc14-bin1、stock-6bde 和 npm-wire 记录。未连接真实模型或验证附加到已有后台的模式。

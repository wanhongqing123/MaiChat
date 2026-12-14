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

# Windows 本机 Codex 会话创建方筛选回归

2026-12-15 15:32–15:34，Windows 11 x64、MSVC 14.44、Qt 6.12.0，使用独立检出 `.cache/r311/src` 和 Release 缓存。代码为 `be12c64c7dabe256d984d066faac69a4d44d4b3a`，子仓 `7477da95fef44cd1247f4995f61e1b38509da8ae`。95792ac74 相对验证输入只补充 macOS 记录。

## 操作与结果

- 正常客户端、连接器测试、宿主工具和主窗口测试增量构建成功，部署依赖检查通过 5 个二进制、139 项 PE 导入和 Qt 插件。
- host_codex_connector_test 选跑 onlyMaiChatThreadsReachCatalog、independentHostRoundTrip、parallelApprovalsAndStops、missingProgram、discoverInstalledCli、windowsStoreDiscovery。含初始化与清理 8 项通过，零失败、零跳过。混合页的 5 条记录仅保留 originator 精确等于 maichat_connector 的 2 条。同名外部记录、相似来源、无来源均未入选，直接注册及打开外部 ID 也未生效。
- main_window_layout_test 的 connectorHasIndependentDesktopEntry 使用本轮夹具 EXE，设置 MAICHAT_HOST_SHELL_SAMPLE=1 和 MAICHAT_CONNECTOR_ZOOM=100、150，分别通过。第一页仅有外部和无来源记录，过滤后继续翻页。核对两档 offscreen 目录截图和用例断言，界面只有 Fixture、Second，自动同步目录条数为 2。刷新、切换、停止第二个任务并完成第一个任务后，原会话和草稿仍保留。
- run_connector_session_sync.cjs 本机 WSS 回环退出 0。WindowsApps Codex 26.1209.2433.0 使用临时 CODEX_HOME 与本机 Responses 夹具运行 run_host_codex_loopback.py，普通及 --parallel 均退出 0。普通模式重连后重新查到相同线程 ID，来源为 maichat_connector。两次均无临时目录残留。

本次使用模拟账号、离线 Qt 夹具和本机回环。未测试附加到已有后台，未检查或修改用户历史，未验证已同步旧记录清理。未改动 6.0.2、未部署或发包。截图与回执在 .cache/win-connector-creator-1215。

| 产物 | SHA-256 |
| --- | --- |
| desktop_codex_host_tools_test.exe | 0a258061aec4432c8a358058de31515246492fb5a122008712c3ca7b3dfede5f |
| codex_maichat_agent.dll | 3bbe147796646e9b4c51bbe3261461cfb447f1830bfe47696253d520cdcd852b |
| maichat-codex-helper.exe | 76a80dd2ed35a11aaae8d8ebf3906dc69b69948aabab1a27ef624e27edcc101c |
| host_codex_connector_test.exe | f1dc72311bf00e81be2b6f96feb6e995238bd12d5fa5ed3b833fac60a0552010 |
| main_window_layout_test.exe | 1d500ec823e69d2474cc649031a8ba65463737b4bbc65c736d8ac47ced0c9f83 |
| maichat.exe | c1994d2f2d35fe44014bcc8b08870387da1f15e089e41c47cb3bcc15d525ce9e |

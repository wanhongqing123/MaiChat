# Windows 共用会话与显式共享验证

2026-12-15 01:08–01:13，Windows 11 x64，MSVC 14.44、Qt 6.12.0、Release。主仓 `6fd7ce4e71995c14a9733f9c499958d35f1542db`，CodexAgent `7477da95fef44cd1247f4995f61e1b38509da8ae`。复用独立检出 `.cache/r311/src` 和 `.cache/r311/build-msvc`，MAICHAT_USE_FAKE_CLIENT 与 MAICHAT_LOCAL_PREVIEW 均为 OFF，沿用既有 Qt 键盘补丁。未打开用户客户端、登录真实账号或发包。

## 复现与结果

在各自独立的用户目录和 CODEX_HOME 中运行，主窗口和宿主工具进程均设置 MAICHAT_CONNECTOR_TEST_FIXTURE 为本轮 bin/host_codex_connector_test.exe 的绝对路径。模型使用本机回环，IM 和同步回执由测试夹具提供。宿主工具和运行时显式加载同源 DLL，部署 DLL 与辅助程序分别和原生构建输出的 SHA-256 相同。

| 用例 | 观察结果 |
| --- | --- |
| DesktopCodexHostToolsTest 的 originalDynamicCallThroughSharedTools，指定 sync-connector、sync-actions、maichat_session_im_binding | 三项通过。共享后原内置会话仍保留，拒绝离线输入、同 ID 不同内容、错误轮次停止与审批重放。跨入口重复输入未重复展示。撤回后旧房间失效，再次共享使用新房间，本地仍可发送。 |
| MainWindowLayoutTest 的 connectorHasIndependentDesktopEntry、codexFriendOpensOnlyCurrentDeviceRoom、conversationAddMenuKeepsActionsAndAnchorsToButton | 三项通过。确认前不发布目录，确认后仅共享所选会话，停止共享后草稿保留。旧登录对应菜单项不读历史，当前登录打开指定房间，添加菜单保留动作与锚点。 |
| MAICHAT_CONNECTOR_ZOOM 依次为 100、150 | 两档连接器页面均通过。查看共享确认、并发审批和好友菜单截图，只有授权会话显示共享。审批区滚动上限均为 0，按钮完整可见，中心命中通过。 |
| 额外回归 | 完整 desktop_codex_host_tools_test 59 项、desktop_codex_runtime_test 26 项、host_codex_connector_test 三个指定夹具场景含初始化与清理共 5 项，均零失败、零跳过。定向重复不累计。sync-actions 另跑本机 TLS，确认一次上传、一次签名读取和工作区字节一致。 |

正常客户端和四个测试目标增量构建通过，部署检查覆盖 5 个二进制、138 项 PE 导入及 Qt 插件。未出现 MSVC 编译错误，MainWindow.cpp 第 539 行有 C4858 未使用返回值警告。首次合并构建额外加入 mai_conversation_session_test 时，现有缓存的 BUILD_TESTING=OFF 使 Ninja 未生成该目标。保持原配置，单独用同版本 cl.exe 编译 MaiConversationSessionTests.cpp 并链接本次 maichat_conversation_protocol.lib，退出 0，覆盖归属、投递、去重和撤销。

主窗口为 Qt offscreen，插件提示不支持窗口置顶和键盘抓取，未验证系统窗口焦点或真实跨设备网络。验收日志与截图位于 `.cache/win-session-sync-1215`。

| 本次二进制 | SHA-256 |
| --- | --- |
| desktop_codex_host_tools_test.exe | 906299966def8eb9cad926ac7d2f2f00a17dfaa0e3c2b7b8b31a79ee8a8db60d |
| desktop_codex_runtime_test.exe | bfb6443f7b61ca0cc7f79c99976ce61af237884309cf0beaa20427481e416223 |
| codex_maichat_agent.dll | 3bbe147796646e9b4c51bbe3261461cfb447f1830bfe47696253d520cdcd852b |
| maichat-codex-helper.exe | 76a80dd2ed35a11aaae8d8ebf3906dc69b69948aabab1a27ef624e27edcc101c |
| host_codex_connector_test.exe | 108be7737a13508c641312de2d60fececce7cad638f7318609a875d1603d36e3 |
| main_window_layout_test.exe | 768d509d1e0aa56723faf6f3c35656621d47e830e21cff15144488d89ebf3c7e |
| maichat.exe | 3b090826769c916db94309fbce2a73ab22fac5c41edda1796919395321dcb1b6 |

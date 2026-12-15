# Windows 创作中心改名审批、工具时间与权限菜单回归

2026-12-15 11:07–11:09，Windows 11 x64，MSVC 14.44、Qt 6.12.0、Release。独立检出 `65a97c170dd8136d1dacd57c62f1877c1f1df3f0`，CodexAgent `7477da95fef44cd1247f4995f61e1b38509da8ae`。复用 .cache/r311/build-msvc，正常客户端和测试目标增量构建退出 0，部署检查通过 5 个二进制、139 项 PE 导入及 Qt 插件。部署的 DLL、辅助程序分别与原生构建输出哈希一致。

## 操作与结果

| 隔离测试 | 通过 | 失败 | 跳过 | 耗时 |
| --- | ---: | ---: | ---: | ---: |
| conversation_source_view_test 全组 | 23 | 0 | 0 | 1436 ms |
| desktop_codex_host_tools_test 全组 | 59 | 0 | 0 | 55916 ms |
| main_window_layout_test 的 desktopOnlyOpensNativeThreads | 3 | 0 | 0 | 1400 ms |

每组统计含初始化与清理。主窗口实际指定一个业务用例。

- 在默认请求批准及显式完全访问下调用当前会话改名。rename-current 和 rename-full-access 均更新标题且无审批。rename-reject-target 仍拒绝指定其他会话。删除会话、跨会话输入、好友绑定、IM 发送和云盘上传的审批对照通过。
- 在同一条消息中按正文、运行中改名工具、完成后正文的顺序更新。运行和完成均无工具时间标签，前后正文时间保留。跨页折叠历史的 67 个工具行也未显示时间。核对截图，session_rename 已完成行无时间，两侧正文均显示 06:13。
- 进入更多菜单的操作权限，单击完全访问即提交一次并关闭菜单。无二次确认，等待匹配回执才选中，旧回执不生效。失败恢复原选项，草稿保留。主窗口使用本次部署的进程内库完成权限切换。

## 边界与证据

使用 Qt offscreen、隔离的用户和 Codex 目录、模拟账号与本机回环，未操作用户账号或客户端，未发包。已查看工具行和权限菜单截图。日志、截图与二进制哈希位于 .cache/win-session-policy-1215。

| 产物 | SHA-256 |
| --- | --- |
| desktop_codex_host_tools_test.exe | c8ed0067b4c31eaaa9ca54649e10919b1832f80eea1bc9ecaa2aa2ef680754e0 |
| conversation_source_view_test.exe | 0f39f9036346e9eba36c4b9d3334459f3db2341987b65c1b8e2e5f172ab18427 |
| codex_maichat_agent.dll | 3bbe147796646e9b4c51bbe3261461cfb447f1830bfe47696253d520cdcd852b |
| maichat-codex-helper.exe | 76a80dd2ed35a11aaae8d8ebf3906dc69b69948aabab1a27ef624e27edcc101c |
| host_codex_connector_test.exe | 5981371b9688fb7679cd75980c26882e2fba0163b164a47ced2458fa4b5c70fe |
| main_window_layout_test.exe | d94c81ed5d6e06b855da076ab67d9f988073b18ce24e84c2388431ac7c362917 |
| maichat.exe | 76aaa2b09b9596fb852912878ddea1baf35914929bfbbcbd73ee75bca6356125 |

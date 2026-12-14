# Windows 会话工具与运行时回归

2026-12-14 17:42 起，Windows x64，MSVC 14.44，Release。指定主仓 `a65190539ee6bd4a95f4a9ce7b9dbbbb48c6016c`，CodexAgent `7477da95fef44cd1247f4995f61e1b38509da8ae`。

## 复现和修复

复用独立检出 `.cache/r311/src` 与 `.cache/r311/build-msvc`，构建 maichat、desktop_codex_host_tools_test 和 desktop_codex_runtime_test。预期两组完整用例加载同源原生库和辅助程序，在本机回环正常结束。Qt 沿用既有 Windows 键盘补丁。

原提交的 DesktopCodexHostToolsTest.cpp 第 552、553 行报 MSVC C2326。测试在 localSync 自身初始化表达式中的两层 lambda 引用了 localSync。复用同一 cl.exe 参数做 /Zs 对照，原文件退出 2。测试修复 `371b124aec4c9a652b37731fc769649a2705f728` 改在构造完成后、启动前绑定接收对象，定时回调按值捕获接收对象指针和消息标识，仍以原协调器为 Qt 生命周期上下文。修正后 /Zs 退出 0。相对指定版本仅改变这一个测试文件，未改产品、原生库或断言。

## 17:56 验证结果

首轮构建退出 2，保留 C2326 记录。上述修复后同目录增量构建退出 0，正常客户端部署检查通过 5 个二进制、138 项 PE 导入及 Qt 插件。Qt 6.12.0，独立用户目录、临时工作区和 Codex 数据目录，回环模拟供应商。测试显式加载部署 DLL 和辅助程序，两者与本次原生构建输出的 SHA-256 分别一致。两组均含初始化和清理，未跳过用例。

| Windows 套件 | 通过 | 失败 | 耗时 |
| --- | ---: | ---: | ---: |
| desktop_codex_host_tools_test | 58 | 0 | 52097 ms |
| desktop_codex_runtime_test | 26 | 0 | 37432 ms |

覆盖本机与远端会话管理、IM 绑定、定时任务、附件、当前会话改名、权限拒绝、停止及请求复用。额外通过 run_session_image_local_tls.py 对同一宿主二进制单跑 sync-actions，36632 ms，确认一次房间上传、一次签名读取和工作区文件字节一致。此复跑未重复计入 58 项。未启用另需手机配对的可选场景，未运行旧 MaiAgent 桥测试。未发包、安装、启动用户实例或调用真实账号。

| 本次构建产物 | SHA-256 |
| --- | --- |
| codex_maichat_agent.dll | 3bbe147796646e9b4c51bbe3261461cfb447f1830bfe47696253d520cdcd852b |
| maichat-codex-helper.exe | 76a80dd2ed35a11aaae8d8ebf3906dc69b69948aabab1a27ef624e27edcc101c |
| maichat.exe | 1baa149f8de19dff6e617ff9b8a8e7c0f979770a373b7ce1e73a184e7bebb255 |
| desktop_codex_runtime_test.exe | c30e5855dbaad26d3232e94fc4d746cdb113c12194b28b7eed75b717f1c9b6ed |
| desktop_codex_host_tools_test.exe | dbe787bff633a5d2538aee3faa3f4a835dd9738430ab2da15c25e90783341e31 |

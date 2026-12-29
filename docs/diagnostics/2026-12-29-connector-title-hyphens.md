# 连接器远端会话标题丢失连字符

2026-12-29 18:15 至 18:21（北京时间），Windows 11 x64，MSVC 14.44，Qt 6.12.0 Release。基线 `3be1b6ec8`，修复 `d9973dbcffcf4ecec9fc798b8b4d2a6ff37d92ec`。

## 复现和证据

1. 在 Windows 连接器共享名为 `whq-u3player-trial` 的会话，从另一台电脑的连接器展开该设备。预期标题和本机一致。用户截图中 Mac 列表显示为 `whqu3playertrial`。
2. 在 `DesktopCodexHostToolsTest` 的 `originalDynamicCallThroughSharedTools:sync-connector` 中捕获发往 `session-sync/presence` 的目录。旧版直接发出了 `Codex · whqu3playertrial`，回归断言失败。此时数据尚未经过服务端或接收端绘制。
3. 用同一 Windows 编译器和 Qt 检查 `DesktopCodexSyncHost::share` 的正则。旧字符串编译后实际模式的 UTF-8 十六进制为 `5b002d1f7f2d5d`。第二段范围缺少上界，结尾的 `-` 成了匹配字符，U+0080 也未被过滤。

## 修复和回归

连接器和内置会话共用 `directoryTitle`，由正则引擎解析 C0 和 C1 范围。两条路径各自沿用 96 和 100 个 UTF-16 码元的上限，保留代理对截断保护、空标题回退和原有前缀。在来源电脑更新并重新发布目录后，接收端可从新目录取得原名。没有改动会话 ID、聊天记录或服务端数据。

- 用真实候选原生库、测试账户和本地连接器夹具回归。断言首次目录保留所有连字符，更新为 `whq-u3player_pcwebtest` 后房间 ID 不变，过滤额外的 U+0001 和 U+0080。把更新后的目录标题传给 `HostCodexPage`，断言列表中精确匹配一行。临时抓取列表控件核对了实际文字。
- Windows Qt 测试在 100% 和 150% 下检查连接器目录与侧栏，另测同步、改名和目录筛选。五次 QtTest 汇总分别为 6、11、5、5、3 通过（含初始化和清理），无失败或跳过。测试程序未链接欢迎页的 openai-blossom.svg，出现资源警告，标题断言正常。
- Windows 7.1.21 本地验收包 `MaiChat-win64-v7.1.21-20261229-d9973dbcf.zip` 的 SHA-256 为 `6aae95c58d82077537d18d356e55b4f355487b5fdf55edd2db411bd368a5bfb9`。发布目录和解压目录 134 个文件逐项一致，46 个连接器文件校验通过。两个目录启动的 `maichat.exe --smoke`（PID 30552、35316）均从对应目录加载 WebRTC 并退出 0。
- 未连接用户的线上账户，未在 macOS 做跨设备实测，未覆盖已安装版本。

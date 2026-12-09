# Windows 最终私有包与本端远程目标更新

2026-12-09，Windows 11 x64 / MSVC 14.44 / Qt 6.12。正式产品源码
`a8efcf6cdde051cc3017225b5a109339383e9be2`，包括凭据恢复、文件引用及 A/B/C 后台数据库。

## 原件与启动

消费者从 9ed1 正式快进到 a8ef。17 项已有覆盖及一个新增 presentation header 均先
逐字节备份、与目标 blob 核齐，再只恢复该明确列表；保留既有 Qt 子模块修改。
正常产品 tracked 状态干净，Release OFF/OFF，无项目注入 hook。
正常构建退出 0（51.26 秒），正式 PE/插件检查 3 binaries / 116 imports 通过。

原件位于 `.cache/windows-closure-20261209/private-package-a8ef/`：

| 原件 | 字节数 | SHA256 |
| --- | ---: | --- |
| `MaiChat-win64-v5.0.6-20261209-a8efcf6c.zip` | 237620968 | `847bd6940d1ff8f44b5404e7050df16dfc14286807485aed6ba946b26ab59ad9` |
| `MaiChat-win64/maichat.exe` | 191766528 | `087dbc9865807ed4864d7e0031b16807ee4261b829467dc7f9ba3d09a74f58bb` |

ZIP CRC 通过，staging 与实际解压的 84 项 SHA 全等。两份目录均在新 profile、裸
Windows/System32 PATH 下运行 `--smoke`：staging PID 72272（1.24 秒）、解压 PID 82732
（1.34 秒），均退出 0、实际显示所属 MaiChat 登录窗，无所属 `#32770` 系统错误框。
9ed1 和 3f 原件继续保留，公开 506 资产未变。

## 仅本端已授权 Windows 目标的实际更新

此前用户明确需要手机连接本端 Windows MaiChat；本轮继续该目标维护。操作前核对
原 PID 40036、3f EXE SHA、原登录 HWND 6621766 仍属于该 PID 且可见，DPI 正确的
802×776 尺寸与已知登录窗一致。没有读取聊天页面。操作脚本在关闭前再次核对 HWND
和 PID，若已变为新的账号窗口则拒绝操作。

正常关闭旧登录窗并等待进程退出，没有强杀。两个目录绝对边界核齐后，单一
PowerShell 中将旧目录重命名为
`D:\Program Files\MaiChat.rollback-20261209-3f88`，部署完整 a8ef 目录并保留原卸载程序。
原 3.2.2 回退目录 `MaiChat.rollback-20261209-remote-v1` 不动；账号数据没有清除。
新安装的 84 项 SHA 与原件精等，正式依赖检查再次 3/116 通过。

正常无参数启动并重复读回：PID **85932**，
`D:\Program Files\MaiChat\maichat.exe`，启动时间
**2026-12-09 12:08:45 +08:00**，EXE SHA 与 a8ef 原件精等。
其实际新登录 HWND 19468206 可见、尺寸 802×776；仅截取该登录窗并将新的二维码
发给请求连接此目标的用户。没有代用户批准登录。

## 未完成的现场边界

本端目标没有取得登录批准和手机发现成功的端到端回执。用户随后已明确暂停此子项，
不再推进扫码/发现，也不把其登录操作作为凭据故障排查的前提。
用户另报的“同一 Windows 电脑、同 DeepSeek 的部分会话失败”截图尚未与此运行实例
对齐，不能把本端目标更新当作该闲置故障的真实复测或根因证明。
Mac/iOS 实际 App 没有因此获得操作授权或被更新。

测试与原生 UI 回执见本轮三份桌面诊断，C 的完整 App78/0、Host29/0、DB41/0、
ChatState20/0、Group16/0、UI5/0、Row46/0/1环境槽跳过、原生13/0及独立渲染3/0均保留
精确来源。没有将同秒 pending 排序或 Android 外接键盘称为已完成。

缓存内 `verified-private-package.json` 记录封装时身份；随后实际更新以
`installed-target.json`、`login-preflight.json` 和本记录为准，不倒改原封装历史。

# Windows 私有源码检查点 3f88 的封装回执

时间：2026-12-09，北京时间。平台：Windows 11 x64、MSVC 14.44、Qt 6.12。
用途：为已提交的 Creator 共用消息行与异步历史生成可审查原件；没有发布或替换客户程序。

## 源码与构建身份

- 产品源码：`3f88b01cf660d7f8a02bce16086adc8d7292fd58`。
- 构建消费目录：`.cache/r311/src`；已从 `9fe466af` 快进到该正式提交。
- 快进前44个已知覆盖文件逐字节备份，全部按规范换行与目标 commit blob 精等；
  快进后恢复原测试输入字节。13个 LF 文件只有 Git stat 差异，确认 raw 与 blob 精等后刷新 index，
  staged diff 与 tracked status 均为空。原有 Qt 子模块工作不修改，作为既有构建基础单列。
- 正常 Release：`MAICHAT_LOCAL_PREVIEW=OFF`、`MAICHAT_USE_FAKE_CLIENT=OFF`，无 task 项目注入 hook。
- `final-pinned-3f88-normal` 正常 `maichat` 构建退出0，203.76秒；
  windeployqt 与正式 PE 检查通过：3 binaries、116 imports、Qt plugins。

## 原件与完整性

本机原件位于 `.cache/windows-shared-message-adapters-20261209/private-package-3f88/`。

| 原件 | 字节数 | SHA-256 |
| --- | ---: | --- |
| `MaiChat-win64-v5.0.6-20261209-3f88b01c.zip` | 237561600 | `33275473f6a0f36d4d740c9612bff5a29494a916fca10a1aa205621c53244093` |
| `MaiChat-win64/maichat.exe` | 191613952 | `6e8d64039ba6e6536ae00f76108360dcbd99099849554571b51d16725c8daee1` |

正式 `package-windows.ps1` 在预先确认不存在的新 staging 目录运行，退出0；
ZIP CRC 检查通过，staging 与实际 ZIP 解压后的84个文件 SHA 全等。
版本仍为5.0.6，文件名的源码 hash 和本回执区分此私有检查点与已公开的506原件。

## 两次实际启动检查

分别从完整 staging 和实际 ZIP 解压目录运行 `maichat.exe --smoke`。
每次创建独立 USERPROFILE、APPDATA、LOCALAPPDATA、TEMP，PATH 仅 Windows/System32 与 Windows。
按各自真实 PID 采集顶层窗口，二者均出现本程序登录窗口、退出0，未出现该 PID 的系统 `#32770` 错误框。

| 目录 | PID | 耗时 | 退出码 |
| --- | ---: | ---: | ---: |
| staging | 65016 | 1.41秒 | 0 |
| ZIP 解压 | 88272 | 1.36秒 | 0 |

`--smoke` 未启动登录请求，不读取客户账号，不替换、停止或重启运行中的用户程序。
源回归和实图证据另见 `2026-12-09-creator-shared-message-source-adapters.md`；
此处启动检查仅证明这两份完整目录可加载，不能替代真实账号或完整用户流程验收。

原始 `package-receipt.json`、`verified-private-package.json`、package/smoke 日志及原件均保留。
没有公网上传、发布、覆盖或修改已公开 `v5.0.6` 资产；Mac a985 和待答复 GUI 边界不变。

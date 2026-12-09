# Windows 凭据与后台数据库检查点的私有包

2026-12-09，Windows 11 x64，MSVC 14.44 / Qt 6.12。产品源码固定为
`9ed1ece573a542d929c5c23c8e869ed88f351b94`，含凭据恢复 `1d8a8d4d`、完整文件引用
`5340f200`、启动及普通消息后台数据库 `9ed1ece5`。不含后续工具恢复/帧的 Phase C。

## 源码和构建身份

消费者 `.cache/r311/src` 的 35 项已知覆盖先逐字节备份，34 项与目标 blob 按规范
换行精等；另一项是已跑过实际 RED 的未提交 Phase C 测试，仅保留备份，没有混入包。
随后只恢复该明确列表并在既有 main 上快进到正式提交；产品 tracked 状态干净。
既有 Qt 子模块修改原样保留，不宣称整个依赖源码树无修改。

正常 Release `MAICHAT_LOCAL_PREVIEW=OFF`、`MAICHAT_USE_FAKE_CLIENT=OFF`，无项目注入
hook。固定提交后的正常 `maichat` 构建退出 0，55.23 秒；部署及正式 PE/插件检查
3 binaries / 116 imports 通过。没有从开发 WIP 工作区直接打包。

## 原件和校验

原件在 `.cache/windows-closure-20261209/private-package-9ed1/`：

| 原件 | 字节数 | SHA256 |
| --- | ---: | --- |
| `MaiChat-win64-v5.0.6-20261209-9ed1ece5.zip` | 237596347 | `945aca4b5a3d24a396fdd92737696ba369384543bdc83366d4b69f545d388110` |
| `MaiChat-win64/maichat.exe` | 191730688 | `facaf140bbe50771debbc570b47b79e5987bdc262009c406f8d9a4352c86b54e` |

正式 `package-windows.ps1` 在事先核对绝对边界、确认 staging 不存在的新目录运行，
退出 0。ZIP CRC 通过，实际解压与 staging 的 84 个文件 SHA256 全等。
版本号仍为 5.0.6，文件名和源码 hash 区分本私有检查点与公开版本。

## 两份目录的实际启动

分别对 staging 和 ZIP 实际解压目录运行 `--smoke`。各自使用全新
USERPROFILE/APPDATA/LOCALAPPDATA/TEMP，PATH 只有 Windows 和 System32，去除额外
插件路径；仅枚举该次真实 PID 的窗口。

| 目录 | PID | 退出码 | 秒 |
| --- | ---: | ---: | ---: |
| staging | 11752 | 0 | 1.70 |
| ZIP 解压 | 62284 | 0 | 1.41 |

两份都实际显示本程序 MaiChat 登录窗口，没有所属 PID 的 `#32770` 系统错误框。
此项不登录、不调用真实模型，也不能代替真实账号的闲置场景验收。

源码测试及失败轨迹分别记录于凭据恢复、文件引用和 IM startup/private I/O 的同期
诊断文档。没有将之前的增量覆盖测试冒称为本轮 clean 消费者重新执行全部测试。

没有替换、停止或重启当前正常 App；没有上传、发布或覆盖公开 506 资产；Mac/a985
与待用户确认的原生 GUI 边界未动。该包只作为可审核原件，不声称已修复用户现场。
`consumer-pin*.json`、原覆盖备份、package.log、两个 smoke 日志及完整 SHA inventory
保留于相同缓存目录。

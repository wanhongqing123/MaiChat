# Android301 正常包与保数据更新回执

2026-12-09，Windows 构建，PKD130 / Android15 / ARM64 实际安装读回。
产品源码为 `d206d4b7cd6d9f7dd7a01632590b76073150a4a5`；公开506资产不变。

## 构建与审计

正常 Debug 包沿用现有签名，applicationId=`com.kongshang.maichat`、versionCode=301、
versionName=4.0.4、USE_LOCAL_UI_AUTH=false。构建退出0；冻结的 BuildConfig502B，
SHA-256 `f86e10efb04769371388300e451363e946a947f78ba671a2216212fe7956425b`。
构建临时使用 canonical builtin-files，随后原 paused Skill 字节与 mtime 均恢复。

| 原件 | 字节数 | SHA-256 |
| --- | ---: | --- |
| `MaiChat-android-301-d206d4b7.apk` | 1692108884 | `4c49522b85136ab6e50e03f3d5cc3c707ddc9b506ef9b47b06ae37fbe8dae0e0` |

本机原件和 JSON 回执位于 `.cache/android-shared-markdown-history-20261208/`。
独立静态审计实际退出0，27/27检查通过、blockers为空：正常包及版本、签名、冻结配置、
41份原生库、6份模型、两ABI内6份canonical技能完整原文、全部ZIP CRC与资源一致性、
无Qt/测试DEX及instrumentation manifest均核齐。签名 SHA-256：
`87704a9ff5f7394186ca146b6303485abdc8fc594a4f8d2da9aaddc87ea00ea5`，与正常300精等。

业务源码与已验 fixed isolated 包逐项核对；只有7个新类首行“cache candidate”注释更新为
正式用途说明，旧字节备份/hash、首LF之后完整字节与行数一致性均独立核验，不接受任意源码差异。
安装缓存脚本仅调整静态审计 JSON 的 SHA 字段读取位置；原稿与逐字节兼容证明保留。

## 实际安装和运行身份

仅执行 `adb install -r`，随后启动正常 MainActivity。没有卸载或清除数据。

| 项目 | 安装前 | 安装后 |
| --- | --- | --- |
| versionCode | 300 | 301 |
| APK SHA | `417294f7…` | `4c49522b…`，精等上述原件 |
| UID | 10043 | 10043 |
| dataDir | `/data/user/0/com.kongshang.maichat` | 相同 |

安装/启动脚本退出0，71.08秒；正常 MainActivity 启动成功，两次 PID 读回均为3369。
`normal-301-installed.json` 保存完整source/APK/before/after及运行读回，不以版本号代替安装原件核对。
正常账号、聊天、剪贴板和界面截图均未读取，未触发真实模型或工具任务。

## 已验功能和边界

- 相同产品代码实际 JVM14类84/0；所选完整业务原生16/0，包括共用Markdown、链接、工具卡、
  retry tail及私聊/群聊/Creator分页。焦点分页原56px漂移变为0px，同时保留实际焦点对象和选区。
- Creator 实际 MediaStore保存3/0，PNG/MP4原字节、typed MIME、pending0与精确自有URI清理均有回执。
- 独立被动布局、显式定位、新选区、无障碍显露控制已通过；额外键盘模拟事件送达仍属独立检查边界，
  没有纳入该产品提交或伪报全部通过。
- 这些原生操作来自 owned isolated 测试窗口；正常包与其原生库/模型/资源及业务源码已核对。
  本次正常安装仅验证原件、版本、UID/dataDir和进程，不宣称客户账号端到端、真实网络恢复、
  系统图库UI、分享接收方、全部媒体解码或后台/旋转生命周期均已验收。

Mac a985原件、用户Mac进程和待答复GUI确认保持原边界；本回执没有公开发布或覆盖任何506资产。

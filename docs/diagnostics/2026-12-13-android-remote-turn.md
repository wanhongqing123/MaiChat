# Android 远端会话重开后的轮次判断

2026-12-13，Windows 11，Android 源码 f4ae5d1807ff70d2520b36bc87de6b8c14624ec7，父提交 6ccbdd3ab。仅合入 [跨设备配对验证](2026-12-13-windows-android-cross-device.md) 中的 Android 部分。未改 Qt、服务、版本或设备数据。

## 复现与修正

结束桌面第一轮，Android 重开历史，再收到第二轮带审批的活动消息及稍后到达的旧目录。预期第二轮显示审批和停止控件，第一轮的迟到历史不能结束第二轮。原代码把桌面 cx 显示游标与执行轮次 ID 作字典序比较，导致第二轮被当成已结束。

显示 ID 仍用于排序和翻页。确认已结束轮次和比较迟到历史时，改用消息携带的 turnId。缺失或为空时，旧桌面 cx 游标不能充当执行轮次，传统 MaiAgent 消息保留原 ID 回退。单独测试了缺失值、JSON null、同轮、下一轮及历史迟到。控制器回归还检查旧目录到达后第二轮 ID 和审批 ID 保持不变。

## 验证

- 原产品代码下，分页和控制器两个新增用例均按预期失败。正式修正后直接使用项目默认 testDebugUnitTest，未加载上轮临时测试源码或 Gradle 注入脚本。远端同步 25、分页 14、轮次 1、提交 10、发送队列 17、工具详情 15、分片 5，共 87 项通过，无跳过。原抽屉图片与问答失败不在这 7 组内，未声称已修复。
- 从上述源码构建隔离 Debug APK 及 AndroidTest APK 成功。aapt 核对 com.kongshang.maichat.isolated 4.0.4/304，APK SHA256 为 e19cde668ac81447bde911af088ebc8356ba2201f57f87d02b63a7663b08b040。verify-mobile-engine.py 确认两个 ABI 均有 MaiAgent 和账号工具，无本机 Codex 运行库。
- 日志在本机 .cache/android-video-scrub-20261201，标识 android-main-turn-red-1213、android-main-turn-green-1213、android-sync-turn-304-1213。未安装、未启动用户客户端、未发布。桌面目录回执及逐条 turnId 在本轮基线仍待另行合入，未将此前隔离配对数据作为本次正式双端实测。

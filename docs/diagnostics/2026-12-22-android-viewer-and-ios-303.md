# Android WebRTC 控制端合入和 iPhone 303 版核对

2026 年 12 月 22 日，北京时间。Android 通过收到的单提交补丁和邮件元数据，在独立索引中以 `635b4d53b` 为父还原出完整提交 `cbf915af9ea84507b46cf0b64811d4986a0fab9f`。本地已有 Windows 云盘复测记录 `3d62338ec`，用 `7999fab71` 合并，核对 Android 文件内容与对方提交没有差异。没有修改已发布的 Windows 和 Mac 资产。

## Android

- 目标为从聊天入口选择可共享的在线电脑，待目标明确同意后才请求临时中继，在一条接收视频轨上查看画面。沿用 MaiIM 登录连接，校验双方安装标识、会话和登录，协商要求仅中继。指针通道 2 无序且不重传，输入通道 3 可靠有序。退出、换登录或断开后旧会话不能继续发送。
- 预编译依赖 `io.github.webrtc-sdk:android:150.7871.10`。Mac Gradle 缓存起初缺 AAR，在线获取中断。使用 Maven Central 原坐标取得 POM、AAR 和校验信息，AAR 长度 49295056，SHA-256 为 `a7fce0bd117e52e7dcf5f89a8a706ff4b7c03fb54f496fb404a03f87b215e343`。检查两个目标 ABI 的 libjingle_peerconnection_so.so。用临时 Gradle 初始化脚本只为该依赖提供离线副本，不改仓库依赖来源。
- Release Java、外部 DEX、应用 DEX 合并通过。首次用 Release 执行全部 JVM 测试时，142 个用例因正式构建禁止测试端点而失败。没有改动正式构建的保护。Debug 全量 951 项中 950 项通过、1 项跳过。另跑 Release 的中继策略、输入协议、MaiIM、分片及登录等定向测试 19 项全部通过。
- 协作者报告独立测试应用的安装请求超时，回查没有安装。尚未验证 Android 真机首帧、触摸映射、授权和停止释放，不将该提交作为已通过真机验收的 Android 发布件。

## iOS

- 配对 iPhone 14 Pro Max 上的 MaiChat 为 7.1.4（302）。7.1.5 是桌面标签，本次 Android 改动不进入 iOS。用当前 iOS 工程和原有 device-derived 目录构建 arm64 Release，沿用 iOS 版本号 7.1.4，单次构建号递增到 303。
- 主程序 SHA-256 为 `3292d1078259a7f438152eb6371ced60901e06d66aefb891a55c23d11ffa70af`。深度严格签名验证通过。同包名 com.kongshang.maichat 覆盖安装，设备回读 7.1.4（303），启动及复查进程号 70633。未卸载原应用、未发出真实远控邀请，也未将开发签名包上传。

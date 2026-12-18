# MaiChat 7.0.1 iPhone 原位升级

北京时间 2026-12-18 16:01，iPhone 14 Pro Max 原有 MaiChat 4.0.4（280）。目标为保留原应用数据，更新并启动 7.0.1（285）。

使用标签 `v7.0.1` 对应提交 `c3c34dbed` 构建的本机 Apple Development 签名 Release 应用，包名 `com.kongshang.maichat`。安装前通过严格深度验签，确认描述文件覆盖该设备且未过期。主可执行文件 SHA-256 为 `e06bd0476d8d4d0386859c53671280c53124c997ac196e623c68e06c3aee9b0d`。

通过 devicectl 原位安装，未卸载或清除数据。设备回读确认 7.0.1（285）。启动成功，两次查询均看到 MaiChat.app/MaiChat 进程 PID 58947。未读取用户聊天记录，未测试真实账号收发或跨端操作。

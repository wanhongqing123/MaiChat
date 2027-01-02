# 工作站命令审批的 Windows 和 Android 合成验收

2027-01-02 北京时间 23:36 至 23:56。产品提交 `06baee137189f55af0d6e89a3694b668ce9db39c`，基于 `ce9416c3e`。原生 MaiIM 使用 `031e6cdb7` 的控制帧约定。此次只改 Android、共用 Qt 及相应测试。

## 操作和预期

1. 打开已授权设备的工作站会话。用合成收件箱投递另一台手机的 input，再让同一电脑在原会话返回审批 progress。外层 replyTo 指向 input，内部 turnId 故意取不同值。
2. 查看含换行、缩进、尖括号和百分号的原命令、目录与说明。选“允许一次”后再次点旧按钮，只有一次回传，草稿和聊天记录不变。
3. 同一条进度关闭第一次审批并带来下一条，选择“拒绝”。再模拟其他设备处理、旧帧迟到、任务终止、失效授权和离线点击。关闭后的按钮不得重新出现。
4. 仅明确失败后可以手动重试。送达不确定时保留等待状态，由工作站关闭或超时失效。

## 原因和修正

原先 Android StudioInbox 和 Qt StudioSessions 只设置等待阶段。旧版页面合成测试分别在寻找命令和允许按钮时失败。现在卡片跟随原输入和有效授权，使用 UUID 标记已关闭的审批。仅原生 MaiIM 有效授权可回传，审批不作为聊天输入提交，不入离线发送队列。创建消息后再次检查 target_grant。合成网络边界核对九字段 approval_decision、地址、原输入 ID、审批 ID、动作及无附件。

## 验收证据

- Windows 11 x64，Qt 6.12 Release，MSVC。隔离 Windows 桌面的 main_window_layout_test 运行 studioApprovalDecision、studioApprovalLifetime 及历史、附件、原生通道、草稿、输入栏等回归。100%、150%、225% 各 15 项通过，均含初始化和清理，无跳过。已核看卡片截图。首次按钮替换时测试访问了尚未显示的按钮，改为同一审批原位更新控件、跨审批重建按钮后复验通过。
- 本地打包目录与 ZIP 实际解压目录逐文件比对 137 项。系统 PATH 隔离运行 --smoke，PID 13320 和 61364 均以 0 退出，加载各自目录下的 WebRTC，无缺 DLL 弹窗。包内 maichat.exe SHA-256 为 `7f099bb197a2f3d4fe7530e3313de46c92e082c48b51845db49edb47728ac59e`。仅本地验收，沿用仓库版本号。
- Android Release Java 和 Debug AndroidTest Java 编译通过。Robolectric API 34，400 × 800，原生图形。StudioChannelTest 23 项、StudioInboxTest 26 项、StudioSdkTest 1 项全部通过，已核看 StudioDialog 截图。模拟设备回答目录请求后，列表超时不再干扰迟到帧的阶段断言。
- StudioApprovalInstrumentedTest 在独立 Windows 宿主 JVM 加载同源 MaiIMJni.cpp 和 MaiIM.cpp，保留测试方法并使用 Robolectric 运行器。原授权仅一次 POST，替换授权没有 POST，1 项通过。首次动态链接的测试 DLL 在 JBR 17 自带 msvcp140 14.29 内异常，改用静态运行库构建测试 DLL。混跑 JNI 与页面测试曾有一次原授权失败，分进程复验通过，未改产品运行库配置。

未连接真实工作站、使用真实账号或执行卡片命令。未进行移动设备安装、实机跨端联调、服务部署或发布。Mac 和 iOS 由对应平台单独验证。

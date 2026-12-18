# MaiIM 查看端本地记录与实时转发验收

北京时间 2026-12-18 11:38 至 12:03，基线 `d7aa3edd0`，实现 `4883d1ca1`。任务为 iPhone 打开 Mac 的 Session 后只记录本机实际收到的内容，切换、重开、上翻都不向服务端索取旧消息。

## 复现与修改

旧流程中桌面、Codex、Android、iOS 在登记后回填历史页，服务器存储消息并维护版本。查看端根据版本执行 `room.sync`。原压力测试丢包 50% 和 60% 时，32 次并发停止实验没有一次在 QUIC 上读完整页。

新版使用 `room.follow` 订阅当前状态和后续事件，`room.live` 只向同账号已订阅当前会话的有效连接转发。服务器不保存实时聊天历史。保留任务投递和去重所需的临时信封、执行回执、控制目标和图片授权，确认后移除输入正文。三套平台适配均停止批量发旧页。四端共用 MaiSessionTimeline，在本机 SQLite 按消息 ID 更新和翻页。目录和连接鉴权仍需要联网，离线期间未收到的消息不补发。旧记录没有删除或迁移。旧协议兼容接口只供尚未切换的连接使用。

## 本地验证

1. 按服务 README 的构建命令准备测试客户端和网关。运行 `node services/auth/bench/maiim-transport.js "$OUT/maiim-quic-client-test" "$OUT/maiim-quic-gateway"`。先发送一条旧消息，手机首开为空。订阅后发送新消息，本地读取、切换 WSS 读回均成功。服务历史接口调用、历史正文行、变更行和旧广播信封均为零。20 个输入及一次重复提交仅投递 20 个，已确认信封没有输入正文。
2. 同一命令追加 `50 121801 stop`，分别使用 50 和 60 两个百分比、121801 至 121804 四个种子。8 次本机读取成功，停止收到回执分别为 3/4 和 2/4。只对手机的 UDP 链路注入随机丢包，未模拟公网时延。取消历史同步没有解决控制消息本身丢包。
3. `python3 MaiChat/SessionSync/tests/run_routed_socket_test.py` 通过。覆盖 40 次选择无历史请求、翻页、后台更新、重复 ID、删除、冷启动、账号隔离及 WSS 域名与路由。空状态帧引发的 JSON 空值异常已复现并修复。服务端 `node --test` 共 283 项通过。
4. iPhone 14 Pro Max 模拟器，iOS 26.5，运行本机 `session-sync-ui-fixture.js` 及 `AIAssistantUITests/testMaiIMInputsPipelineWhileOwnerBusyAndReceiptHeld`。录屏显示第一次进入未出现模拟 Mac 的旧行，连续发送 A、B、A 后三行各出现一次。首轮重启时旧登录 ID 无法恢复本机记录，改为认证账号和安装标识分区。重跑退出并重新启动，三行仍在，历史请求为零，应用与构建的 Debug 动态库 SHA-256 均为 `03dd6b37c39f96e6bb206cce53c1a00382d15b894b72187b90f72751083a1581`。临时账号仍有腾讯 IM 70402 提示，未测试好友业务。
5. Mac Release 构建目录应用隔离 HOME 执行 `--smoke`，PID 16040，退出 0，SHA-256 为 `7960e65c00032dacbf131eb4ef8289e82d2edaa3822db51bad896bfebadeef3f`。Qt 通道 5 项通过。宿主套件 113 项通过，1 项图片 TLS 需独立环境而跳过，10 项 RemoteAgentPanel 历史、文本选择及工具布局断言失败。用同一构建命令与基线源文件重建，包括原始协调器和测试，保留自动生成元对象所需的用例名，10 项均同样失败。变更相关的禁止回填、只发布实时 ID、子任务回答、状态帧大小及乱序确认用例通过。
6. Android 隔离 Debug APK、测试 APK 与 armeabi-v7a 原生构建通过，352 项定向单元及 Robolectric 用例通过。未做 Android 设备、Windows、iOS 真机、真实公网联调。没有推送或部署。验收完成后清理本次创建的模拟器、录屏、临时二进制和日志。

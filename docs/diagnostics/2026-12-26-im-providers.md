# 公共消息接口、Session 扩展与投递状态

2026-12-26，上海时间，macOS arm64。暂停发版时的基线为 `ca32d69a2`，本地试验为 `51713ce86`。对应[类图](../design/maiim-client-classes.svg)与[四种场景](../design/2026-12-26-unified-im.md)。未将试验代码部署到线上或加入现有草稿。

## 现场与预期

1. 在聊天输入区创建一条文字，发送时才指定好友或群。旧版 MaiIM::Client 的三参数创建函数只构造工作站输入。对照腾讯 C++ 头文件和旧版调用，普通文字创建不应要求 Session 地址。试验使用 MessageManager 和独立的 SessionTransport。
2. 通过普通输入框向同一联系人发送，分别注入原客户端与本地 MaiIM POST。两次服务回调只能提交一次终态。自研消息先持久化才确认。按操作 ID 重投、错发件人、其他登录代次和其他群成员分别验证。
3. 在 Qt 工作站用例中先暂存宿主回执及结果，再向发送端返回 503。旧断言记录为 Failed，期望 Pending。原因是网络错误被压成 bool，随后写成发送失败。本版区分最终提交结果未知和明确拒绝，等待下一次接收更新原行。恢复事件后检查只发出一次、未走另一适配器。

## 复测

- 21:40 左右完成原桌面基线回归。21:45 前后建立了 v7.1.14 标签和草稿。用户暂停后停止所有上传，保留草稿。旧的 iOS 7.1.4 (344) 与本地签名镜像均早于本次公共层提交。镜像没有提交公证，不能拿它验收本次改造。
- 21:59 至 22:19 复用 mac-local-history-20261209/build。麦作.app 的 --smoke 退出 0，RemoteIMApplicationTest 87 项、TimSdkRemoteIMClientTest 54 项、MainWindowLayoutTest 工作站定向 4 项通过，含初始化清理。工作站 503 故障用例由失败转为通过。测试使用受控回调及临时 SQLite，未登录真实腾讯账号。开发机链接器对部分 Homebrew 库的最低系统版本有警告，仅验证本机运行。
- 桌面 Session 通道 6 项，宿主 124 项通过。宿主默认跳过的 TLS 图片用例由 run_session_image_local_tls.py 单独执行通过。路由、证书拒绝、断线及历史用例通过。
- CTest 验证独立 SDK 3 项和 SessionIM 4 项。发行脚本离线 11 项。C11 与 C++17 消费程序针对安装目录独立编译、链接、运行，Mac arm64 模拟包校验通过。分发 SDK 和业务扩展使用不同构建目标。
- Node 本地 6 组 39 项通过，包含 maiim-chat、maiim-delivery、maiim-process、maiim-session、studio、session-sync-service。自研普通聊天在测试配置下运行，不包含生产群权限、媒体附件或已读同步。
- iOS 本地 generic/platform=iOS，Release 345，CODE_SIGNING_ALLOWED=NO，22:18 编译成功。未将试验版本签名、安装或发布。Windows 和 Android 未在这台机器上验证本次提交。

## 仍需验证

跨账号授权与持久认领没有接入线上。接收者默认不执行。模拟的两通道策略验证不代表真实 A、B 两个账号在两套 SDK 间切换后已能执行同一 Session。普通 IM 试验默认关闭，真实腾讯、工作站 OSS、真机组网和正式群成员权限仍需独立验收。暂停发布的基线保存在本地 release-7.1.14 缓存，供对照原包摘要和检查草稿差异。后续重新冻结前不可沿用原包。

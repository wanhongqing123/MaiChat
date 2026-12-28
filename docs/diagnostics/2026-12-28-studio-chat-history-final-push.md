# 工作站七天历史、附件空配文与最终回复通知

2026-12-28 北京时间 19:56 至 20:33。本地 main 起点 57253d824，原生 SDK b4761bc6f，主要实现 f0131d744，合并 Windows 提交 004a4d888 和 ca3bbacfa 后为 e814a292a，服务修正和通知路由测试 67151af96。MaiStudio 收件端核对 f006e5d6a。所有数据使用隔离夹具，未接生产账号。

## 现场与定位

1. Mac 和 Windows 先退出 MaiChat，在 iPhone 对工作站发语音，产生中间段落和最终答复。另一台电脑在一小时后登录，应能播放语音、阅读原会话、重登不重复，也不能执行旧任务。
2. 旧服务按发送时的有效登录生成展示副本，晚登录无此副本。只读接口只返回 desktop- 公开正文。新用例 late owner login 在修改前预期 3 条实际 0 条，修改后取得原始语音元数据、按序拼接的中间段落及最终答复。验证错误账号、旧授权重扫、撤销、缺少原输入、先终态后分片、断线续期、分页和七天到期。
3. 工作站旧提醒包含审批、问题、错误和附件，电脑本地主动答复只入历史。创作中心把每条不再更新的助理正文当作通知候选。目标是仅最终回复推送，其余照常展示、不会因补读再推。普通好友聊天未改。

## 实现与边界

- 通过原账号 history 请求选择 chat_version 1，按实际接受输入时的原设备、IM 身份、授权、会话和轮次校验，和实时投递分开。客户端合并展示，既不加入任务索引也不确认别的设备的投递。超时不延长执行期，已过期的旧消息无法补录。
- 仅验证通过的本人附件输入允许空串。云端附件元数据按轮次截止时间保留，下载需原账号及可证明的授权来源，私有存储生命周期需覆盖七天和上传等待。命令摘要可离线读。新命令沿用 detail 请求短时补取并留存实际回包，超时、无能力、限流、未返回和已截断部分无法还原。只有原授权实时有效才提供详情。电脑本地任务仍仅回传公开正文。
- 工作站普通 result 沿用既有通知。电脑主动答复仅保留不含正文的提醒记录，长答复校验终态和分片。创作中心按轮次把可见文字与 completed 终态关联，服务和本地通知共用最终回复标志，缺明确终态时不提醒。历史与重试不重新触发。推送载荷不含原文。多进程测试首次暴露新表未列入账本，补入固定表清单后重跑通过。

## 本机验证

- services/auth 下 node --test，418 通过，无失败和跳过。含回环 WebSocket、模拟 APNs 提供方、会话和工作站通知、授权隔离以及多进程切换。指定 STUDIO_CHAT_SAMPLE 为临时文件运行 studio.test.js 生成合成的晚登录回包，同一文件用于下列三端。
- iOS 的 scripts/test-studio-inbox.sh 默认和带样本均通过。检查空配文、原文不改、收发归属、历史未读、原声时长、通知路由与撤销。iOS 26.5 模拟器用 MaiChat Debug 跑 testStudioComposerFromContactsOwnsBottomEdge、testStudioNotificationOpensOnlyItsRoom、testSessionPushRegistrationFollowsAuthorizationTokenAndMute，3/3 通过，已查看录屏。真机版 7.1.4（375）构建、签名及 codesign 校验通过，保留在 .cache/studio-7d-1228/phone/signed375/MaiChat.app 供后续安装，主程序 SHA-256 为 4fb1e622d743ca4a744112721f802a14c74c2b8893a1b65d4bb24f41bfd684bc。未替换手机上的 372。
- macOS arm64 Qt 6.12.0 隔离运行 main_window_layout_test 的 studioAttachmentOnlyInput、studioChatHistory、studioPublicHistory、studioDirectoryFromServer、studioSessionsUseOrdinaryComposer、studioMaiIMUsesInstalledRouteAndAck，含初始化清理 8/8。重编 bin/麦作.app 7.1.18 后 --smoke 退出 0。SDK CTest 4/4，MaiSessionReplicaTest 冷重开、重放及最终提醒通过。
- Android 使用 JDK 17、离线 Gradle testDebugUnitTest 和本地 studio-local.js 19111 回环，Studio、工具详情及远端工具共 63/63。Windows 同事独立验证的是空配文变更，未在 Windows 原生环境验证本次历史与通知。未在 Android 设备验证此次合并版本。
- MaiStudio f006e5d6a 在临时目录链接本次 Mac 实际编译的 SDK，npm test 指定 maiim.test.ts、attachments.test.ts、voice.test.ts，26/26 通过。没有实际向公网 APNs 或私有对象存储发请求，未做真机跨网下载和播放、部署、安装或发布。

## 20:38 真机覆盖安装

按用户后续要求，使用上述 375 签名包。安装前 codesign 深度严格校验通过，主程序 SHA-256 与记录一致。devicectl 在唯一已配对的物理 iPhone 14 Pro Max（iOS 27.2）回读原版 7.1.4（372），原位安装 7.1.4（375），未卸载或清理应用数据。启动四秒后确认 MaiChat.app/MaiChat 进程 PID 2947，版本再次回读为 375。此次只核对安装和启动，未部署服务、未测试生产推送或云端补收。

## 20:42 生产切换

用户另行要求部署。预期是同账号新登录端可补读本次上线后工作站的七天历史，创作中心及工作站只提醒最终回复。以 2fd7f5b9f 的 services/auth 树 8844a64798fb4b9aa6f85cd7824333010e819c0b 构建，线上原 d5b7fc7ba 两目录的 88 个文件全部与基线匹配。新目录 services-20261228-2fd7f5b9f，复用原依赖、QUIC 网关、数据库和服务配置。未更改普通 IM、存储权限或 APNs 环境。

- 两库在主机内独立备份，两轮副本演练核对既有 32 和 36 张表的记录数、完整性、外键，新建 maiim_final。切换前重新做一致性备份并校验，两次检查无未确认在途命令。保留原部署目录和同名 pre-switch 备份以便回退，演练副本已清理。
- 北京时间 20:42:41 账号服务启动，20:42:43 会话服务启动，20:42:44 通过健康检查、进程路径、清单和新增字段及索引核验。20:44:25 复查两服务 active，异常重启计数均 0，两个数据库完整性和外键正常。HTTPS 公网 history 和 download 未授权请求均返回 401。
- 以线上实际模块、独立内存数据库、模拟存储和模拟推送验证空配文语音、乱序外的正常中间及最终回复、超过一小时后新登录补收、下载授权、撤销隔离和仅一次最终提醒。未调用真实用户登录、读取消息或投递真实通知。
- APNs 保持 sandbox，匹配手机 375 的 development 签名。OSS 管理命令缺少已配置的读取环境，未更改桶策略，也未确认原件七天物理留存。未验证真实 APNs 到达和跨设备七天后原件播放。旧版 MaiStudio 接收空配文还需同步更新接收程序及 SDK。

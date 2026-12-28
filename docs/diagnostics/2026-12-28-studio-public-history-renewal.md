# MaiStudio 保持登录与账号只读回复

2026-12-28，上海时间 15:17 起，macOS 27.2 arm64。本机 main 基线 `643a2faef`。账号和消息服务使用两个隔离的内存库，测试仅访问回环地址。

## 操作和预期

1. 工作站按 MaiIM v1 扫码，选择保持登录。短令牌到期前续期一次，断网超过一小时后再续一次。原账号、安装、IM 身份和授权代次应保持不变。新扫码、手机撤销、退出或账号停用后，旧凭据应失效。
2. 不发送手机输入。电脑端产生两个公开回复，按下标 5、4、4、0、2、1、3、6 投递七帧样本。先到长终态，随后重复一片。手机、独立桌面登录、手机再次读取，均应只看到两轮四段正文，不出现本地输入、工具、终态标记或额外未读。普通不匹配的回复继续等待原输入。
3. 推进测试时钟超过一小时，手机重新登录，工作站名录应为空，公开正文应可见。同代恢复后仍可读。撤销、换代、原签发时间不符、另一账号或满七天均不可读。
4. 手机从好友列表进入对应工作站，打开会话，再重启。选择「退出这台电脑的 MaiStudio」，先取消，后确认退出。回查登录列表应已移除该代。

## 定位和修改

原扫码只发放一小时令牌。原消息队列取授权期限和一小时上限的较小值，普通回执、进度依赖输入。续期和公开历史各两项最小测试在改动前失败。直接延长任务队列会混淆读取、执行和工具权限。

- `32a1c6347` 在账号服务支持选择保持登录，续期凭据只存摘要。短令牌轮换，保留原授权。扫码重发会产生新代次。手机管理列表包含已断网的保持登录设备。
- `115a0ad72`、`9ce16dcad` 在消息服务验证 v1 桌面公开回复并组装正文。按首次收件时间留存七天。账号服务逐次核验来源、最后签发的时间和撤销状态。客户端只能读取原设备、IM 身份和原 grant 对应的正文。执行队列、工具详情、附件、推送和普通 ACK 都不消费这些行。无旧数据回填。
- `3dedf2ab9`、`8afb43e90`、`a32d23802` 接入 Qt、iOS、Android 账号登录后的读取、分页和展示。公开行保存在登录期内存里。Android 批准扫码增加 MaiIM 版本协商，离线目录标题不激活任务。iOS 首轮确认浮层没有独立取消按钮，改用带取消和退出两个按钮的警告框后复测通过。

## 隔离复测

在仓库根目录运行下列命令。可选的 STUDIO_PUBLIC_FIXTURE 指向发送端合成的 packets、expected 测试文件。STUDIO_PUBLIC_PAGE 指向隔离服务给账号返回的 history JSON 加扁平 expected 数组。未指定时使用测试内置数据。两种外部样本均未入库。

```sh
(cd services/auth && node --test studio*.test.js service.test.js server.test.js maiim-process.test.js maiim-delivery.test.js session-sync*.test.js)
bash MaiChat/ios/MaiChat/scripts/test-studio-inbox.sh
cmake --build "$MAC_BUILD" --target main_window_layout_test -j5
QT_QPA_PLATFORM=offscreen "$MAC_BUILD/bin/main_window_layout_test" studioPublicHistory studioDirectoryFromServer studioSessionsUseOrdinaryComposer studioMaiIMUsesInstalledRouteAndAck
QT_QPA_PLATFORM=cocoa "$MAC_BUILD/bin/main_window_layout_test" studioPublicHistory
```

- Node 22.19.0 通过 147 项。含双登录 HTTP、七天边界、分页跨片、未核验过期、同代续期、换代、停用与撤销。模拟时间只在服务测试推进。
- Qt 6.12.0 arm64，复用仓库下 `.cache/mac-local-history-20261209/build`，隔离 HOME 和 CFFIXED_USER_HOME。离屏四个业务用例及初始化清理 6/6。Cocoa 以 Mac 实包回包执行收件用例及初始化清理 3/3，正文逐段相等。随后在同一构建树执行 `cmake --build "$MAC_BUILD" --target maichat -j6`，本地麦作 7.1.16 的 `--smoke` 退出码 0。链接器提示部分 Homebrew 动态库的构建系统版本高于部署目标 14.4，仅验证本机 27.2。前后运行中的麦作均位于 /Applications/MaiChat.app。
- Xcode 27.1，MaiChat Debug 7.1.4 (302)，Swift 收件箱用默认样本和 Mac 实包回包均通过。临时 iPhone 16 Pro 模拟器 iOS 26.5 独立运行 `MaiChatUITests/DesktopLoginUITests/testStudioPublicRepliesAndRevoke`，1/1 通过。用 `node services/auth/studio-local.js 19283` 并给测试运行器设置 `MAICHAT_STUDIO_TEST_PORT=19283`，复用 `.cache/ios-current`。检查录屏确认进入、重开、取消和退出。界面测试使用回环短答，长文逐字比对由收件箱测试完成。
- Android 7.1.6 (312)，本机 OpenJDK 17.0.20.1、Gradle 7.5.1。Android Studio 自带 JBR 在 JDK 镜像转换失败，使用已安装的 OpenJDK 17 后构建成功。另在本机启动 `node services/auth/studio-local.js 19111`，在 `MaiChat/android/MaiChat` 执行 `MAICHAT_STUDIO_LOOPBACK=1 bash gradlew --offline --rerun-tasks --max-workers=4 :app:testDebugUnitTest --tests 'com.kongshang.maichat.Studio*'`。31/31，含实际 Mac 回包、回环扫码和 Robolectric 离线界面。检查截图确认有标题、正文、离线说明，无发送框。

没有替换已安装应用，没有在 Windows、Android 系统模拟器或手机真机上运行，没有部署、发布或推送。未做公网、真实账号、真实七天等待和系统钥匙串验证。保留复用构建目录，清理本次临时模拟器、回环服务、测试副本和录屏。

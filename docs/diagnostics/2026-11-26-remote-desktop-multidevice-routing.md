# 同账号多端在线时远程桌面入口路由歧义

2026-11-26，macOS，本地源码 `1c5ad48f6cbb8eceb2050a918c430727fa140c8b`；只读 fetch 得到主线 `be9711aeac49e2be0c1c2f37069cc910ff90fc90`。本轮涉及的远控协议、状态机和入口逻辑在两者中相同，未更新或覆盖工作区。用户提供聊天右上角远程按钮截图，说明同一账号在 iOS、Windows、Mac 同时登录时有问题；具体现场症状与实际消息投递范围尚待用户补充。

以下根因与 RED 为首次只读阶段记录，实施与当前验证边界见末节。

## 操作与预期

对端同一账号有 iOS、Windows、Mac 在线，从当前聊天点击远程按钮。预期明确选择目标电脑，只有该目标处理邀请，其他同账号设备的拒绝/接受/停止不能改变此连接。

## 源码证据

- `MainWindow::requestRemoteDesktop` 仅取 `selectedPeerId()`，直接调用 `requestView(peerId, password)`，没有目标设备选择。
- `RemoteDesktopSignals::Signal` 仅有会话、房间、授权证明、原因等字段，无发送/目标设备身份；控制器发送由 IM `sendMachineText(peerId, text)` 承接。
- iOS `RemoteDesktopSession.applyIncomingSignal` 收到 invite 后回复“iOS 暂不支持共享本机屏幕”，沿用同一个 sessionID。控制端等待阶段收到该账号同会话 reject 会进入 Failed，随后电脑 accept 不能将 Failed 改为 Connecting。
- 桌面被控策略只看本机状态、模式和授权结果。若 IM 将邀请投递给两个同账号桌面，两个空闲 Attended 策略都会要求确认；无目标身份可让其中一个识别自己并非所选目标。
- TRTC `roomParams` 使用账号 `localUserId`。若同账号多个实例进入同一房间，参与者身份也不区分设备；本轮未连接真实 TRTC，未对踢下线现象作实测结论。

## 受控复现

私有工程 `/private/tmp/maichat-remote-multidevice-20261126`，直接重编主仓库四个普通生产源：RemoteDesktopSession、RemoteDesktopSignal、RemoteDesktopAuth、CaptureGeometry。四源逐 bytes 与 fetched main 精等，使用现有 Qt6.12 Core，不新增依赖。此前私有 release 源目录已不存在，最初准备复用旧控制器工程的尝试未进入编译/运行，不计产品 RED。

正常配置/编译0。`owned_route_repro` 明确 exit1，两项期望失败，原日志在 `red-confirmed.log`，哈希与范围在 `result.json`：

1. 同账号手机 reject 先到、电脑 accept 后到，真实 viewer 状态机最终 `Failed`，期望选中电脑能继续 `Connecting`。
2. 同邀请交给两个空闲桌面策略，要求确认的决策数为2，期望仅选中的1台。此项是纯策略调用，未发真实 IM 或显示两个真实确认窗。

## 修复边界

需要把“对账号发邀请”补成“发现可共享设备、选择目标、按设备定向邀请和回包”。设备身份必须贯穿 invite/accept/reject/stop/notice，非目标端静默忽略；不能只改首个回复优先或忽略所有拒绝，否则会掩盖真正的目标拒绝。能力区分 iOS 查看端与可共享桌面。媒体参与者身份与签名约束需随端点设计一起核对，不能直接更改 TRTC userId 而继续使用旧账号签名。旧端兼容与找不到设备的提示需明确，不能无提示回退为账号广播。

初始阶段完成源码定位与受控 RED，当时未修改生产逻辑，未进行三端实机消息投递、真实共享或远控验收。未连接真实 IM/TRTC/模型、未抓用户屏幕、未读用户数据库、未动现装、系统剪贴板或线上服务。截图来源端版本未知；本机安装目录 plist 为3.1.2，不据此推断截图运行版本。用户症状问题已发出，待回复后收敛实际回归步骤与跨端修复合同。


## 用户确认后的实施（2026-11-26）

用户确认先选目标电脑、其他端忽略；发现与连接协商都走现有 IM，并明确要求 iPhone 也能控制同账号 Win/Mac。工作区安全 FF 到 `be9711aeac49e2be0c1c2f37069cc910ff90fc90`，原未跟踪文件保留；本轮改动尚未提交、推送、部署或安装。

- v2 在 IM 上增加 discover/device 能力交换和 sourceDeviceId/targetDeviceId。发现有 nonce、账号及接收设备校验、5秒截止与取消/刷新失效、最多64条/按设备去重；旧版只消费未知帧，不回退到无设备的账号广播。
- Qt/iOS 入口先选“对方的电脑／我的电脑”，再显式选择可用目标；不预选最先回复，忙碌/未启用/无有效凭据设备不可选。关闭选择器不建房，切换范围拒收旧回包。
- invite、accept/reject、stop/notice 全程核对 IM 账号、两端设备与会话。授权模式、密码与允许远控开关保留；密码缓存与重试绑定具体设备。TRTC 图像和输入同样核对设备派生的媒体身份；与 IM 信令身份分开。
- 新增 Bearer 保护的 `POST /v1/remote-desktop/credential`，只为已认证账号+device_id 签专属媒体 UserSig；不接受任意账号/媒体 ID。使用既有签名器、既有有效期，不新增依赖/密钥/数据库 schema。账号服务不承载邀请、画面或输入。Qt 缓存只有一个正式媒体凭据路径，无 IM 账号签名兜底；缺失、错配或过期在邀请/入房前拒绝。
- Node/Qt/iOS 固定身份向量一致：owned_account + 0123456789abcdef0123456789abcdef → rd_0f41444bc8e51e0eef0dba30。官方 TRTC 约束与部署顺序见 services/auth/README.md。

## 当前验证

私有证据 `/private/tmp/maichat-remote-multidevice-20261126`：

| 范围 | 实际结果 |
| --- | --- |
| Qt 协议 | 16/0（含 setup/cleanup） |
| Qt 原会话状态机 | 21/0 |
| Qt 完整控制器/设备选择器/同号媒体身份/凭据失效 | 39/0；附“我的电脑”选择与旧回包失效定点通过 |
| Swift 真实生产协议 XCTest TU | 20/0，macOS XCTest runner；不是 iOS 真机验收 |
| 账号服务 service.test.js | 48/0，含新端点、账号隔离、签名身份/有效期与旧登录 |
| HTTP server.test.js | 14/0，本机回环 |
| iOS 普通 App | Simulator arm64 Debug 编译0；CLI 统一 deployment=16.0、ARCHS=arm64 以匹配现有移动构建器支持范围，无 Pods/最低系统元数据造假 |
| 桌面直接消费者 | MainWindow、DesktopAuthClient、main、视频 Dialog 普通编译参数 syntax 检查0；不是完整桌面链接/运行 |

首轮 iOS generic build 被旧 Pods deployment=8/12 与当前 Xcode 支持范围拦住；随后 generic 双架构被既有 OpenSSL 构建器的单架构限制拦住，均保留原日志，不计产品失败。用正常 arm64 Simulator 参数后普通 App 构建通过。Swift CLI XCTest 的工具链模块/runner 适配失败原日志保留，不计业务 RED；使用当前 Xcode XCTest 正常接口后20/0。

源码阶段的两个纯状态机 RED 用于揭示账号级歧义；底层状态机仍是设备无关的普通决策。实际修复在调用它之前的端点路由门禁；对应完整控制器用例已验证手机早拒、仅目标弹授权、错误设备 stop、同账号 IM 交换及不同媒体参与者，而不是靠放宽原状态机断言。

## 未完成与上线门禁

Mac 正常 App 配置被官方项目 build-qt.py 的“可用空间至少12GiB”检查拦住；现场可用不足1GiB，尚未通过完整 Mac App 链接/实际视频回归，不绕过磁盘保护、不清理其他项目。用户已收到至少腾出15GB的请求。

新增账号服务端点尚未上线；上线需要受控更新/短暂重启现有账号服务。源码/本地测试不代表线上已部署。Windows 原生构建、真实 IM 同号多端投递、实际 TRTC 同房、iOS真机与三端联调尚未完成。没有替换/停止现装，没有真实共享/远控输入、用户DB或用户屏幕读取，没有模型/SSH调用。


## 本地测试包交付补记（2026-11-26）

此前磁盘阻塞已解除：限定构建缓存/旧可重建包清理使实际空闲从1.12到9.65GiB；Qt脚本对源码/编译器/架构/安装前缀均匹配的Mac已配置增量lane采用6GiB门槛，冷构建与Windows仍12GiB。正常Qt configure/build/install与App依赖重编均已执行，不复制Ninja缓存或伪造stamp。

正常App构建exit0；本版控制器/真实选择器39/0，时间轴4/0。实际Cocoa视频四业务selector最终6/0、3.460s，覆盖初始窗口、持续按住时两次呈现帧、暂停保持、悬停不跳转与指针定位。原AppKit崩溃与1fps夹具失败日志保留；拖动时不弹原生tooltip，仅空闲悬停显示；动态25fps自有夹具保留150ms定位断言。不把原FAIL算通过，不声称全Core/UI/三端实机绿。

正常构建额外暴露并修复Core `MaiShellSessionManager.cpp` 中macOS宏调用前的`::`，以及普通非Qt宿主关闭stdin时的SIGPIPE（fd级F_SETNOSIGPIPE；独立真实新archive宿主修前-13、修后0）。桌面上下文UI移除不存在的outputTokens字段引用，输出未知不伪造0；正常Qt目标补真实选择器Widgets依赖。

本地预览包基于main be9711aeac49e2be0c1c2f37069cc910ff90fc90及未提交39件源码快照；source manifest SHA256 6a5f4fca88610120bfadd0e66c8428fef8ccfb695b26ffb9bcf31ceeb57867cc。普通构建启用MAICHAT_LOCAL_PREVIEW、真实IM客户端，独立bundleID/资料目录/INI设置，需要重新登录。未替换或启动用户现装，不读取用户DB/视频/屏幕，不安装、不发Release。后台新增设备媒体凭据接口尚未部署，手机/Win配套与真实跨端连通未验，不能以本包宣称完整同账号远控可用。

包内新编FFmpeg/codecs实际最低系统27.2，因此本地包如实声明macOS27.2+（Apple Silicon），未冒称14.4兼容；未改二进制最低系统load command。ad-hoc签名，未Apple公证。stage及实际ZIP解压文件/模式/符号链接精等，25个arm64镜像通过依赖审计；两副本裸PATH隔离smoke均0，实际ZIP PID4477/3.295s，Qt与Cocoa实际从包内加载，源码/build/Homebrew与真实用户资料被隔离。

最终ZIP234569106B，SHA256 72615768085210684e8cf488f7f78ba1d6146d82d928073254ac27790a9f70a2。桌面交付路径：`~/Desktop/MaiChat-本地测试-20261126/MaiChat-Mac-arm64-Test-20261126-6a5f4fca.zip`，同目录含说明/校验值。IM一次整包发送message5897实际回调failed，未声称附件送达、未重复排队。详细回执`/private/tmp/maichat-local-package-20261126/local-delivery-receipt.json`。本补记在包冻结之后追加，包内SOURCE-MANIFEST/文档代表冻结时快照，原ZIP字节未改。

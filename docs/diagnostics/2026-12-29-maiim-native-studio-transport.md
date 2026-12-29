# MaiIM 静态 SDK 和工作站原生连接

2026-12-29 北京时间，macOS arm64。基础提交 5677705af。用户指出工作站仍在执行 HTTPS 轮询，要求先修正 SDK，再用 UDP 构建 MaiStudio。

## 复现

把已发布的 7.1.19 Mac 和 Windows SDK 解压，核对校验文件及头文件。只包含抽象 SessionTransport，静态库缺少会话实现。Mac 单独包含 MaiIM.h 调用 maiimSessionCreate 编译失败。独立目标仅编译 MaiIM.cpp，应用内另行编译的 SessionClient 和 SessionBindings 未进入分发包。工作站的 Step 仍交给宿主执行 POST，旧版从未先尝试 QUIC。

## 修正

- eb0e597c8 使两种独立目标复用 MaiIM::Sessions，增加 C 和 C++ 入口、QUIC 编译检查、静态依赖、系统链接清单和许可证。发布校验检查归档符号索引，旧版两套 ZIP 都无法通过新检查。
- cfe171ebd 修复指定代理失败后触发直连探测的路径，代理重试保持 CONNECT。81b9d4757 修复 MSVC 嵌套捕获和大体积解压校验。静态包解压上限 256 MiB，下载上限仍为 64 MiB。
- cb523b374 将工作站安装授权绑定到独立长连接。复用现有消息投递、详情、附件和 ACK 处理。重连后首拉，后续收到变化信号再拉，延后投递由服务按原期限唤醒。b1f34d2c4 增加同账号设备名录变更信号和双进程测试。1651e5b30 增加 WinSock 隔离验收入口，生产网关仍用 Unix 私有连接。
- 旧 HTTP 入口保留给现有客户端。账号登录、续期和对象存储传输不在本次消息通道替换范围中。用户配置的 HTTP CONNECT 代理优先级高于直连，UDP 不通可回退到 TLS 或 WSS。

## 同源输入

两端在 b1f34d2c48c85640cdcbfda8ac5751cc589ea48f 构建 `v7.1.19-local.quic.3` 本地联调包。保留在 .cache/maiim-sdk/releases 下供 MaiStudio 7.1.1 联调复验，不改动已公开 MaiChat 7.1.19 的资产或标签。Mac 对两个 ZIP 和两份校验文件调用 release.verify，检查 SHA-256、提交、架构、入口、头文件、许可与内部清单。

| 目标 | 静态库字节 | SDK ZIP SHA-256 |
| --- | ---: | --- |
| darwin-arm64 | 17175648 | dcbfd7aff5d81a928b37a87e3c2a59f4cea4b20361527ba9688a3f09a5292de2 |
| win32-x64 | 127831148 | 41f109aea3174ccdaf190de8a37044b0dc7de5bf8d0e417d0e8ad02bc9cf97c7 |

## 验证

1. 按 MaiChat/MaiIM/README.md 从独立 SDK 解压目录链接 C、C++ 程序。Mac CTest 6/6，Python 发布校验 13/13。otool 核对仅依赖系统框架及系统运行库。服务端接入测试端口只开启 UDP，成功取得目录并接收更新。代理错误、未受信证书及未授权登录均未建立直连。
2. 既有弱网测试原先假定首次打开前没有投递。更新为验证账号预收、显式终态和删除后再隔离测试其他消息。两端联调的 20 个输入各投递一次，含一次重试。在 342 个包中丢弃 35 个仍恢复回执。禁用 UDP 转入 WSS 后控制请求未重复。另测直接 TCP/TLS 和 WSS 冷启动，MAIIM_TEST_REJOIN=1 验证 24 轮离线数据、分页、编辑、删除和两次重启。
3. 使用解压库编译的客户端和两种本地网关分别运行 studio-stream.test.js，均为 8/8。生产协议网关配置 MAIIM_TEST_BINARY_DIR 后在 services/auth 运行 node --test，429/429。部署候选模块另在本机以两个独立内存库和真实路由复核扫码、名录、文字、确认、回复、历史及撤销。
4. Mac 使用 MaiStudio f823a86e7 的独立副本、解压 SDK 和真实 Node 桥运行 test-studio-session.mjs 的 quic、wss、proxy 场景，工作站消息 HTTP 调用为零。覆盖空闲、首拉、重投、409、名录、证书拒绝和断线重连。Windows 协作者回报同源 SDK 两轮 CTest 6/6，原生 QUIC、WSS、代理和 TCP/TLS 4/4，QUIC 场景 11 项走 UDP。
5. 上述测试为自有隔离环境，不能代替生产部署、生产链路验证及两端发行包验收。未用真实会话或用户令牌进行联调。

## 12 月 29 日 01:35 至 01:39，已连接工作站撤销回归

在 e977c0a00 的隔离环境扫码并完成一轮收发，从手机撤销工作站授权。预期工作站能收到明确的授权失败。Mac 使用上述冻结 SDK 和原生 QUIC 客户端复现等待 studio.changed 超时。原实现复核授权为空后直接断开，桌面看到的结果和网络中断相同。

修复后立即禁用该连接的业务访问，取消重投和心跳。服务端主动发现失效时仅唤醒一次，最多 5 秒内允许原请求取得 401，后续请求不延长时限。账号服务不可用仍按服务故障处理。短令牌换代时保留有效授权的未确认投递，旧连接不能领取或确认，新连接可直接接管。

在 services/auth 设置 MAIIM_TEST_BINARY_DIR 后执行 node --test，430/430。QUIC、TLS 和 WSS 撤销后 poll 与 roster 均返回 401。Mac 上另用 MAIIM_LOCAL_FIXTURE 网关执行 studio-stream.test.js，9/9。服务复验独立于 MaiStudio 发行包和线上部署，SDK 保持 b1f34d2c。

## 01:44，MaiStudio 7.1.1 撤销实包复测

服务 140411cee，MaiStudio b8cbad3fe，SDK b1f34d2c。协作者在隔离环境对照 1651e5b30 的纯断开行为，未切换线上服务。

- Mac 签名实包延后正常续期响应 1.2 秒，旧连接 401 到达后仅一次续期，保留原工作区、权限及重启恢复。手机撤销时 QUIC 13 毫秒、WSS 15 毫秒显示失效。纯断开对照组约 10.4 秒后仅核实一次。
- Windows 构建测试 163/163。两种包在 QUIC、WSS 下均收到关联 401。延后正常续期响应 1.6 秒后仍可换代并收件。4 秒短断不续期，23 秒持续中断仅在第 10 秒核实一次。上述为两端实包协作者报告，时延仅代表回环实测。
- 本机独立验证服务端并发情形。将未完成的请求挂起，授权撤销后再返回成功结果，旧通道只收到 401。第 3.4 秒追加请求未进入业务处理，约 5 秒后连接关闭。
- 本机复核 MaiStudio-7.1.1-arm64.dmg，249223452 字节，SHA-256 为 3360604347d98c2fa365d6cb72f0c67217f43e6606b176614e1e25abe5918568。codesign、stapler、spctl、hdiutil 均通过。此处验证的是本地产物，公开状态以 GitHub Release 为准。

## 09:10 至 09:14，生产切换和 MaiStudio 公开发布

用户确认后，账号和消息同步服务于北京时间 09:10:32 切换到 140411cee。在数据库备份上连续两次初始化均保留原表及行数，切换前备份通过校验，两次检查均无待投递控制命令。进程启动目录、90 项文件摘要、健康检查、数据库快速检查和外键检查通过。09:14:25 复核两个服务均为 active，自动重启次数均为 0。

在部署目录使用独立内存库验证扫码、名录唤醒、收发与回执、历史、撤销后返回 401。公网 UDP 443 协商 QUICv1，TCP 8443 协商 TLS 1.3，均通过主机名、证书和 maiim/1 校验。服务器本机及公网入口 WSS 未携带授权时均返回 401。Mac 上系统 curl 和 Node 直连出现重置，OpenSSL s_client 对同一入口直连与经系统 CONNECT 代理均通过证书检查并取得 401，带和不带 http/1.1 ALPN 各验证一次。未使用真实账号测试线上收发。

[MaiStudio 7.1.1](https://github.com/wanhongqing123/multi-ai-code/releases/tag/maistudio-v7.1.1) 于 09:13:44 公开。远端 maistudio/main 包含构建提交 b8cbad3fee85d0ab769b9a1e9f149291660bc9e3，标签 maistudio-v7.1.1 指向该提交，源码树 49eb114a42797ed19614f83987a867be7c91cea3。发布后的七项资产 ID 与 SHA-256 均与先前完整回读记录一致。匿名访问发布页和 API 成功，两份报告和两份清单下载后摘要匹配，三个安装包各验证首 1024 字节的分段下载。未替换用户现装。

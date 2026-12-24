# Studio 账号上线、IM 互操作与 CodexAgent 历史整理

2026-12-24，北京时间，macOS 27.2 arm64。MaiChat 初始提交 `34094724f`。目标是扫码授权工作站后，按设备和会话收发文字、原图与文件，同时保留普通好友的投递。发包平台为 macOS Apple Silicon，采用临时签名。另按用户要求把 CodexAgent 定制压成一笔。

## 账号服务

- 原生产基线为 privacy-20261222-a62f56b9a。运行文件与主仓有口令策略、桌面凭据和云盘配置差异。用原运行文件、主仓 `7c5b178e2`、本次服务实现做三方合并。仅部署 `server.js`、`service.js` 和 `studio.js`，开启 MAICHAT_STUDIO_ENABLED。未部署模拟入口，未更换 Session 服务代码。账号服务 89 项本地用例通过，服务器上的候选版本用内存数据再跑 Studio 6 项通过。
- 账号 SQLite 在线备份到服务器的受限目录 `/opt/maichat/backups/auth-studio-20261224-a5fa6c705`，完整性检查通过。切换时按服务定义的 45 秒窗口统计，在线忙碌与未决输入均为 0。20:30:42 切换账号服务，20:30:43 两个服务恢复健康。账号 PID 320672，Session 因 systemd 依赖一同重启，PID 320674。20:49:15 两者仍 active，自动重启均为 0，健康检查 200，Studio 两张表存在。
- 公网无凭据查询账号、Studio 设备及 Session 目录均返回 401。一次性合成安装请求取得 PNG 与核对码，领取等待返回 202，取消成功，随后领取返回 410。没有使用真实登录态。需要回退时移除本次账号服务 drop-in `zzzzzzz-auth-studio-20261224-a5fa6c705.conf`，重载 systemd 并在空闲时重启账号服务，再查两进程健康。保留新增表和后续账号数据，不能直接用旧备份覆盖活库。

## CodexAgent

子模块原为浅克隆。补齐历史后核对 OpenAI 提交 `3b6d3cf8583df5eb9360d2c755f973f638308818`，到原头共 37 笔定制。按原树创建唯一子提交，并原子推送旧头归档标签和带旧头校验的分支更新。远端回读并核对如下。

- `maichat/agent` 为 `3b9fad2eba223d2e680c368dbd12be219f372a3e`，相对上游 1 笔。
- `maichat-agent-archive-20261224-41a718ff0` 为 `41a718ff029876ecb013718ce4a0b44dc5a7a01c`。
- 文件树均为 `1463f1f45fc97e9ba7b74c98b096164fbe74e2bf`。MaiChat `8038d5854` 只更新 gitlink。发布标签仍对应编译时的原 gitlink。后续同步仍需检查定制裁剪与上游变化冲突。

## 安装包与测试

- [MaiChat 7.1.12](https://github.com/wanhongqing123/MaiChat/releases/tag/v7.1.12) 为 `ebcc6500d`，Qt 6.12.0、OpenCV 与人像启用。普通图片元数据断言先得到空对象。补上可选描述并复用 Studio 文件名、格式与大小校验，严格匹配的原图文件走图片通道，仅投递一次。重跑 bin 下的 TIM、应用和 Studio 聊天窗口用例通过。比对上一版发现 4 份许可缺失，按摘要恢复并重签。镜像与打包目录 286 个文件、27 个链接一致，55 个 Mach-O 最低版本检查、严格验签及两次隔离启动通过，PID 78540、78569。主程序 SHA-256 为 `f1825ea6c703e79d270f58d4ac0954aaf8008d0b00cd3c39a4d0225f5be117a9`。
- [Multi-AI Code 2.2.14](https://github.com/wanhongqing123/multi-ai-code/releases/tag/electron-20261224) 为 `a326b643d`，复用版本一致的 2.2.13 定制内核 `c3b49532a`。类型检查、523 项 IM 测试通过，2 项跳过。挂载后 536 个文件与链接一致。验签、原生模块和本机模拟模型的真实工具成功及失败事件通过。
- MaiStudio 初包用 Node fetch 连正式服务出现 ECONNRESET，系统网络连续返回预期的 401。改用 Electron net.fetch 处理授权申请、轮询和取消，保留超时和拒绝重定向，不带环境 Cookie。使用项目固定 Rust 1.99.1 和通过固定摘要核对的 V8 编译 Codex 0.179.0 Release。修复版 `729c6f7ad` 类型检查及 65 项专项测试通过。只读挂载，154 项一致，验签、SQLite 3.49.2、腾讯 SDK 4.4.0 及正式服务二维码显示通过，PID 84200。用户配置目录与联调环境隔离。
- 使用实际 Swift 编解码器、Electron 和本地模型替身重跑拒绝、重扫、批准、设备登记、会话目录、文字、进度、回执、结果、去重、双向原图及文件字节校验。Swift 独立收件箱测试通过。没有代用户在真机扫码批准，没有验证腾讯真实账号的线上收发或离线补拉。此次未构建 Windows 或 Android，未替换用户正在运行的桌面应用。

## 公开预发布核验

21:28:18 查询 GitHub，三项均为公开预发布，11 件资产状态均为 uploaded。Multi-AI Code 与 MaiStudio 共用仓库，未替换稳定版 Latest。标签指向各自构建提交。检查 GitHub 返回的文件长度和 SHA-256，匿名读取 DMG 首尾各 4096 字节及完整清单。部分请求中途断开或 Range 回读不一致，改用匿名完整下载逐字节核对 blockmap 和 JSON 均一致。没有对外发布 alpha.1 的安装包。

| 产品 | Release ID | DMG 字节数 | DMG SHA-256 |
| --- | --- | --- | --- |
| MaiChat 7.1.12 | 496107364 | 459243651 | `4adf87ab5a57bee7bb33e24dd50a7d13171a64990210947b5171abd1c66b1321` |
| Multi-AI Code 2.2.14 | 496093449 | 298996689 | `2b630034fc52eee7ba472984cffd46e9e20e62937ed2a08bf49b4b287acbe69b` |
| [MaiStudio 3.0.0-alpha.2](https://github.com/wanhongqing123/multi-ai-code/releases/tag/maistudio-v3.0.0-alpha.2) | 496145535 | 245117515 | `bc272331b2a9b355219e99a00c3f3d1b9e341ea10a2682a52b056a4fe0210202` |

21:28:23 线上两进程 PID 未改变，健康仍为 200，无自动重启。保留服务器回退目录和一致性备份。本地只保留已有构建缓存和文档，清理本轮临时工作树、镜像和测试文件。

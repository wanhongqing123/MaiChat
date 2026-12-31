# MaiChat 7.1.25、MaiIM SDK 和 MaiStudio 7.1.4 联合升级

2026-12-31 北京时间，macOS 27.2 arm64。接续[创作中心和工作站收件排查](2026-12-31-creator-delivery-and-media.md)。以该文中的失败消息、慢附件、无配文媒体和各类型大小边界作为复测场景。目标是保留消息时间，独立文字无需等待附件下载，图片与语音每件 28 MiB，文件与短视频每件 100 MiB。对象仍在私有 OSS，消息传输与媒体下载分离。

## 后台和 iOS

- 对比生产进程工作目录、旧版清单与 v7.1.24。账号和会话两处 studio-maiim.js、maiim-chat-media.js 原摘要与上版相同。复制版本目录，只替换这两个模块在两服务的副本。签名端限工作站上传和验证接口的二进制最大值改为 100 MiB，保留线上其他差异、环境和网关。没有变更数据库结构或桶规则。
- 00:42:16 起在线备份两个数据库，备份 quick_check 和外键检查通过，切换前 accepted 命令数为 0。保留 /opt/maichat/backups/services-20261231-63d4d606e 及前一版本 services-20261230-d9c46505c 供回退。回退时仅撤销本次三个版本专用 systemd drop-in，重载后按原服务逐个重启和检查，不覆盖新数据。
- 00:42:19 至 00:42:22 依次切换媒体、账号和会话。账号第一次启动探测尚未监听，下一次返回 200。会话健康检查 200，媒体未授权请求 403。三进程均从 services-20261231-63d4d606e 启动。00:45 复读清单 104 项一致，三服务 active，自动重启为 0。没有用线上用户发消息或传大文件。
- iPhone 14 Pro Max 在原容器从 391 升到 7.1.4（393），开发推送预检及签名校验通过，程序摘要见前文。升级前后工作站目录同名条目 10/10。设备锁屏拒绝启动，未取到新输入耗时，不能据此判定达到 5 ms。

## 构建和验证

- 远端 main 与 v7.1.25 均核对到 63d4d606e4580f34f95436b60b72dffbb32e51b8，CodexAgent 为 c55f9e0c97537b702b5876e9413871815afec2e1。Mac Qt 6.12.0 Release，SDK 原生 6 项及发布脚本 13 项通过。工作站排序、变更卡片、重开详情、附件隔离与传输回执 5 项通过。首次连接器测试仅设置变量缺少约定路径。按上次隔离目录把测试替身放在 connector/bin/codex，Cocoa 图片预览和独立入口含初始化清理 4/4。
- 首个 Mac 暂存目录与上一版清单比对，补回 Brotli、nghttp2、Zstd 的四份许可，摘要与上一版一致。WebRTC 隐私清单内容与上版相同，移回正确的 Resources 目录。重新签名制包。最终 DMG 内 288 文件、27 链接与暂存一致，Finder 布局及连接器 42 个文件通过，腾讯及 MaiIM 挂载启动通过。
- MaiStudio 远端 maistudio/main 与 maistudio-v7.1.4 均核对到 c30db20d32f57ad612bf8221a87c573df1f54fda。按标签归档，排除工作区未提交改动。内含 SDK 与标签 ZIP 的源码和文件摘要一致，内置清单少 release_tag 和 commit 两个发布字段。类型检查、228 项测试、签名后的 Code Mode 通过。按标签索引检查行宽，types.ts 第 230 行、index.tsx 第 367 行、maiim.test.ts 第 450 行超出 120 字符。
- Mac 签名实包用隔离身份、临时服务及本地模型替身跑 Swift 与 Electron，WSS 和 QUIC 均通过。DMG 146 文件和 14 链接与暂存一致。首次挂载测试收到回执后等待进度 65 秒超时，清理该测试的残留进程，原包同一 WSS 用例重跑通过，尚未确认首次超时原因。覆盖图片、文档、AAC、WebM 音频原字节、去重、并发设备和历史恢复。
- 两份 Mac 包均有 Developer ID 和 Apple 时间戳。默认时间戳连接失败后，仅对本次签名请求用本机回环中转原始 Apple 时间戳查询和响应，签名后检查时间戳及签名，转发进程已停止。Apple 公证服务连接多次返回 NSURLErrorDomain -1005。未更改全局代理。

## 发布核对

- Windows 端回报安装和便携版 MaiChat 各 137 个文件一致，启动 4 次、失败图文顺序和大小边界通过。MaiStudio 安装和解压各 113 个文件一致，各 47 项通过，覆盖先收文字、四个独立回执、无重复下载、间隔及月度调度。旧顺序断言已按新需求复验。并发检查思考状态时序有波动，单测重跑通过。Windows 编译环境通过 _CL_=/MD 与 SDK 对齐。
- 00:54:01 两端 Windows 写入结束。草稿 504206502 和 504207957 共 10 个 Windows 资产，Mac 从 GitHub API 回读 ID、大小、SHA-256、上传状态，与协作者交接值逐件相符。已下载 Windows 清单、摘要和验收报告，核对两份应用源提交。尚未从公开链接复验。
- 00:53:59 生产两个在线库 quick_check 及外键检查均通过。00:55:46 使用生产账号服务与会话服务各自身份，在各自版本目录运行标签中的纯校验测试，覆盖 IM 与工作站图片、语音、文件、视频的 0 字节、上限减一、上限、上限加一，均通过。没有连接用户会话。
- 保留 .cache/release-725-1231 下两份待公证 DMG、签名应用、构建和验收证据供续发校验。公证前 MaiChat DMG 462818920 字节，SHA-256 为 5d1acfd08b1d474d30c9e237d39520fa4737635fb10390735fb62f3c2de9a212，MaiStudio DMG 249275228 字节，SHA-256 为 7a6aaae8b66f4e9be55e01948795b4814518c202f8f8a9d4e38675f56ecbb962。装订后需重算，不应将以上摘要用作最终发布摘要。
- 00:56 从草稿下载 Windows SDK 到本机，核对 SHA-256 后，使用 MaiChat/MaiIM/release.py verify --tag v7.1.25 校验双端归档及校验文件，darwin-arm64 和 win32-x64 均通过。
- 00:57 主程序标识及签名权限和已安装的 MaiChat 7.1.24、MaiStudio 7.1.3 一致，两个 Code Mode 宿主的 JIT 权限也一致。00:59 最后一组 Apple 公证连接重试仍失败，未取得提交编号，两个安装包均未装订。保持两份 GitHub 草稿，未修改正在运行的 Mac 应用。待恢复 Apple 连接后完成公证、验收及发布。发布脚本校验 HEAD，故此记录暂留工作区，待发布后提交。

## 当晚续发

- 公证服务恢复，无需断开系统代理。重新核对待公证 SHA-256、主分支包含关系、远端标签、草稿目标及 Windows 资产。上次仅编辑正文后草稿的 tag_name 变成临时名。确认资产清单和目标提交未变后，给原草稿同时写回名称及原标签，未改 Git 标签。
- 两份 DMG 获 Apple Accepted，装订、Gatekeeper、再次挂载签名和完整文件清单比对通过。最终 MaiChat 为 462821786 字节，SHA-256 为 2ff36352a1c2181db5b69895d3e336e493f12d9ed258b90bebaaf2b953fe46cd。MaiStudio 为 249277338 字节，SHA-256 为 afea4c0076fa1c6ff3239c1ddb6b70e3ec960cc514d55c5be6bca4761a804f5a。
- 22:26:47 [MaiStudio 7.1.4](https://github.com/wanhongqing123/multi-ai-code/releases/tag/maistudio-v7.1.4) 公开，7 件共 737488072 字节。未更改该仓库主产品 latest。22:48:18 在独立的原标签检出中使用统一 release.py publish --prerelease 完成 [MaiChat 7.1.25](https://github.com/wanhongqing123/MaiChat/releases/tag/v7.1.25)，11 件共 1419741726 字节。两份发布均逐项复核公开资产 ID、大小、摘要及标签。

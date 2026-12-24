# MaiChat 7.1.12 的 macOS 签名和启动验证

北京时间 2026-12-24，macOS 27.2 arm64。用户报告从 GitHub 下载安装后打开有警告。预期公开安装包能通过 Gatekeeper 检查。仅在发布镜像的临时副本上操作，未改动已安装的程序或登录数据。

- 23:00 从 GitHub 读取 v7.1.12（`ebcc6500d`）原始 DMG，SHA-256 为 `4adf87ab5a57bee7bb33e24dd50a7d13171a64990210947b5171abd1c66b1321`。原镜像内容与清单的 286 个文件相符。严格签名验证通过，但签名为 ad hoc，无团队，spctl 执行评估拒绝。未取得用户原始警告文字。
- 23:04 核对 Apple 签发的 Developer ID Application 证书与本机 CSR、团队及签名信任链。签名时由用户在系统界面批准使用本地密钥。逐个签署 25 个组件（含主程序），启用 Hardened Runtime 和安全时间戳。保留连接器内 30 个原有 Developer ID 二进制文件，按摘要验证未变，官方连接器 42 文件检查通过。全部 55 个 Mach-O 均有运行时标记、发行签名与时间戳。比对原清单，变更仅限签名的程序、库与签名资源。
- 临时副本 PID 2280，隔离启动退出 0。23:06 重新封装 Finder 安装布局并签署镜像，hdiutil verify、DMG 严格验签、只读挂载及 App 深度严格验签通过。挂载镜像隔离启动 PID 2513，退出 0。公证前 `MaiChat-macos-arm64-v7.1.12-ebcc6500d-DeveloperID.dmg` 共 459389215 字节，SHA-256 为 `1fcd5214c34134f06d9262774741bbe1fcfb63c2e879956e0357a10bd3a5e64e`。保留在下载目录用于提交公证。
- 截至 23:07，spctl 返回 `Unnotarized Developer ID`，本机尚未找到名为 MaiChat 的公证配置。未提交公证或更改公开下载。后续需核实 Apple 接收结果、装订票据、用装订后镜像复核 Gatekeeper 和文件摘要。

## Apple 公证与公开下载复核

- 12 月 24 日 23:42:29 Apple 登记请求，23:43:48 上传完成，23:45:35 查到 Accepted。公证报告为 Ready for distribution，问题数为 0，报告中的归档摘要与上面的公证前 SHA-256 完全相同。
- 向原 DMG 副本装订 Apple 票据并验证。镜像、只读挂载的 App 和从镜像复制到隔离目录的 App 均得到 Gatekeeper 的 accepted 与 Notarized Developer ID。挂载与复制件分别在隔离环境执行 --smoke，PID 10213、10220，均正常退出。两个副本的 286 个文件和 27 个符号链接逐项一致。55 个 Mach-O 发行签名、运行时和时间戳检查通过，官方连接器文件摘要未变。没有替换用户正在运行的应用，未在其他 Mac 实测。
- 装订后 DMG 为 459392081 字节，SHA-256 为 `1a4cdce30d18ce595d3e861f9241f6745bd9f0a2e501395959bf11aab0295a65`。下载目录同名文件已更新为此版本，保留作签名发布交付件。
- GitHub 上传返回 201 后，首次查询状态时网络中断。12 月 25 日恢复后核实 DMG 已上传，补齐配套清单。00:54:08 更新并回读 [原预发布页](https://github.com/wanhongqing123/MaiChat/releases/tag/v7.1.12)，首个链接为[公证版 DMG](https://github.com/wanhongqing123/MaiChat/releases/download/v7.1.12/MaiChat-macos-arm64-v7.1.12-ebcc6500d-DeveloperID.dmg)。镜像、SHA-256 清单、文件清单的资产 ID 分别为 935349622、935659946、935660994。服务端摘要、大小与本地一致，公开下载抽查镜像首、中、尾各 4096 字节，两份清单全量比对通过。保留原标签和旧资产，旧 DMG 的签名状态不变。

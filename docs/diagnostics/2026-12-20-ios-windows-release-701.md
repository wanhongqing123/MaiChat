# MaiChat 7.0.1 iOS 与 Windows 补发

北京时间 2026-12-20 12:08–12:31。向 [GitHub Release 487501772](https://github.com/wanhongqing123/MaiChat/releases/tag/v7.0.1) 追加 7 件。两端使用主仓 `606557daf71eb495df05fe160c24440dff212b90`、CodexAgent `23d72cbb54b580b1d3592aa343a64c52be95d8af`。首发标签保留在 `c3c34dbed`。Latest 回读确认 16 件均已上传，首发 9 件的资产 ID 和摘要未变。两组补发说明均指向真实构建提交。

- 使用已在 iPhone 14 Pro Max 验证的 7.0.1（286）Release 构建。在副本移除开发描述文件及签名，检查全部 9 个 arm64 二进制和 91 个归档文件。上传遇连接中断，只清理本次产生且状态仍为 starter 的三个占位项。公开 IPA 全量下载与本地逐字节一致，安装需自行重新签名，未启用 APNs。原开发签名包未变。
- Windows 协作端构建 x64 安装包和便携版，核验暂存、ZIP、NSIS 解包后启动和官方 CLI 签名，主程序与 Setup 未签名。Codex 宿主工具原套件 62 项通过、2 项首次共享和重连回填旧历史的断言失败。现行契约的无回填、已订阅补收和未读检查通过。CLI 回环清理首次出现共享冲突，隔离重跑通过。未覆盖跨账号共享，未执行 Windows 安装升级。
- Mac 独立从公开链接全量下载所有新增文件，按资产 ID 核对大小及 SHA-256。Windows ZIP 的 139 个文件通过 CRC，主程序为 x64，程序、Agent DLL 和内置 CLI 校验值符合清单。在 macOS 上检查 Windows 的 CRLF 清单时，使用 `tr -d '\r' < SHA256SUMS-win64-606557daf.txt | shasum -a 256 -c -`。本地暂存、下载文件和临时脚本已清理。

| 附件 | ID | 字节 | SHA-256 |
|---|---:|---:|---|
| MaiChat-iOS-arm64-v7.0.1-286-606557d-unsigned.ipa | 908999883 | 370144241 | `5ee40fff4cf833434ac8561a15620f0e56a29ca8a1938537f0b86329f898bf00` |
| MaiChat-Setup-win64-v7.0.1-606557daf.exe | 909022009 | 401979635 | `126a39cd5a43a36eb0fffb26d51798a5d2f7de84b511a56ed09042cbdbfa8cee` |
| MaiChat-win64-v7.0.1-20261220-606557daf.zip | 909027368 | 526932017 | `2c4f7cd2e9862d7ed26aaf34b73ff2f7507a25475a514e6ca15dc5d8c31cb98e` |
| release-manifest-ios-286.json | 909007396 | 2079 | `6227ebefa4576e882293dd4fd84cbf50e6428e0f26b52e949fb23fdf70a9e832` |
| release-manifest-win64-606557daf.json | 909032527 | 254801 | `4b4bc808f84c577d8057e7e989b825d9cd81a91ea99195363e63ba4de9e7b4bc` |
| SHA256SUMS-ios-286.txt | 909007619 | 212 | `62164bcb93cda7a78ecf96a525bf2615639f78ddeb6a196fec7d8440548100c3` |
| SHA256SUMS-win64-606557daf.txt | 909033208 | 324 | `50cfa3b25ed9472f620b2323b39fd06ef17cae50002866af9c5568b7a83301e2` |

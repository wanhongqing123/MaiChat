# iOS MaiChat 播放网络视频和 HLS

2026-12-15 21:44–22:08，上海时间。基线 `e5bfa0e66`，播放器改动 `f3db2feaf6c9eb86d8d4f575479912528029b2ea`。只改 iOS 播放入口、工具说明和测试。未修改独立 FFmpeg、ffprobe、桌面或 Android 的播放行为。

## 复现与定位

在 iOS 创作中心用 `maichat_play_video` 打开工作目录中的 m3u8，列表引用 HTTPS 子清单或分片。也直接向 path 传入 HTTP/HTTPS 视频地址。期望无需下载完整视频即可出画。

- 修改前，模拟器工具返回 opened，屏幕显示“FFplay 无法播放此视频”。应用日志连续两次记录 `Protocol 'https' not on whitelist 'file,crypto,data'`，分别来自预探测和正式播放。直接输入网址则在 Swift 层因本地文件不存在被拒绝。
- 模拟器和真机的 FFplay 库都编入 HLS、HTTP、HTTPS、TCP、TLS 与 SecureTransport。工具层区分网页地址和原有工作区文件。播放层跳过网络清单的独立 HDR 探测，本地清单沿用 file、crypto、data 并增加 http、https、tls、tcp。直链不放行 file。保留原生 TLS 校验和 HLS 扩展名校验，云盘自定义读流和普通本地文件保持原有逻辑。
- 一层本地清单若仅指向一个远程主清单，会触发 `Master Playlist tag found in a Media Playlist`。现将这种简单包装解开后交给播放器。包含多码率、密钥、独立音轨或实际片段的清单继续交给 HLS 解复用器。
- 其他能力按构建配置核对。底层含 RTSP、RTMP/RTMPS、RTP、SRTP、UDP、FTP 等。工具仅开放 HTTP 和 HTTPS 网络直链。DASH 的 .mpd 解复用器和 SRT 网络传输未编入。SRT 字幕不代表支持 SRT 网络传输。

## 结果和边界

- iOS 26.5 模拟器使用 Debug 工具入口，实际执行 iOS 播放器。用户提供的 HTTPS 地址解析为 1280×640、约 46 分 32 秒的 HLS。直链、引用媒体清单和仅包装主清单的本地 m3u8 均出画。主清单包装的一次公网 TLS 握手中断，重复测试出画。未播放完整片长。普通本地 MP4 也能播放。人工核对了错误与修复后的界面截图。
- 回归脚本 `MaiChat/ios/MaiChat/scripts/test-ffplay-hls.py` 使用独立模拟器、临时测试根证书和回环媒体。HTTP、HTTPS 各测直链主清单、本地包装主清单、本地列表引用远程 TS、MP4 和 FLV。10 组均出画。6 组 HLS 均在服务端暂扣第 5、6 片时先渲染 100 帧，放行后达到 200 帧。该流程按需读取分片，不会保存完整视频。测试素材、临时证书及专用模拟器均已清理。
- iOS 播放桥独立回归通过，覆盖两套协议参数、跳过重复探测、普通文件不继承白名单、HDR 回退、无帧错误和关闭。Debug 模拟器 MaiChat.debug.dylib SHA-256 为 `69fc4aefe88f33bcaa2a7956d0eae02e70f3e29bd49fca61bcf3988c3e06b31f`。新旧模拟器的 libmaichat_ffplay_hosted.dylib 摘要相同。
- 复用设备构建目录，以 CURRENT_PROJECT_VERSION=272 编译 iPhoneOS Release arm64 4.0.4。主程序 SHA-256 为 `337999ba305ad14dc1d04b26e3f53e491bb4d61987bcd166245da85765ddd3c0`。codesign 深度严格检查通过。按用户要求，保留手机上的 271，不安装、不启动、不停止用户应用。真机播放未验证。证据位于本机 `.cache/hls-1215/`。

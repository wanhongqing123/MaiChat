# iOS 内置播放器的 RTSP、RTMP、UDP、FTP 输入

2026-12-15 22:26–22:40（上海时间）。基线 `f1de62bca`，实现和回归脚本 `d19aa8245`。

## 复现和定位

在 iOS 创作中心通过 `maichat_play_video` 分别打开 RTSP 摄像头、RTMP 直播、UDP MPEG-TS 和匿名 FTP 上的 MP4。期望直接拉流或接收数据，连续播放并可随时退出。基线 iOS 26.5 模拟器四次均显示“Agent 打开失败”。Swift 的 MaiFfplayStream 只识别 HTTP 与 HTTPS，含协议头的输入也不走工作区文件分支，均在创建播放器前被拒绝。包内已有四种输入所需的解复用器和传输协议。

iOS 工具、播放器和本地文件操作共用 URL 识别，保留拒绝内嵌凭据的规则。UDP 必须指定接收端口，支持 `udp://@:5000`。iOS 播放桥按每次打开选择所需的协议集合，网络直链不授予 file 权限，跳过本地 HDR 预探测。RTSP 优先协商 TCP，允许 UDP 回退。无时长的直播出画后隐藏进度和倍速控件。增加局域网用途说明。无 FFmpeg 或桌面端改动。

## 验收

- 复用 Debug 模拟器产物。MaiChat.debug.dylib 的 SHA-256 为 `ab78fa2570b3596cd60e88777cde8fd58b8557f576142232070ce338391ad241`。用 iOS 26.5 隔离模拟器的测试页直接调用工具和实际播放器，不经在线模型。
- 在 MaiChat/ios/MaiChat 下运行 `python3 scripts/test-ffplay-streams.py <Debug模拟器MaiChat.app> <新证据目录>`。本机回环测试通过 7 组。RTSP TCP、RTSP UDP、RTMP、UDP 单播、匿名 FTP 和本地 MP4 均出画 320×180、连续呈现 100 帧，检查屏幕色条，通过 `maichat_video_command` 关闭。RTSP 的 UDP 用例先收到服务端 461，随后协商成功。无数据的 UDP 也可在探测期间关闭。最终测试进程分别为 18322、18640、18907、19149、19545、19823 和 19739。首轮有一次过早截图为黑屏，最终改为 100 帧后验证实际色条，人工复核六张截图和另录的 RTSP 动态画面。
- 同样运行 `scripts/test-ffplay-hls.py`，HTTP、HTTPS 各 5 组通过。6 组 HLS 在暂扣末两片时先播放 100 帧，放行后达到 200 帧。两端的 MP4、FLV 也出画。独立 C++ 播放桥回归及 Swift 地址解析检查（8 个有效、12 个拒绝）通过。
- 复用 Release 设备目录，通用 iPhoneOS arm64 构建覆盖 CURRENT_PROJECT_VERSION=273，版本 4.0.4。主程序 SHA-256 为 `95b02d625943ecde2ff36dfda11280a3cc714b3babd7a60bd6688db139a84e0f`，`codesign --verify --deep --strict` 通过。核对包中含新增协议和局域网说明。
- 用户正在下载，未安装或启动真机版。真机局域网权限和组播未验，未测试带鉴权的服务器。测试用模拟器由脚本清理，保留本机 `.cache/ios-streams-1215/` 的日志、截图和录屏供排障。

## 23:45 真机安装复核

用户随后要求安装到 iOS 真机。复核签名和上述主程序 SHA-256 一致后，在已配对的 iPhone 14 Pro Max 上覆盖安装。设备回读 MaiChat 4.0.4 从构建 271 更新到 273。正常启动后，进程 49696 的可执行路径与新包的安装目录一致。此次仅验证安装和启动，未在真机拉流或检查下载任务。

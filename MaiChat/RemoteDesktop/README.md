# 原生 WebRTC 远控

Mac 与 iOS 共享 MCRemotePeer。Mac 通过 ScreenCaptureKit 捕获主屏，iOS 与 Android 只观看和控制。远控协商复用已登录的 MaiIM 连接，普通聊天不变。授权、停止、按键释放和坐标映射继续由现有控制器负责。

## 依赖

Apple 目标使用 [stasel/WebRTC 159.0.0](https://github.com/stasel/WebRTC/releases/tag/159.0.0) 分发的 Google WebRTC 原生预编译框架，上游提交 `e4a7ca72d35873b589b3b5cb85bb016c60b2534d`。压缩包 SHA-256 为 `34c3be7fbb40818e1f56215d58998811771692c8324d4583a1237ecc6fbaffa7`，授权见包内 WebRTC.xcframework/LICENSE。未改动框架。Mac 在 CMake 配置时执行 fetch-apple.sh，也可提前以归档绝对路径作为唯一参数运行。iOS 在 MaiChat/ios/MaiChat 下执行 `pod install`。两个入口固定同一摘要。SDK 和解压缓存不提交。

Android 端由 Gradle 从 Maven Central 获取 `io.github.webrtc-sdk:android:150.7871.10`，使用预编译的原生 WebRTC 和 Java 接口。面向 `arm64-v8a` 与 `armeabi-v7a`，不提交 AAR。依赖校验与真机验收状态见[控制端合入记录](../../docs/diagnostics/2026-12-22-android-viewer-and-ios-303.md)。

## 连接约定

- [账号和 MaiIM](../../services/auth/README.md#多设备远程桌面媒体凭据)完成凭据签发和信令路由。转发的是 v2 JSON 对象。设备间核验账号、源设备、目标设备和 sessionId。发现、邀请、接受、拒绝和停止都不写入聊天历史。
- 只有授权通过后才建立媒体。控制端发布仅接收的 offer，被控端返回仅发送的 answer。使用 Unified Plan 和一个视频轨道，无音频。双方各发送一次完整 SDP，使用 type 为 notice 的信令，noticeCode 分别为 webrtc-offer 和 webrtc-answer，sdp 字段承载原文。禁止记录 SDP 和凭据。
- 两端强制 relay，只收发中继候选。中继不可用时失败，不使用设备直连。SCTP 数据通道由双方预协商，ID 2 的 motion 无序且重传次数为零，ID 3 的 input 可靠有序。二进制内容沿用 RemoteInputPacket。
- 建连 30 秒仍未就绪或持续掉线 8 秒时结束。Darwin 的 TURN 写入遇到关闭的 TCP 连接可能触发 SIGPIPE。第一次初始化时仅将系统默认处理改为忽略，保留宿主已设置的处理器。该信号设置在进程内生效。
- Windows 端提供 cmake/WebRtcWindows.cmake 后，由其 maichat_enable_windows_webrtc(remote_im_core) 注册引擎，按需提供 maichat_stage_windows_webrtc(maichat)。平台模块提供 `createWebRtcEngineWindows()`。没有该模块的构建禁用远控，普通聊天不受影响。

## 隔离测试

在仓库根目录运行下列命令。测试从标准输入读取短期 ice_servers 数组，使用合成画面和测试输入，不捕获真实桌面。不要将凭据写入命令历史或文件。

```sh
bash MaiChat/RemoteDesktop/fetch-apple.sh
F="$PWD/.cache/webrtc/159.0.0/WebRTC.xcframework/macos-x86_64_arm64"
D=MaiChat/RemoteDesktop
xcrun clang -fobjc-arc -F"$F" -I"$D" -framework WebRTC -framework CoreVideo -framework Foundation \
  -Wl,-rpath,"$F" "$D/MCRemotePeer.m" "$D/tests/PeerSmoke.m" -o .cache/remote-peer-smoke
```

将测试客户端已认证获取的 ice_servers JSON 通过管道送入 `.cache/remote-peer-smoke`。期望屏幕帧、按键和移动均收到，关闭后拒绝继续输入。分别只保留 UDP URL 或 TCP URL 可分开验证两种接入。两种场景的服务器中继流量都使用 UDP。

### 桌面控制器联调

macOS 上另有按需构建的 `remote_desktop_relay_smoke`，复用 Qt 构建目录、已有 Node 服务依赖和支持 `req -addext` 的 OpenSSL。运行器在回环地址启动真实 MaiIM 服务和两次独立的合成登录。测试用单张静止图替代用户屏幕，以记录型输入接收器替代系统键鼠注入。

```sh
cmake --build "$BUILD" --target remote_desktop_relay_smoke
node MaiChat/desktop/tests/run_remote_desktop_relay.cjs "$BUILD/bin/remote_desktop_relay_smoke" --no-relay
```

无中继用例使用回环地址上的丢弃端口，应拒绝直连并结束会话。正常联调时改为 `--static` 或 `--moving`，把测试用的短期 ice_servers 数组通过标准输入传入。测试依次检查设备发现、首次拒绝、重新邀请、同意后交换 SDP、首帧、指针归一化坐标、按键按下以及停止时按键释放。

有可用 TURN 候选时额外等待 800 毫秒合并其他候选，收集先完成则立即发送，仍无候选时沿用 5 秒的等待上限。首次连接的前 1.8 秒允许短暂重发最近一帧，避免静止桌面没有后续变化而一直黑屏。关闭或断开后旧连接的定时操作失效。

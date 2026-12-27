# 原生 WebRTC 远控

Mac 与 iOS 共享 MCRemotePeer。Mac 通过 ScreenCaptureKit 捕获主屏，iOS 与 Android 只观看和控制。远控协商复用已登录的 MaiIM 连接，普通聊天不变。授权、停止、按键释放和坐标映射继续由现有控制器负责。

## 从同一份 WebRTC 源码构建

主仓根目录的 `WebRTC` 是 [WebRTC 官方源码](https://webrtc.googlesource.com/src.git) 的浅子模块。Git 中的 gitlink 指定唯一提交，`MaiChat/RemoteDesktop/webrtc/REVISION` 由工具同步，供不含 Git 元数据的构建目录核验。四端的产物各自编译，不能互换。WebRTC 自带的 DEPS 决定 Chromium 源码、Clang、GN、Siso 和配套依赖。它们只存在本机工作缓存，不作为新的主仓子模块。

在仓库根目录运行。使用 Python 3.10 以上和 [depot_tools](https://chromium.googlesource.com/chromium/tools/depot_tools.git)，把 depot_tools 放到 PATH。首次同步需要访问 Google 的源码、工具及资源服务。初次生成会下载较大的上游依赖和测试资源。

```sh
git submodule update --init --depth 1 -- WebRTC
python3 MaiChat/RemoteDesktop/webrtc/build.py check
```

| 构建主机 | 命令 | 本机输出 |
|---|---|---|
| Windows x64，安装 Visual Studio 的 C++ 工具集和 Windows SDK | `python MaiChat/desktop/scripts/prepare-windows-webrtc.py` | `.cache/webrtc/windows` 下的 DLL、导入库和许可 |
| Linux x64，[上游 Android 构建环境](https://webrtc.github.io/webrtc-org/native-code/android/) | `python3 MaiChat/RemoteDesktop/webrtc/build.py build android` | `.cache/webrtc/android/libwebrtc.aar`，包含 ARM64 与 ARMv7 |
| macOS，安装上游要求的 Xcode | `bash MaiChat/RemoteDesktop/fetch-apple.sh macos` | `.cache/webrtc/macos/WebRTC.framework`，包含 arm64 和 x86_64 |
| macOS，同上 | `bash MaiChat/RemoteDesktop/fetch-apple.sh ios` | `.cache/webrtc/ios/WebRTC.xcframework`，真机 arm64、模拟器 arm64 与 x86_64，并生成本地 Pod |

默认工作目录为 `.cache/webrtc-source`。用 `build.py build <平台> --work <专用短路径>` 可指定独立目录，避免路径过长。工作目录归本工具使用，不与其他 Chromium 检出混用，同一工作目录串行执行。gclient 在该目录内管理依赖，子模块自身保持干净。Windows 用 GN 构建已有 WindowsPeer C 接口和匹配的 WebRTC，避免在 Qt 中模拟 Chromium 的 C++ ABI。GN 的额外链接目标只写入构建副本，结束时恢复。Apple 两个平台可用无参数的 fetch-apple.sh 依次生成。

Windows 打包 Android 时，从受控 Linux 构建机复制整个 `.cache/webrtc/android/` 目录，保持目录结构。每端保留 `source.json` 和 `LICENSE.md`。清单记录源码提交、构建脚本指纹、产物 SHA-256。摘要用于发现错版和文件变化，跨机传输仍须使用可信构建来源。用 `python3 MaiChat/RemoteDesktop/webrtc/build.py verify android` 检查，其他端将 android 换成 windows、macos 或 ios。完成后按原步骤运行 Gradle、桌面 CMake 或在 MaiChat/ios/MaiChat 下执行 pod install。缺失或错版会中止构建，没有远程二进制回退。

### Android Java 和 JNI

M161 的原始 dist_jar 按 Java 25 编译，缺少最终的 JNI Zero 代理。构建脚本用同一检出的源码、枚举生成器和 JNI Zero 重新生成 Java 17 类，并逐一检查两份原生库导出的 JNI 名称。保持 GN 编出的两份 .so 原样。上游 libjingle 未链接独立的 LibaomAv1Encoder JNI 实现，Android 控制端只收视频，不打包这个无对应原生实现的编码器包装类。升级时如导出集合变化，构建会失败并要求复查。旧版 AAR 不能通过新校验。

## 没有 Linux 主机时构建 Android 库

主仓的 `Build WebRTC Android` 工作流需要手动触发。它在 GitHub 托管的 Ubuntu 虚拟机上检出构建脚本和 WebRTC 子模块，用 DEPS 固定的工具构建 AAR。只上传 `libwebrtc.aar`、`source.json` 和 `LICENSE.md`，保留 14 天。任务不需要签名材料，不签 APK，也不修改 Release。仓库是公开的，产物也按公开文件处理。

工作流合入后，在 GitHub Actions 中选择 main 运行，或使用以下命令。RUN_ID 是本次运行的数字编号。每次提交只有在需要新版本的 WebRTC 库时才需要重新构建。

```sh
gh workflow run webrtc-android.yml --ref main --repo wanhongqing123/MaiChat
gh run list --workflow webrtc-android.yml --repo wanhongqing123/MaiChat
python MaiChat/RemoteDesktop/webrtc/receive_android.py RUN_ID
python MaiChat/RemoteDesktop/webrtc/build.py verify android
```

导入脚本先核对仓库、工作流、分支和成功状态，再校验版本、构建脚本指纹、文件摘要和双 ABI。通过后才替换受管理的本地缓存。随后继续用 Windows 上原有的 Gradle、签名和真机安装流程。

## 升级与回退

1. 选择已审查的上游完整 SHA，核对 DEPS、API 和许可变动。先确认 WebRTC 子模块没有本地改动。
2. 在根目录执行以下操作。脚本不会自动跟随最新分支。

```sh
git -C WebRTC fetch --depth=1 origin <SHA>
git -C WebRTC checkout --detach FETCH_HEAD
python3 MaiChat/RemoteDesktop/webrtc/build.py pin
git add WebRTC MaiChat/RemoteDesktop/webrtc/REVISION
python3 MaiChat/RemoteDesktop/webrtc/build.py check
python3 MaiChat/RemoteDesktop/webrtc/test_source.py
```

3. 重建四端，核对各自的 source.json，重新执行 pod install 并检查 Podfile.lock。Windows 还需检查 maichat_webrtc.dll 的 C 导出和运行时依赖。分别运行本地双端握手、媒体、输入与断开用例后，再按授权安排远控实机回归。
4. 把 gitlink、REVISION、Podfile.lock 和必需适配一起提交，不提交工作缓存或二进制。回退时还原同一组文件，重新执行子模块初始化和各端构建。缓存中旧版本或本地修改过的文件不能通过 verify。

## 连接约定

- [账号和 MaiIM](../../services/auth/README.md#多设备远程桌面媒体凭据)完成凭据签发和信令路由。转发的是 v2 JSON 对象。设备间核验账号、源设备、目标设备和 sessionId。发现、邀请、接受、拒绝和停止都不写入聊天历史。
- 只有授权通过后才建立媒体。控制端发布仅接收的 offer，被控端返回仅发送的 answer。使用 Unified Plan 和一个视频轨道，无音频。双方各发送一次完整 SDP，使用 type 为 notice 的信令，noticeCode 分别为 webrtc-offer 和 webrtc-answer，sdp 字段承载原文。禁止记录 SDP 和凭据。
- 两端强制 relay，只收发中继候选。中继不可用时失败，不使用设备直连。SCTP 数据通道由双方预协商，ID 2 的 motion 无序且重传次数为零，ID 3 的 input 可靠有序。二进制内容沿用 RemoteInputPacket。
- 建连 30 秒仍未就绪或持续掉线 8 秒时结束。Darwin 的 TURN 写入遇到关闭的 TCP 连接可能触发 SIGPIPE。第一次初始化时仅将系统默认处理改为忽略，保留宿主已设置的处理器。该信号设置在进程内生效。
- Windows 端提供 cmake/WebRtcWindows.cmake 后，由其 maichat_enable_windows_webrtc(remote_im_core) 注册引擎，按需提供 maichat_stage_windows_webrtc(maichat)。平台模块提供 `createWebRtcEngineWindows()`。没有该模块的构建禁用远控，普通聊天不受影响。

## 隔离测试

在仓库根目录运行下列命令。测试从标准输入读取短期 ice_servers 数组，使用合成画面和测试输入，不捕获真实桌面。不要将凭据写入命令历史或文件。

```sh
bash MaiChat/RemoteDesktop/fetch-apple.sh macos
F="$PWD/.cache/webrtc/macos"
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

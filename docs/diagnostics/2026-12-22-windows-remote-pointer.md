# iPhone 观看 Windows 时本机指针闪烁

2026-12-22 10:39 收到反馈。排查桌面标签 `v7.1.6`（`93e4835e1`）及 `591767c92` 上的相同实现。用户报告的是 Windows 显示器上的系统指针。现场 Windows 二进制、GPU 和实际闪烁频率没有独立测量。

## 复现与预期

iPhone 发起远程，Windows 同意后，将本机指针停在固定位置。先仅观看，再开启控制但不触摸手机，然后在手机拖动、松手，最后断开。观察本机指针在每个阶段是否持续可见。远端应继续显示静止桌面及窗口变化，松手后不能反复发送新的移动。

## 控制端和共享端检查

- `RemoteDesktopView.handlePointerPan` 在手势开始、变化及结束时上报坐标。`RemoteDesktopSession` 的 5 秒观看心跳仅记录状态。Mac 上提取同一份 Swift 移动队列、限频和清理函数，替换网络发送为计数器。仅观看和开启控制未触摸时各发送 0 个点，模拟 4 个点全部送达，随后 5.5 秒没有新增移动。一次模拟发送失败重试后只成功投递一次。该测试没有运行 UIKit 或操作实际 iPhone。
- 在 Mac Release 构建目录重建远控控制器、发送和接收三个测试目标，CTest 全部通过。共享端的输入看门狗在没有按键按住时直接返回。初查时 iPhone 真机连接不可用，未取得这次会话的手机日志。
- Windows 进入共享 Ready 后即使只观看也每 100 毫秒执行一次抓屏。筛选触发条件时需把抓屏和控制数据通道分开。对照时保持分辨率、输入及节奏一致。尤其注意浮层能否保留，以及原生指针的实际呈现。仅凭 GetCursorInfo 可见位不能判定屏幕上无闪烁，见[此前 Windows 指针采集观测](maichat-windows-capture-cursor-20261111.md)。此前的 WGC 和本次 GDI 是不同实现。

## Windows 对照及限制

Windows 11 协作者在独立未激活桌面按 10 Hz 执行无输入对照。桌面 DC 没有读到预期的底图哨兵，停止使用该数据源。改用自有底窗和 WS_EX_LAYERED 浮窗，分别取像合成后再缩放。带和不带 CAPTUREBLT 各 40 帧均保留两组色块。两组单取底窗 DC 都没有上层图像。该实验覆盖合成图像的复制和缩放，无法说明活动桌面的 DWM 分层窗口是否完整。隔离桌面无法用 GetCursorInfo 核实物理指针。

[Microsoft 的 StretchBlt 参数说明](https://learn.microsoft.com/en-us/windows/win32/api/wingdi/nf-wingdi-stretchblt)引用了 [BitBlt 的光栅操作定义](https://learn.microsoft.com/en-us/windows/win32/api/wingdi/nf-wingdi-bitblt)。CAPTUREBLT 用于纳入分层窗口。[已有 GDI 使用者报告](https://groups.google.com/g/microsoft.public.win32.programmer.gdi/c/1pO5g51-KNA)持续抓屏时该标记可能伴随软件指针闪烁。项目参照的 OBS Studio 在 `plugins/win-capture/dc-capture.c` 用 SRCCOPY 复制图像，单独处理光标。以上只能支持选择对照变量，不能证明此机根因。

后续真机对照应在同一 Windows 桌面和显示器上依次使用旧包和候选包，核实任务栏、普通窗口及浮层上指针的连续可见性，并在手机上核对弹窗、提示和静止画面。应从被控机本地观察，手机端画面不能作为唯一依据。

## 候选修正

已逐项审阅 Windows 端提交的补丁，通过独立索引核对树 `644f3684a`、父提交 `591767c92`、完整提交 `c0f90dfaae2f06224d8645c59e73f9ffc96e9af9`。在 `WebRtcEngineWindows.cpp` 中仅移除每帧 StretchBlt 使用的 CAPTUREBLT。保留 SRCCOPY、100 毫秒定时器、缩放及断开清理，不改变 iOS 或 Windows 输入处理。与 v7.1.6 比较并忽略新增的说明注释，确认除此参数外文件内容一致。此提交晚于 v7.1.6，已发布安装文件未更新。

## Windows 候选验证

Windows 端在实际 Qt 采集逻辑中接入自有合成图源与本地接收桩。无输入运行 2.4 秒，旧版和候选版各有 21 帧完整画面。带 CAPTUREBLT 的调用次数从 21 降至 0，首次出帧分别为 132 和 127 毫秒。该次时间仅用于确认静止画面仍能及时出帧。原生界面 26 项、控制器 41 项、同步 6 项和主窗远控账号范围测试通过。UDP 和 TCP 本机中继场景的静止画面与双数据通道通过。

Windows 本地留存未签名便携测试包 `MaiChat-win64-v7.1.6-20261222-c0f90dfaa.zip`，供实机复核。523062916 字节，SHA-256 为 `5c6039bd00cfea88c83d03e0975a418136bf520a1ddd867b2ee58a852836d47d`。打包目录和实际 ZIP 解压目录 137 个文件核对一致，两处裸 PATH 启动均退出 0。未替换现有程序，未发送真实邀请，未上传。仍待在报告问题的设备上验证指针与实际分层窗口的显示。

# WebRTC 源码基线与验证

2026-12-27，北京时间，Windows x64。主仓基线 722388bbd。原 Android 使用 150.7871.10，Apple 使用 M159，Windows 使用 M161 的 Windows SDK 和独立 libc++ 头包。对照各端构建入口，可复现同一检出下三个版本被分别接受的问题。

期望主仓只锁一个上游提交。每个平台用同一版本的构建脚本从源码准备产物，换版本、缺架构、修改二进制或切换 Windows 接口后，产品构建拒绝旧缓存。检查 Android 双 ABI、iOS 真机和模拟器、macOS 双架构以及 Windows x64。保留既有远控授权和信令边界，不做线上操作。

## 改动

根模块 WebRTC 固定官方提交 4861d8c0bf592de7af462ca4f507f86f9f281796。独立目录内的 gclient 使用上游 DEPS，Chromium 版本 b95cddefcd3ac2b6cc98a2fc8b8e453c3816a950。产品消费方校验 gitlink、REVISION、脚本及各文件摘要。非 Git 导出目录使用同一 REVISION。桌面报告源码提交，方便诊断升级遗漏。升级、回退及分平台命令见 MaiChat/RemoteDesktop/README.md。

## 构建观察

- 旧客户端依赖匹配断言首先在 Gradle、Windows 准备脚本和 CMake、Apple 准备脚本和 podspec 五处失败。新入口的 8 项单元测试通过，覆盖缺失架构、错版、失配文件、许可、iOS 切片、Windows 导入库和 GN 文件还原等。
- Windows 机器装有 Git LFS，Chromium 的 LiteRT 镜像不提供其预编译库的 LFS 端点，首次同步 HTTP 405。仅在构建子进程禁用这些二进制指针的自动展开。主程序不链接 LiteRT 预编译库。旧 depot_tools 无法解析新版 vpython 配置。初始同步后使用 DEPS 固定的 depot_tools ecd6ec0d094a6c4f08bf392ee533fe16c21708a2，Windows 只执行生产所需的 hooks，跳过上游测试媒体下载。
- 仅链接 :webrtc 静态目标时，lld-link 缺 CreateBuiltinVideoEncoderFactory 和 CreateBuiltinVideoDecoderFactory。增加同一检出的两个 api/video_codecs 目标后完整链接通过。WindowsPeer 原有指针索引有三处 Clang unsafe-buffer-usage 警告。没有改动该接口或禁用远控。
- Windows 原生 DLL、导入库与 LICENSE.md 已生成。DLL SHA-256 6a1a4ae69955edd7dd4e3e00026699326a9b44c83ee0923088e87ea3a9c5bf61。dumpbin 核对五个 C 导出，MSVC 以回环地址和测试参数启动、停止被控端并验证未就绪时拒绝发送。独立 CMake 探针构建真实 Qt WebRtcEngineWindows.cpp、WebRtcEngine.cpp、CaptureGeometry.cpp，验证 SDK 加载和 sdkVersion 返回完整提交。未连接线上 TURN、读取用户屏幕或注入输入。
- 在 Windows 上用上游 jni_zero 和 java_cpp_enum 生成 Java 绑定。Android API 36、JDK 17 编译 251 个源文件，随后按 Java 11 语言级别单独编译 DesktopVideoPeer 和 DesktopRelayPolicy。手工编译有 Kotlin 注解和废弃 API 警告。Android Gradle 和桌面 CMake 已实测缺失新产物时拒绝继续。
- Windows 本机未配 Linux 构建主机和 Xcode，未完成 Android JNI 双 ABI AAR、Apple 框架、pod install 或四端真实音视频回归。原签 Android、独立 05–07 验证及 7.1.15 冻结出包均沿用各自原有构建依赖，单独记录。

## Windows 到 Linux 构建边界复核

13:18 在已同步的固定上游源码中执行 gn gen，将 target_os 设为 android、target_cpu 设为 arm64。Windows 下返回 1，build/config/BUILDCONFIG.gn 第 263 行要求 host_os 为 linux。当前机器没有 WSL、Docker 或 Xcode。已准备手动触发的 Ubuntu 工作流和 Windows 导入工具。本地执行脚本语法、DEPS 解析、异常包拒绝与已校验 AAR 导入测试。测试用合成包不用于实际安装。尚未在托管机器完成原生构建。

## 14:50 双架构云构建与 Apple 端复核

[Android 构建 52067062195](https://github.com/wanhongqing123/MaiChat/actions/runs/52067062195) 的 android 作业成功，产物对应 `39445780b3c776f807aaf60e1c7c5ebe331a8eae`，WebRTC 源码锁定于 `4861d8c0bf592de7af462ca4f507f86f9f281796`。

Mac 端独立下载该工作流原件，在临时目录执行仓库的 build.verify，核对源码版本和构建清单。libwebrtc.aar 的 SHA-256 为 `67479688c53ba62968639e32d5bd83a818ab0e75c776a42879060c0fc8da2701`。归档 CRC 验证通过。classes.jar 中 516 个类的主版本全部为 61（Java 17）。arm64-v8a 和 armeabi-v7a 各包含一份 libjingle_peerconnection_so.so。已清理下载副本，未替换本机 Android SDK 缓存。

Windows 端报告使用云端原件完成 assembleRelease，两种 ABI 各核对 188 个 JNI 导出，并确认 APK 中两份原生库和许可证与云端原件逐字节一致。PKD130 分别指定两个 ABI 运行 DesktopVideoPeer，创建仅接收视频的 offer、两条数据通道并关闭，未创建音轨。该测试未接入真实 TURN，也未覆盖端到端媒体传输。没有改动用户安装或已发布的 7.1.15。此前 08 的 Windows 回归和 Android 功能补丁仍按 399c9a6a9 独立基线记录。

Apple 端的独立检出和合并后的工作区均通过源码锁定检查和 12 项构建脚本测试。独立检出已从 gclient sync 进入 runhooks，当前仍在准备构建工具。尚未验证生成的 Apple framework、iOS 应用或 Mac 应用。

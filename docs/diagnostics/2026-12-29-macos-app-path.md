# macOS 固定应用路径与显示名称

2026-12-29，北京时间，macOS 27.2 arm64。基线 a1e671f97，修改 7ed6a9755。此前两份安装名不同，用户自行清理旧包。本次只调整将来的产物，未增加旧路径处理。

## 验证步骤

在已有 Release 目录构建 maichat，运行 scripts/package-macos.sh。核对镜像和复制件的文件名、本地化名称、Bundle ID 与实际进程路径。目标路径为 MaiChat.app/Contents/MacOS/MaiChat，用户界面仍为「麦作」。

- 原配置的 OUTPUT_NAME 同时控制外层应用包和主程序。仅改 OUTPUT_NAME 时，Bundle 显示名为麦作，但 FileManager 显示 MaiChat.app。用临时包对照发现，基础 CFBundleDisplayName 与磁盘名一致并由 InfoPlist.strings 提供显示名时，新路径可正确显示麦作.app。构建目录的旧路径曾保留缓存名称，验收以新挂载目录和新复制目录为准。
- 用错误 CFBundleExecutable 和缺失本地化资源分别测试，打包均在修改暂存目录前退出。更新过程中第一次试包遇到脚本被改写，已弃用该轮产物。定稿后重新构建打包，镜像完整性、布局回读、严格临时签名和运行依赖检查通过。
- 挂载和复制件的 Bundle ID 均为 com.kongshang.maichat，系统本地化名均为麦作.app，实际入口均为 Contents/MacOS/MaiChat。两处分别以腾讯 IM 及 MaiIM 运行 --smoke，共 4 次退出码 0。主程序 SHA-256 为 6eabbc62b8f5e9b384426ee197403a22a56c79cad0e26a89eaf1e529bee71b18。
- 验证镜像使用本地构建时的 7.1.20 字段与基线短哈希，非公开产物。未进行 Developer ID 签名、公证、安装或发布。复用构建目录里原先的 7.1.13 构建副本移至 .cache/mac-brand-path-1229/prior/ 暂存，未删除或改动 /Applications 中的应用。

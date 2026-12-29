# macOS 安装镜像挂载图标

2026-12-29 16:04 至 16:08，macOS 27.2 arm64。基线 27841603c，打包脚本修改 dfc896d6e。目标是双击 DMG 后桌面上的「麦作」卷显示蓝色钢笔图标。

1. 将已发布的 7.1.21 DMG 复制到独立临时路径并只读挂载。GetFileInfo 返回 avbstclinmedz，卷根目录缺少 .VolumeIcon.icns。通过 NSWorkspace 读取卷和应用图标，前者是通用灰色下载磁盘，后者是麦作图标。
2. 在可写镜像的布局步骤中，将应用资源 AppIcon.icns 复制到卷根目录的 .VolumeIcon.icns，设置自定义卷图标标记。再次读取并对比内容，不写入已签名应用。用小型独立镜像分别验证文件缺失、标记清除、内容错误均不能通过只读检查。
3. 复用 Release 构建目录运行 package-macos.sh，生成本地临时签名镜像，hdiutil verify 通过。最终压缩镜像只读重挂后标记为 avbstClinmedz，create-dmg-layout.py --verify-only 和应用严格验签通过。NSWorkspace 读回的卷图标为蓝色钢笔，应用图标未变。对照图保留在 .cache/mac-volume-icon-1229 下的 before 和 after 目录。
4. 仅卸载本轮测试卷并清理临时打包目录。没有修改用户挂载卷、现装或已发布的 v7.1.21。

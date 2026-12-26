# MaiIM SDK 与 MaiChat 桌面版本同步

北京时间 2026-12-26 19:16 至 19:24，macOS arm64。基线 `d0b9a4990` 的桌面项目为 7.1.13，SDK CMake 及 Python 清单各自写死 1.1.0，Android 仅校验最低版本。两个项目可生成版本不同的安装包与 SDK。

## 变更

- `133a8bb06` 将 MaiChat/VERSION 作为唯一三段数字版本来源，当前 7.1.13。桌面项目、SDK 项目、构建脚本、打包校验和发布清单均使用它。Android 合入 Windows 的 `a17cbaceb` 校验思路，共用 MaiChatVersion.cmake 读取宿主版本。Android versionName、versionCode、iOS 应用版本、ABI 1 和消息协议保持原值。
- `54a5451e1` 统一行尾检查。最初 PowerShell 的 Trim 会接受多余空格和空行，CMake 读取时还会规范化孤立回车。现在检查原始输入，只允许一行数字版本，末尾可选 LF 或 CRLF。

## 验收

1. 在桌面复用构建目录执行 maichat 构建和 --smoke，退出 0。麦作.app 的 CFBundleShortVersionString、桌面及 SDK 的 CMAKE_PROJECT_VERSION 和本地 manifest.version 均为 7.1.13。旧缓存触发 Mac 包装脚本拒绝，且未进入 staging。
2. 运行 `python3 MaiChat/MaiIM/tests/test_release.py`，10 项通过。对临时目录中的 12 种版本文件进行 CMake、Python、Mac 脚本交叉校验，结果一致。只修改版本文件时现有构建目录可重新配置。标签 v7.1.14 与当前版本不符，构建前拒绝。
3. 运行 `python3 MaiChat/MaiIM/build-sdk.py --target darwin-arm64 --tag v7.1.13-local.1`，CTest 通过。仅生成本地样包，未创建标签。清单保留预发布后缀和完整代码提交。样包在 `.cache/maiim-sdk/releases/v7.1.13-local.1/`，供跨仓消费测试使用。摘要和五件文件通过校验，MaiStudio 的 fetch-maiim.py 读取成功。独立 clang++ 消费端以 macOS 11.0 目标链接、创建和调用成功。
4. 两个 Android NDK 构建目录均已重新配置，arm64-v8a、armeabi-v7a 的 maichat_maiim 目标正常。以 Android 实际版本校验代码和外部源 SDK 验证 7.1.13 匹配，7.1.12 与 7.1.14 均被拒绝。
5. Windows 协作者报告 MSVC CTest 和分发清单通过，PowerShell 对桌面实际缓存 7.1.13 放行，对过高或过低版本拒绝。Windows 结果来自协作者。未推送、未发布或替换现装应用。

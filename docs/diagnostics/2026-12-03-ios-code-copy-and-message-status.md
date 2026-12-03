# iOS 代码块复制与发送成功状态

## 操作与预期

- 从正常消息列表进入 IM，查看同一会话中的等待、失败、已发送和已收到消息。等待与失败保留图标；`.sent`、`.received` 不创建 `StatusIcon`，气泡旁不留下该子视图的 HStack 间距。
- 在 IM 和创作中心点击代码块右上角复制按钮。只复制该代码块正文，不含 Markdown 围栏和语言名，保留缩进、制表符、空行与尾换行。每个按钮独立显示 1.5 秒勾号反馈，重复点击重新计时；触摸范围至少 44×44 pt，并向 VoiceOver 宣告复制完成。
- 使用隔离模拟器的自有代码样本，在创作中心输入框通过产品原有粘贴控件核对结果，不发送消息或模型请求，不读取主机/真实用户剪贴板。

## 定位与修复

2026-12-03 23:55 至 2026-12-04（Asia/Shanghai），源码基线 `746ee01c13068158600ee287b26b50877776cd00` 加本轮工作区改动。

`ChatView.swift` 的 `messageContent` 原先对所有 outgoing 消息创建 `StatusIcon`，该视图把 `.sent/.received` 映射到 `checkmark.circle.fill`。创建条件现限定为 `.pending/.failed`，成功状态连子视图及其布局间距一起移除。

IM 的 `MarkdownLikeText` 与创作中心 `AIAssistantView` 使用同一个 `MarkdownCodeBlock`。复制按钮直接写入现有解析器提供的 `code`，无需重新解析显示文字；在本轮已有复制按钮改动上补齐 44 pt 点击区、连续复制反馈计时和无障碍公告。

沿用原有 Markdown 解析边界：CRLF/CR 先规范为 LF，复制保留解析后正文的缩进、空行与换行；本轮未更改围栏解析规则。

自有 fixture 复用 `--markdown-breaks-ui-test` 的正常 `RootView` 路径，仅在额外 `--markdown-copy-status-ui-test` 且 `MAICHAT_AI_TEST_ID` 为有效 UUID 时替换内存样本，不改变线上消息读取或发送。

## 构建与验证

- 复用 `.cache/ios-current`，workspace `MaiChat/ios/MaiChat/MaiChat.xcworkspace`、scheme `MaiChat`、Debug、jobs 4、`CODE_SIGNING_ALLOWED=YES CODE_SIGN_IDENTITY=- IPHONEOS_DEPLOYMENT_TARGET=16.0`。
- 本任务独立创建 iPhone 14 Pro Max / iOS 26.5 模拟器 `EA841917-03B5-4001-BAB2-DFF80BA1F392`。已安装并运行改动前现有 App，查看正常消息列表截图。iOS 27.1 runtime 仅支持 iPhone Duo，未用于本轮。
- `build-for-testing` 通过，日志 `.cache/ios-copy-status-20261203/build-for-testing.log`。
- UI 回归 `MySettingsUITests.testMarkdownCodeCopyAndSuccessfulMessageStatusInNormalTabs` 第三轮通过：1 test、0 failures、26.295 秒。正常 Root 路径进入 IM，断言等待/失败图标存在、成功图标不存在、复制点击区至少 44×44 pt；再进入创作中心用产品的受信任粘贴控件核对全部正文。第二次启动独立点击无语言代码块，核对前导两空格、不串块以及反馈自动复原。
- 前两轮未通过，原始日志保留：第一轮使用精确正文 label，未考虑生产视图把时间戳组合到同一个 label；第二轮对空输入框长按，触发了该输入框原有的语音手势而非编辑条。修正为包含正文的查询和“首次点按聚焦、再次点按显示编辑条”后第三轮通过。第三轮启动时 XCTest 默认处理了第二轮遗留的模拟器麦克风授权弹窗；本轮没有在真机进行该操作。
- 已查看第三轮五张关键截图和按 0.5 秒提取的录屏分段，IM 成功气泡旁无图标/占位，两个代码块复制反馈各自独立并复原，正常返回列表、切换创作中心和粘贴流程可见。录屏中的中途回到主屏来自测试主动终止/重新启动自己的模拟器 App，以验证另一个代码块；未宣称帧级闪烁专项验收。
- 模拟器构建及实际安装的 `MaiChat` 可执行文件 SHA-256 一致：`926e58c2054c3ee947ef0a2c7b5cf95fa744489780ac70fffd7c70fbc79e1b07`。测试实际进程 pid 为 48320、48665，见第三轮日志；运行产物来自 `.cache/ios-current/Build/Products/Debug-iphonesimulator/MaiChat.app`。
- 正常设备 Release 构建复用 `.cache/opus55-20261122/device-derived`，`DEVELOPMENT_TEAM=VLFG56JT33 CODE_SIGN_STYLE=Automatic IPHONEOS_DEPLOYMENT_TARGET=16.0`。该目录仅剩缓存，现有 native 脚本继续复用 `MaiAgent/build/vendor/mobile-agent-iphoneos-arm64-2c3ea62b0a00`。外层 Xcode `-jobs 4`，脚本内部原有 `cmake --parallel 6` 未修改。
- 设备首轮在原有 FFmpeg 依赖构建阶段失败，尚未到 App 签名。定点重跑获得 `vendor-build/lame-install.log` 的决定性错误：`install: .libs/libmp3lame.a: No such file or directory`；残留 `.la` 让 make 误认为静态库已完成，实际 `.a` 已缺失。仅对该生成的 lame 构建目录执行 `make clean`，再走原有 `build-ffmpeg.sh`，静态库已恢复；未改源码、构建脚本或依赖。首轮、定点诊断及重建日志分别为 `device-release.log`、`device-ffmpeg-retry.log`、`device-lame-clean.log`、`device-ffmpeg-r2.log`。
- 2026-12-04 00:16，设备第二轮 `BUILD SUCCEEDED`（`device-release-r2.log`）。正常 Release 产物位于 `.cache/opus55-20261122/device-derived/Build/Products/Release-iphoneos/MaiChat.app`，版本沿用 4.0.4（239）、arm64、iOS 平台。`codesign --verify --deep --strict` 通过；Team 为 `VLFG56JT33`，application identifier 为 `VLFG56JT33.com.kongshang.maichat`，profile 包含目标设备且有效至 2027-10-22。新构建可执行文件 SHA-256：`ac8f735a0868ef75ee904db8f492e18bdf066a4704858f016d081fe64b591d0b`。`artifact-review.json` 另记录本轮三个源码文件的 SHA-256；已核对 Release 二进制包含本轮复制按钮标识，未安装到物理设备。

## 验证边界

物理 iPhone `00008120-001E0DEC0263C01E` 只读查询显示 available/connected、iOS 27.2、Developer Mode Enabled；其现有安装仍为 4.0.4（239），运行 pid 7482（`device-existing-app.log`、`device-existing-process.log`）。未停止、安装或启动该真机的用户 App，不宣称真机验收通过。新构建虽然沿用相同版本号，仍为另一个未经真机运行的产物。本轮不覆盖 Android、横屏、VoiceOver 实际听读与真实双账号 IM 发送，状态验证来自隔离模拟器自有内存样本。

证据位于 `.cache/ios-copy-status-20261203/`。原始 r1/r2/r3 文本日志、失败轮次关键截图、第三轮五张截图、录屏和分段图用于本轮审查；失败轮次额外视频与自动诊断包已清理，未创建额外构建副本或传输分片。本任务创建的模拟器已关闭并删除，未触碰其他模拟器或物理 App。

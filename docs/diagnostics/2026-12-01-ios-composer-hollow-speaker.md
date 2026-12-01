# iOS 聊天与创作中心输入框空心喇叭

2026-12-01。用户先要求 iOS 聊天输入框喇叭改为空心，随后明确创作中心也改；查看效果后同意并要求安装。基底为已安装的 `fc559806`。Android 保持 dbbd 冻结。

唯一产品变化是 ChatView 的 ComposerView 与 AIAssistantView 的 AIComposer 各一处 `speaker.wave.2.fill` → `speaker.wave.2`。键盘图标分支、44pt 命中区域、18pt bold 字体、圆形底色、focus/动画及语音/键盘切换处理均不变，没有改录音、发送、权限或 ASR 行为。此类资源名修改无需增加模仿实现的测试，复用实际入口与既有回归验证。

raw ZIP 265,685 B，SHA256 `e537623783bb7d6fd0380aa6d9a87e52edf0643fe8eca877001437594e46330d`，6MF。Root 核验全部大小/哈希，两个 before 与本机和 fc Git blob 全等，全文替换验证每文件恰一处符号名差异。ChatView post SHA256 `02d52fb8609267dfdfb25b81ea6613c0f73121e3f79af62a808ce8c4c152ec24`；AIAssistantView post `cdf88ee50fe285cc58a030650ecb1d14768bcfa4d8503c0f6683c88f5b81317c`。

同场景 proof ZIP 84,441 B，SHA256 `0058ef41e0eb384988e827de407468ad56199920ed9aca88610827d79082b7e8`，22MF。Root 核验全部 payload 与两 post 绑定，8 张实际按钮图的大小/截图 SHA；亲看对照，亮暗两入口均清楚显示空心轮廓，截图区域尺寸同为 134×134 像素。Mac 保全完整同场景截图与录屏。两个入口均仅切换到语音模式再回键盘，未按住录音、未发送消息。

额外采集仅在 XCTest：baseline build/UI exit0 / 26.517s、42.660s；after build/UI exit0 / 33.549s、31.416s。最初一次 Xcode build service 失败 exit65 / 13.470s 的记录保留，包内说明其发生在 UI 之前，同源重跑通过，不改写为全程无失败。

终态已还原原测试源，MySettingsUITests SHA256 `6a54ed418017efb2eb9c206a8dadde14a7f2922e5a8d960a66d5f29924ad0abb` 与 Root Git 精等。普通 build exit0 / 18.093s；既有 `testConversationBarsCoverBottomSafeAreaWithLongContent` exit0 / 34.820s，XCTest 1过0失败（case32.459s，重复摘要行不多计用例）。采集用例与最终普通回归分列，不据此宣称真机已更新。

源包与同场景证据保存在 `.cache/ios-composer-hollow-speaker-20261201/`。模拟器验收结束时真机为 fc559806，保全该签包作回退；整合后交 Mac 正常 device Release、签名核验、同 bundle 更新及 install/launch/两次进程路径绑定，结果见下一节。Android/Cloud 背景/导航渐变及 Desktop 产品不变。

## 真机安装与普通启动通过

产品 exact `376a5d1d06c96c6ba7dd9d010152e126689c080e`，iOS tree `4c524cbe9e0f616eb2c8e8c016b75bd7c81f580e`。最终 safeproof 6,543 B、13MF，SHA256 `fbc2c835067f721ee5fd438553ae0df2cca85c31cf4038c41d6614457f145e12`。Root 核验全部 payload 大小/哈希、三棵 Git 树与两处 committed post、6 Skills 对 exact Git 原文大小/哈希、新签名可执行文件与安装输入/摘要绑定，以及 fc 回退 SHA 对此前已核安装记录的关联。

正常 arm64 device Release exit0 / 109.164s，strict signature exit0，原 team/profile/keychain groups 一致，私有 host 标记 absent；输入可执行文件 99,199,616 B，SHA256 `9f5ec8f7bc586bed7548b952dbd8f0416076b7689c381d6d82653faac28003aa`。此前 fc 可执行文件 SHA256 `dd8dc4abcefdb3b977b41b099977d49dae9075b515c98860ce0f9c1faa03cb74` 的签包已保全。

同 bundle 覆盖安装 exit0 / **56.167s**，普通启动 exit0 / **0.451s**。安装路径变化，启动返回路径匹配新安装位置，两次进程查询回执均命中新路径和 PID **16274**。安装前后版本仍为 4.0.4/239，更新证据使用可执行文件 SHA、install/launch、新路径与 PID，不以版本号代证。

该轮真机更新到 376a5d1d；后续仅恢复 iOS 资料页、scrub 和菜单整合的 `254e1fa6` 已完成覆盖安装，继承两处空心图标，最新状态见 [iOS 三项恢复交付](2026-12-01-ios-three-ui-resume.md)。图标空心效果和两个入口语音/键盘切换的验证来自此前两 theme 模拟器实图与用例；本轮真机验收覆盖安装和普通启动，不宣称真机已复测全部语音流程。未卸载清库、未触发真实录音/消息/模型/上传任务，未读取用户容器内容或做逐字节数据审计。Android tree 保持 `8b1fe34eccfcabdd8d84c946c1bb134a6f145e5a`，对应 dbbd 冻结。

完整 Mac 记录见 [空心喇叭真机回执](2026-12-01-ios-composer-speakers-device.md)；核收文件在 `.cache/ios-composer-hollow-speaker-20261201/device-installed/root-verified/`。

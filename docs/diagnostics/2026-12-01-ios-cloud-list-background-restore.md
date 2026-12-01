# iOS 云盘列表恢复原页面底色

2026-12-01。用户在已安装 `4bee2025` 后反馈云盘背景；Mac 明确提出“文件列表整片浅蓝恢复原页面底色、保留图标渐变”，用户回复“继续”。本轮仅修改 iOS 云盘列表页面底色，Android 按用户要求冻结；配额卡、导航栏高度、底栏透明度与图标渐变不在新增修改范围。

## 精确源差异

唯一产品文件 `MaiChat/ios/MaiChat/MaiChat/CloudDrive/MaiCloudDriveView.swift`：将 `.background(CloudDriveStyle.page)` 恢复为 197 使用的 `.background(AppAppearance.groupedPage)`，删除无用 page 色值，并同步两行注释。既有 card/soft/outline/action/progress 角色、媒体内容、手势、CloudModel 与业务处理不变；不修改共享生成 token、Core、Network 或 RootTint。

raw review ZIP 18,058 B，SHA256 `07d50e9c30281abbefda63139b07fe0186bca61fdf21309079f97bccb74d409e`，3MF。Root 核验全部大小/哈希，before SHA256 `390f455b734dc315211dc64dce7567d347740c329b3ac42919a7df8744fedde5` 与当前基底及 4bee Git blob 全等，after `9a613c9731dc3761a4ef9afa8368e3bfba09ee1645bfb9cdb463e47dbfac29b4` 精等。Root 以精确字符串替换重建预期 post 并全文比较，确认没有其余变更。

## 同场景与最终普通验证

同场景 proof ZIP 2,349,921 B，SHA256 `e94835995e0352c108f97c0103aeaa19747793bef84d6c7832a8db1ae1d7c8d3`，20MF。Root 核验全部 payload 大小/哈希、8 张实际图各 5 个边缘点（共 40 点）及截图 SHA，亲看整组前后对照和浅色根目录/深色子目录原图：

| 同一列表背景 | 修改前 | 修改后 |
|---|---|---|
| 浅色根目录/子目录 | #EEF8FF | #F5F5F5 |
| 深色根目录/子目录 | #0D1D2A | #0A0A0A |

底部选中云朵仍为实际多色渐变，卡片保持原配色。额外截图仅来自临时 XCTest 采集，产品始终普通路径；测试源已还原。最终普通 build exit0 / 20.622s，普通 `testCloudRootAndContactActionRemainReadableInBothThemes` exit0 / 30.005s，XCTest 1 过 0 失败（case26.226s，不把重复摘要行计成多个用例）。正常 App debug dylib SHA256 `5c116402f3879125faa633d7b7eadf1d66bfe10aa5299fb18f67719266d70cf0`；正常测试 binary `fd991c1ed421b83d590504d35697dfd0b7d061e5179dd3195d3dafa9be5374ca` 与先前已核普通测试产物精等。

前后额外采图构建/用例分别 38.214s/35.503s 与 24.640s/29.760s，均 exit0；与最终还原测试后的普通产物分列，未冒作真机验收。全部绑定同一 after SHA。完整源和 proof 在 `.cache/ios-cloud-list-background-20261201/`。

## 交付边界

Android tree `8b1fe34eccfcabdd8d84c946c1bb134a6f145e5a` 保持 dbbd 冻结，Desktop 产品亦不变。模拟器验收结束时真机为已安装 4bee，并作为回退保全；随后按 exact 正常 device Release、签名核验及同 bundle 更新，最终安装结果见末节。模拟器使用 owned 样本，无真实云盘上传下载、认证或付费任务。

## fc559806 设备前置阶段回执

产品 exact `fc5598068b429e1ed577c9e4be48b73ef3ce6172`，iOS tree `da93b30e6d076d65eb4c5ad3d9597e92689ff538`。阶段包 4,750 B、8MF，SHA256 `e5033e912e0bc7c06d7c3642e5e3bd11f6a10f5aef81a36719cfd358a2e8e322`；Root 核验全部 payload 大小/哈希、三棵 Git 源码树、单文件 afterSHA、6 Skills 对 exact Git 原文的大小/哈希，以及回退可执行文件对已核 4bee 安装回执的绑定。

正常 arm64 device Release exit0 / 100.941s（iphoneos27.1 / min16）；strict signature exit0，原 profile/keychain groups 一致。签包内可执行文件 99,199,616 B，SHA256 `dd8dc4abcefdb3b977b41b099977d49dae9075b515c98860ce0f9c1faa03cb74`。105 个 bundle 文件的清单摘要 SHA256 `a10236dc9c3fc77bfaf38eba144f951ec47696451d5265613ad329465cd8e742`；该摘要和 Mac 回执已核收，完整签名产物在 Mac 保全，不称 Root 独立审计了全部 105 文件。

首次安装前目标应用查询 exit1 / CoreDevice4016，受信任连接/设备服务不可用。配对记录存在，但 tunnel unavailable，USB 检查未识别目标。因此该次未调用 install/launch，当时最后已验证实装仍为 4bee，回退可执行文件 SHA `249c932c...` 与既有回执一致。Mac 请用户接线解锁；等待期间不重复 probe、不重建/重签，也不卸载清库。Android 仍冻结，原失败记录保全。

Mac 原始阶段说明见 [设备前置记录](2026-12-01-ios-cloud-list-device-preflight.md)，完整核收文件在 `.cache/ios-cloud-list-background-20261201/device-preflight/root-verified/`。

## 真机覆盖安装与普通启动通过

用户再次明确要求安装后，Mac 复用上述 `dd8dc4ab...` 原签名包，做一次新受保护前置并同 bundle 覆盖更新。最终 proof 8,391 B、17MF，SHA256 `c43a101933bf0737a589e7200b000ad2697283522b4109776caafd274150ba83`。Root 核验全部 payload 大小/哈希、exact 三棵 Git 树、post SHA，以及候选/构建摘要与前置阶段记录语义精等；回退 SHA 与此前已核 4bee 安装产物一致。

新前置 exit0。安装 exit0 / **56.955s**，普通启动 exit0 / **0.368s**，输入可执行文件 SHA `dd8dc4abcefdb3b977b41b099977d49dae9075b515c98860ce0f9c1faa03cb74`。安装路径已变化，启动返回路径匹配新目标，启动后 3 秒及再过 5 秒两次独立查询均命中新路径和 PID **16241**。安装前后仍为 4.0.4/239，以产物 SHA、安装/启动、新路径和 PID 绑定作为更新证据。

该轮真机更新到 fc559806，列表背景修正版的正常安装与启动已闭合；后续仅修改两个输入框喇叭的 `376a5d1d` 也已完成真机更新，保留本轮列表底色修正，当前状态见 [空心喇叭交付记录](2026-12-01-ios-composer-hollow-speaker.md)。原 4bee 签包及首次 4016 前置失败继续保全。没有卸载清库、真实上传/模型任务或读取用户云盘文件；未做用户容器逐字节审计。颜色/根目录/子目录验收来自同场景模拟器图，真机本轮验证覆盖更新与普通启动，不冒作真实云盘数据功能 E2E。

Mac 完整记录见 [底色修正版真机安装](2026-12-01-ios-cloud-list-background-install.md)，核收文件在 `.cache/ios-cloud-list-background-20261201/device-installed/root-verified/`。Android 仍为 dbbd 冻结，本次未改产品源或重建 Android。

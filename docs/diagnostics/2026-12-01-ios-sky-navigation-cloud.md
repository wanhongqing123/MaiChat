# iOS 导航渐变图标与独立云盘天空蓝

2026-12-01。基底 `197fc9f3e9d461b0889a3233541aa881f300b943`，当时真机已安装该版本；本记录随新的四个 UI 与一个测试文件整合。Mac 负责普通构建、运行、实图与真机消费，Root 负责核收、审查和统一提交。

用户最终纠正为仅改变顶部操作图标、底部选中图标，并要求天空蓝渐变。早先整栏蓝背景/标题 proposal 在提交和安装前已撤销，旧 42MF 与原始失败/回归记录保存在 `.cache/ios-navigation-cloud-sky-20261201/final-review/`。本轮没有带入旧 `AppPageTitle` 或导航背景 helper；栏背景、标题、分隔、未选中灰、composer 背景、Root 路由与状态保持 197 基线。

## 接收与实现

收到新 raw ZIP 2,030,232 B，SHA256 `85f9d84bb3ea3004ed9ccbd20a97dfbd99002b633ff9eeb51514d97982e0e74f`。Root 验证五个 before 的 SHA 与本机当前及 197 Git blobs 全等，五个 after 均与 manifest 全等，按 guard 落源；独立只读审查未发现业务、回调、生命周期或范围阻断。完整源与回执位于 `.cache/ios-navigation-cloud-sky-20261201/icon-only-review/`。

- RootView 定义实例使用的导航 glyph 渐变：light `#1597d4→#2563db`、dark `#67d4f5→#79a9f7`，纵向；底部仅选中图标使用，徽标、未选中灰和点击容器不变。
- Chat/AI 顶部操作 glyph 使用同一渐变；远控邀请/连接中及不可用状态继续使用原红/灰，按钮背景、权限和处理函数不变。
- UIKit native back 只覆盖 glyph，保留原生标题、文字、背景、命中容器和返回行为。注册两种 trait 资源并保留 UIImageAsset 关联，但**本轮两个主题的实际 native back 样本都使用显式亮色渐变备用图**；它有真实纵向渐变且图标对比至少 3:1，不宣称原生暗色资源已自动重映射。SwiftUI custom glyph 已使用各自主题端点。
- 云盘独立使用浅蓝页面、白卡片、蓝色动作/进度；暗色对应蓝色面。配额卡柔和渐变和轮廓只在原卡片后方绘制，保留原 padding/手势/命中；媒体像素、正文和危险红不变，不改 CloudModel/worker/网络/权限。
- 唯一 test-only delta 将原 bars 槽的 scroll 目标从 AX firstMatch 改为可命中、非隐藏 drawer、宽度大于屏幕 80% 的正文。原失败中 drawer 位于 x=-335.3；全部原 safe-area/swipe/composer/tab 断言保留。没有改产品来绕过该测试。

## 实际验证与边界

Mac 私有 owned UI fixture 的两 theme / nativeBack / plus 开关 / Chat 返回 / AI 抽屉 / Cloud 进出同槽 exit 0 / 47.955s，16 张实际图，未触发真实认证、模型或云盘传输。CloudModel 始终普通代码；最终临时 fixture 全文还原并 touch，正常 build-for-testing exit 0 / 19.601s，私有 gradient/旧 Cloud fixture 方法符号 absent。私有图与正常产物分别绑定，不把前者冒作普通 App 全路径验收。

实际像素记录：light 上下栏背景修改前后均 `(250,250,250)`，dark 均 `(17,17,17)`；选中 glyph 的 distinct blue colors 分别 410 / 343，证明不是平涂。Root 亲看包内两 theme 消息列表、native back、云盘实际截图。Generic composer helper、Root 路由片段、AppPageTitle 原字节、原 native bar 背景/标题/tint 比对通过；没有改 Core、Network、Android 或 Desktop 源。

最终正常回执包 8,842 B，SHA256 `3ee2da6da2c88ed63ecb53e09d0283f6a9c31c13269c8c2b7967d97574290e6a`，Root 核验 12MF 和五个 post 与已审 proposal 全等。三个原正常 UI 槽一起执行 exit 0 / 79.160s（XCTest 3/0，case total 75.589s）：完整 bars 安全区/滑动/composer/tab 32.207s；Cloud 与联系人动作两 theme 24.061s；快速 tab 取消 19.320s。正常 App debug dylib SHA256 `94537d0b12358282ec13ed7f959b145ad9aa6e6cfc130c6bdb3bc8ddec0f2b67`，UITest binary `fd991c1ed421b83d590504d35697dfd0b7d061e5179dd3195d3dafa9be5374ca`，均无私有 fixture 符号；完整回执与 Mac 诊断原文保存在 `icon-only-final/`。

此前 197 同 bundle 安装及旧 D4/979/失败证据保持保全，不以未变的 4.0.4/239 版本号代替输入产物绑定。用户原会话、真实云盘传输及付费任务不在这些 owned 样本验收范围内。

## 真机更新：安装前设备服务阻点

新产品 exact 为 `4bee2025bad0f45a8e02ea51fc15c6b8823915f2`，iOS tree `be09971f5d5d9f2ad597444d66ff912b4a5dedef`。Root 核对五个 committed blobs 与已审 post 全等；MaiAgent / Network 树与 197 全等。

阶段 safeproof 已实际核收：3,645 B，SHA256 `7f54e338c5db1bc23fbdd0519f12768233e26783e254e5aebc918a669362fa4f`。Root 核验全部 6MF 的大小/哈希、三棵源码树、6 Skills 与该 exact Git 原文的大小/字节哈希，以及回退可执行文件与先前已核 197 记录一致；解包保存在 `.cache/ios-navigation-cloud-sky-20261201/device-preflight-4bee/root-verified/`。

回执记录正常 device Release exit 0 / 108.433s（iphoneos27.1 / arm64 / min16），strict signature exit 0，原 profile/keychain groups 一致，私有 fixture 标记 absent。签名包内可执行文件 99,200,480 B，SHA256 `249c932c2972e2e4ce720d9f1b6c64986ec1bcb5c2464f03217e698a32ad6387`；旧 197 回退可执行文件 SHA256 `de81eb6ea5a77eabbfb2f2758e036795850a5b07f90f8b21ef5187f3b3062101`。105 项 bundle 文件的清单 SHA256 为 `9d643112427fa5ce75fccbebebe40c435211f98a39412796fac1e1c45ced92f1`；此包只提供该清单摘要和 Mac 签名核验回执，完整签名包仍在 Mac 保全，不将其描述为 Root 独立逐文件核验了全部 105 项。

首次安装前 immediate apps 只读检查 exit 1 / CoreDevice 4016：trusted remoteServiceDiscovery / power / services assertion 不可用。因此当时没有执行 install，没有停止或替换手机 App，手机仍为 197。Mac 请求恢复 USB 连接/解锁条件；等待期间保全原失败、不重复 probe、不重签、不卸载清库。该前置阻点随后恢复，成功回执见下一节，原失败没有改写。

## 真机覆盖安装与普通启动已闭合

收到用户再次明确“安装到真机”后，Mac 做一次新受保护前置并复用同一签名包，未重建/重签。最终 safeproof 7,859 B、18MF，SHA256 `a5b4a396216149353a59a26a0cf7d0d7b32f5e1c2d0d1b66be6ea5459eb10314`。Root 核验全部 payload 大小/哈希、exact 三棵源码树、候选摘要与此前已核 ready 包完全一致，以及安装/启动/两次进程记录的交叉绑定。

新前置 exit 0；同 bundle 覆盖安装 exit 0 / 63.450s，安装路径变化，输入可执行文件仍为已保全的 `249c932c...`。普通启动 exit 0 / 0.711s，返回路径匹配新安装路径；启动后 3 秒及再过 5 秒的独立查询均命中新路径与 PID **16155**。安装前后版本仍为 4.0.4/239，更新依据是产物 SHA、实际 install/launch、新路径和进程绑定，不依赖版本号。

没有卸载或清库，旧 197/D4/979 签包与原 4016 失败保全；未读取用户 DB/内容/密钥/进程内存，也未逐字节审计用户容器，不宣称所有用户数据已做完整性审计。该轮真机更新到 4bee。后续云盘背景反馈明确为列表页面底色，已由 `fc559806` 恢复原底色并完成新一轮真机更新；当前状态见 [列表底色修正与安装](2026-12-01-ios-cloud-list-background-restore.md)。图标渐变及卡片样式保留。

完整 Mac 记录见 [真机安装回执](2026-12-01-ios-4bee-device-install.md)，Root 核收文件位于 `.cache/ios-navigation-cloud-sky-20261201/device-installed-4bee/root-verified/`。

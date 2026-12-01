# 仅恢复 iOS：资料页、视频拖动预览、IM 菜单

2026-12-01。用户先明确“先这样吧”，保全未交付工作；随后再次明确“安装到 iOS 真机”，仅恢复本次已验 iOS 三项的整合/签装。Android、Qt、新共享 Skill 继续暂停。本次不把其它端 WIP、嵌入 Skill 或未过测试顺带交付。

## 源与暂停边界

基底为最近已安装的 `376a5d1d06c96c6ba7dd9d010152e126689c080e`。只合入最终三份 raw，七个路径互不重叠：4 个产品文件、3 个 UITest 文件。Root 核验 source/proof 六个归档 SHA、全部 45MF、七个 before 与当前及 376 Git blob 全等，post 与既定最终 SHA 全等；早版 profile、旧两路径 scrub 不合入。

| 组 | 最终源包大小 / SHA256 |
|---|---|
| scrub（含取消守卫、Cloud 触摸修复） | 50,409 B / `37d19254c36d775fe7c7b5a6bbea150b531e72da36ca2cc3a73f5465e495362f` |
| 好友资料 | 20,446 B / `3da40dd6e66390da9e8d4d6c7337e1f07e6e24554fa0e955435efe56830c0c5c` |
| IM 菜单 | 272,743 B / `6bee1c4cfbab05deeadceec0d08e68ad6cf30adc15637eedcc875f45ef2783f1` |

Root 在应用前后对暂停快照内 15 个工作文件重新核 SHA，全等。Android b9a 仍仅在 owned ARM，增强 marker/probe 未完成的状态不变；Qt/AppLog 本机读取与 shared builtin-files 尚为未提交未验证 WIP。当前提交不包含这些内容，MaiAgent/Network 的 Git 树仍为原已验版本，iOS 必须从 Git exact 构建，不能使用 Root 脏工作树的 Skill 文本。

## 三项行为与证据

- **好友资料**：只给“发消息”实际按钮增加局部主题天空蓝渐变和按压反馈，“复制”文字显式蓝色；页面背景、危险项、联系人/粘贴板与 onMessage 路由不变。最终普通 build/UI exit0 / 31.029s、30.087s；两 theme 实图与采样记录保全，Root 已亲看对照。最小采样文字对比分别 4.71 / 7.85，按钮高度保持同场景 99px。proof 952,883 B / `efa94c8bc745b1ca1568295bf1b69d261a155d8d37f9f08d5d7866046164b39e`。
- **IM 菜单**：唯一“远程排障”项及其省略号/state/sheet 移除，独立远程桌面按钮与原权限/状态保留；测试改用稳定 `chatRemoteDesktop` 标识并断言旧 menu 不存在。普通联系人横屏双栏、竖屏详情、图片长按定位三路各过，7.807s / 8.911s / 13.069s。该批 combined suite 曾有独立播放器定位失败，保留原边界，不将整批写为全绿；播放器后续单独修复。proof 57,495 B / `4445bf893dc77f09414bc177be9d15341e6647f50cd94728d027c55d70dfff39`。
- **视频拖动**：按住时原生滑轨位置直接跟随手指，时间立即显示目标，预览只保留最新位置并每150ms限频；松手用原精准 seek，原播放/暂停由原核心维持。停播/换页/倍速/重播取消旧预览；Task 在 sleep 后、修改状态前再次检查取消。Cloud 分页器仅关闭 `delaysContentTouches`，让视频控件先接 DOWN，再沿用原触摸期禁止翻页逻辑；旧同槽“拖动进度条不能切换媒体”失败保留，修复后通过。

最终 scrub proof 733,038 B / `873e02f441503ff2a700340c32df8f223119de617345c420f3619b742aeab475`：普通构建 41.246s / 40.989s 均 exit0，两批 UI 3/0（72.014s）及4/0（76.947s），覆盖 localhost Auth/TLS 真 Range、拖动留页/停播重开、暂停 held 前画面/时间以及相关 IM/Cloud 页面。Root 已查看暂停按住图。旧 bundled 20s 片重复两段时间码，该图内05.600对应第二段，不能误当 UI 0:15 不符。

**验收边界**：Cloud 用例证明真 Range 播放、触摸/翻页隔离及停播重开；held 画面/时间与反向断言来自本地播放器。不能把这些归档写成“唯一时间码 Cloud 精确落点全面通过”。回执提供 source bindings、退出码和耗时，未提供新 device 签名产物或安装 binary hash；真机 install/launch 仍待后续回执。

## 交付

原归档及 Root 核验、七个 post 全文保存在 `.cache/ios-resumed-three-20261201/`，整合绑定为 `integration-binding.json`。交 Mac 按正常 Release、签名/profile/Skills、同 bundle 覆盖更新及两次新路径/PID 复核，保全 376 签包。整合时最近已验证实装为 376，后续成功结果见下一节。Android/Qt/新 Skill 的暂停不因此解除，不分发或安装其新版本。

## 真机更新与普通启动已完成

产品 exact `254e1fa613457d3500eec6edc490cbaab618f291`，iOS tree `aa7f1c68b1ef3f64ad7eed760654c67e43ecf5cd`。最终 safeproof 7,964 B、15MF，SHA256 `2923195b2391de139ca7ead86f9cbf798a0c927e54492a08149d69c17dc0d541`。Root 核验全部 payload 大小/哈希、三棵 Git 树、七个 committed posts 与整合绑定全等、6 Skills 对该 exact Git 原文大小/哈希、376 回退产物与此前已核回执一致。内嵌 builtin-files 仍为原 5,993 B / `2f9eda6a...`，未包含暂停的 WIP Skill。

普通 arm64 Release exit0 / 114.688s，strict signature exit0，原 team/profile/keychain groups 一致；输入可执行文件 98,974,976 B，SHA256 `66d79d21df3b82fc14d6a9a79d5568b381cb2a23d5cf16701434a888fe233e2a`。105 文件的 bundle 清单摘要 SHA256 `3de9eebca9e651c0966cc17f7a9e0f7712a093046ce6ddeac2b9173c5c171362` 由 Mac 核验，本包提供该摘要与回执，不称 Root 独立逐文件审计了完整签包。

同 bundle 覆盖安装 exit0 / **59.134s**，普通启动 exit0 / **0.444s**；输入签名可执行文件与 install/launch 摘要绑定一致，安装路径已变化，启动返回新路径匹配。随后两次独立 process 查询均命中新路径和 PID **16425**，原生回执与脱敏结果相互一致。安装前后仍为 4.0.4/239，未以版本号代替产物与运行进程绑定。

**当前 iPhone 已更新到 254e1fa6。** 376 原签包及早先失败记录保留；没有卸载清库、读取用户 DB/内容/密钥/进程内存或执行真实模型/上传任务，未做用户容器逐字节审计。视觉与交互证据保持上述模拟器范围，真机本轮覆盖正常安装与启动。Android、Qt、新共享 Skill 仍暂停，Root 再核暂停快照 15 个源文件 SHA 全等，未编译、分发或安装这些 WIP。

完整 Mac 说明见 [三项 iOS 真机安装](2026-12-01-ios-scrub-profile-menu-device-install.md)，核收文件在 `.cache/ios-resumed-three-20261201/device-installed/root-verified/`。

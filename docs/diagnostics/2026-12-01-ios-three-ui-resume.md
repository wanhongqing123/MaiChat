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

原归档及 Root 核验、七个 post 全文保存在 `.cache/ios-resumed-three-20261201/`，整合绑定为 `integration-binding.json`。交 Mac 按正常 Release、签名/profile/Skills、同 bundle 覆盖更新及两次新路径/PID 复核，保全当前 376 签包。未收到安装结果前，最近已验证实装仍为 376。Android/Qt/新 Skill 的暂停不因此解除，不分发或安装其新版本。

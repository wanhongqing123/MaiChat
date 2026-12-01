# Mac 会话页缓存与图片外框：独立 consumer 验证

日期：2026-12-01。源码：7c7e79c1c4e1e42d344fd893c1aafc0bbd708bf9，parent 1864367dd27c28e351ff494d476eb4728087e834。macOS 27.2 arm64，Qt 6.12.0，普通 Release、最低目标 14.4。

复现：在创作中心左侧依次切换五个富文本/工具会话、二十个轻文本会话并切回首个；再超过二十页，检查 LRU 回收与草稿；后台消息与已完成消息变化必须更新。图片打开后缩放、拖动、改变尺寸并关闭，外框应为白色，原始像素与 opaque/alpha backing 独立，沿同一原生窗口完成动画。

review ZIP 501603B / SHA256 692359560cd9711ec1efc7dab3a17e2d054445aa04377f37b5657d979a544c34。11 文件 parent/after/Git/checkout 全等，验证后再次核等。186 普通 App 与相关测试程序已保全；本机没有产品源码修改。

普通 maichat/Markdown/Agent/Main 四目标构建 exit0，30.230s。Cocoa Agent cache 15 passed/0 failed/0 skipped（11.616s）；Cocoa Main image/sidebar 16/0/0（16.504s）。Markdown 离屏全套 36/0/0（0.495s）。正常 App 在全新 owned HOME、禁止网络及读取用户 App 数据的环境下 --smoke exit0/3.755s，运行 PID64254，App SHA256 a9b08de8919780f18beb5e5456d5d78aec2fd13d5ecd481cf1f6b0b283cf5812。

Mac 样本实测：五个重会话返回72.497ms/含paint75.278ms，二十个轻文本会话返回3.252ms/含paint6.416ms；均 retained=1。MainWindow 实际侧栏点击返回84.034ms/含paint88.490ms。五重会话 cold258.176ms/含paint277.437ms，首次打开成本仍在。这些是自有临时 SQLite 样本，不能当作用户原库测量；Mac private-memory 计数器返回-1，未声称本机 RAM 数值或前后提升比例。

图片原生测试逐像素验证白色 shell、原 opaque/alpha canvas 及源像素；zoom/pan/close/native-window identity 通过。已亲看会话切回、synthetic 四色 fit、原生同窗 settled 及过渡截图。20页为当前1+inactive19；256MiB 是非活动页保守估算预算，并非进程实际内存硬上限。

单独保留边界：Markdown Cocoa 全套运行在现有 actionPopupOutsidePressDismissesWithoutChoosing 的嵌套 ActionPopup::exec/QCocoaEventDispatcher 处不返回，采样后只终止 owned fixture（SIGTERM，121.198s），不算原生全套通过。用保全的186原二进制及同slot/Cocoa独立复查12s也未返回，随后只终止该测试；本轮没有猜改菜单产品代码。该用例在本轮离屏全套通过。原日志、采样及停止回执均保留。

未读用户数据库、偏好库或真实会话，未执行真实任务/模型/审批；未停换用户 App、未安装、未发布或改动501资产/tag。owned transition capture 中有系统覆盖层的画面仅保留在本机，不进入对外 proof；选送图片仅为检查过的 synthetic pixmap 或 owned sidebar。Windows DPI/字体及现场原库未在 Mac 代验。

Root 接收核验：证据包296,756字节，SHA256 `42dd3fc36270f82702d35e866ea0697bc0e14745d4ecd8b706a9176266525138`；20项内部清单大小/哈希全部匹配，验证后11个源文件哈希与7c7e79c1的Git blobs全部匹配。Root已查看三张选送的owned/synthetic截图，并将Cocoa Markdown挂起及186对照结果保留为明确边界。本记录的提交仅合并诊断证据，不更改受测产品源码。

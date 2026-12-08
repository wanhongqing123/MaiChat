# iOS 250：横屏顶栏、链接样式和真机安装

日期：2026-12-08，Mac 本端负责。基线 `9a89407a2`；本记录随本次产品提交一起冻结。正常 Release 4.0.4(250)，非 UI 夹具版。

## 操作与预期

- 创作中心横屏展开“对话”，对照左目录与右正文顶栏下边线；左右横屏、收起再展开后应同高，回到竖屏输入正常。
- IM 与创作中心显示命名 Markdown 链接，浅色/深色下均用蓝色、无下划线；点击目标与复制文字不变。
- 按用户授权在连接的 iPhone 覆盖安装，保留现有数据，正常启动并读回版本、安装目录和运行进程。

## 定位与修改

左目录顶栏原为 60pt，正文为 54pt。公开 scene 方向 API 驱动的同一原生页面在改前实测 maxY 60/54，0.5pt 对齐断言失败；两边改为现有 `RemoteIMBarMetrics.headerHeight`（54pt），共用分隔线实现。

链接颜色统一来自 Presentation 的 typography/appearance：浅色 #0066cc、深色 #66b3ff，所有外观样式共用该链接色。iOS 行内样式清除 underlineStyle，同时保留 URL 属性。UIKit 缓存的聊天 HostingController 显式继承 openURL 环境，沿用宿主链接路由。

方向驱动仅在 DEBUG 模拟器自有夹具中启用；生产真机不带方向或链接拦截行为。链接测试只拦截自有 example.invalid 目标，不请求模型或外网。

## 验证

复用 `.cache/opus55-20261122/` 构建目录；证据保存在 `.cache/ios-assistant-header-20261208/`。

- `scene-red.xcresult`：原 60/54pt 高度失败。早先仅设置 XCUIDevice 的尝试没有使 App 真正横屏，属于测试驱动问题，未当作产品定位证据。
- `green.xcresult`：新横屏槽与既有长正文底部安全区槽 2/0。其 app.screenshot 方向画布不完整，未当作完整横屏视觉验收。
- `display-green.xcresult`：改用真实横屏 scene、对应设备方向与全屏截图，新横屏槽 1/0。两边 y=0、height=54pt，左右方向及收起重开均对齐。已查看完整横屏截图，横线连续，无旧的 6pt 台阶。
- `link-policy.xcresult`：链接文字、URL、颜色、清除旧 underlineStyle 的语义回归 1/0。
- `link-ui.xcresult`：浅/深色 × IM/创作中心四条点击路径 1/0；目标精确为自有 URL。已查看浅色 IM 和深色创作中心截图，蓝色无下划线。
- Presentation 生成器现有 6 项测试通过，所有样式浅/深色的对比度守卫通过。
- `device-build.log`：正常 Release 构建成功；codesign deep/strict 通过，签名 profile 包含目标 iPhone。

## 真机实际回执

2026-12-08 13:44（Asia/Shanghai）经 USB 对已配对 iPhone 14 Pro Max 成功覆盖安装，无卸载或清数据。

- 设备读回：`com.kongshang.maichat`，4.0.4(250)。
- 安装目录：`/private/var/containers/Bundle/Application/0EE9B81C-9E54-47BD-B2FA-B0879716854D/MaiChat.app/`。
- 正常无参数 launch 成功，PID 26887；间隔两次查询均为该 PID 与该目录下 MaiChat 可执行文件。
- EXE 99,653,504B，SHA-256 `35d5e56d6ecca1cea949a21975055ac496cdaa96ed236288945d10f46242e845`。
- Core framework 2,219,840B，SHA-256 `c76da42cdea574852887b354325879e7664996fd94a3790f471ba20e66a3baea`。
- 已查看 `device250-normal.png`：真实消息列表正常，原会话和未读仍在，顶部“消息”标题已去除、日期按当天时分/非当天日期显示。该截图不冒充真机四条链接/旋转手势验收；这些路径本轮实际在模拟器原生页面通过，真机具体手势尚未重新操作。

前一版 249 虽已安装，但锁屏阻止正常启动；本次 250 的 PID 回执独立取得，不沿用 248 的运行进程。250 累计包含 249 原生 Markdown/CJK 加粗星号修复。

Android 仅同步生成色值，私有渲染器、裸 URL 下划线与 JNI/原生 UI 由 Windows/Android 端消费和验收，当前没有本轮 Android 通过回执。未替换用户运行中的 macOS App；未变更已发布 5.0.6 资产。

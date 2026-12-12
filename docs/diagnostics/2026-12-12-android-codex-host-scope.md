# Android Codex：复用原 IM / 云盘工具的调用作用域

2026-12-12，Windows/Android 端。本记录仅覆盖普通宿主工具接口，完整 Codex App 接入仍在进行。

## 操作与预期

Codex 的原始实时调用携带账号、登录代际、会话和工作区作用域。使用普通 IM 发送与云盘下载/上传实现时，不为查找工作区创建 `AIAssistantController`；Stop、退出或账号变化使原调用失效后，不得继续执行排队的发送或上传。

## 实现

- 新增普通 Java `MaiChatToolScope`，由宿主校验原始调用票据，JSON/历史不能授予权限。
- `MaiChatIMTools.executeScoped` 复用原账号查询、历史查询与发送代码；媒体路径来自捕获的作用域，在本地复制、解码/视频准备和实际发送前复核。原入口保留原工作区行为。
- `MaiCloudDriveAgentTools.executeScoped` 仅接首批获准的五个云盘工具，复用原 `MaiCloudDrive`、上传任务表、检查点及缩略图准备。账号查询与传输等待使用 application Context，无需 Activity 或自研 Agent。下载仍只创建工作区内的新文件。
- 云盘请求开始、等待和返回时检查原调用；图片准备结束到原上传入队之间再检查。已经正常受理的持久上传仍属于原账号传输任务，不复制第二套状态。

## 实际验证

源码基础 `bf36a012a4e34c238aaf262e57c0ef29536b3693` 加本检查点；CodexAgent 固定 `02eee6f1e3a4f88b7949e09a0f10147b719bca00`。

自有 Robolectric 文件/账号/传输 fixture，无真实 IM、云盘或模型请求。四组最终 11/0：媒体发送 6、云盘作用域 3、原图片准备 1、原准备结果交接 1。覆盖原附件 MIME/大小限制、作用域发送、解析期间撤销、作用域下载、请求前撤销和图片准备期间撤销；保留原图片解码失败及一次交接合同。

证据在 `.cache/android-video-scrub-20261201/`：`codex-tool-scope-media-red-*`、`codex-tool-scope-media-green-*`、`codex-cloud-native-scope-red-20261212`、`codex-cloud-native-scope-green-20261212`。新增 API 前的编译 RED 保留。媒体首个正控错误地期待附件加配文仅一条，实际两条；修为检查两条及原配文，原失败 XML 保存在 `.cache/android-codex-20261212/scoped-media-first-result.xml`，未改产品行为。

## 尚未验收

这不是完整 App 接线或用户体验验收。JNI / APK 内 Rust 库、真实账号工具环境、同一个 ToolHost 对两后端的绑定、凭据刷新、Creator 入口及实际真机界面仍需后续验证。未操作 iOS，未修改桌面 5.0.10 发布或用户正在运行的应用。

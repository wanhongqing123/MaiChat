# Mac 消费正式 Creator 共用行源码与后台验证

2026-12-09，macOS 27.2 / arm64，复用 `.cache/remote-tool-cards-20261202/build`。收到 Windows 正式来源提交 `3f88b01cf660d7f8a02bce16086adc8d7292fd58` 后，从 `55fc8914a` fast-forward，构建时 tracked 工作树干净，没有覆盖他人未提交工作。

## 输入与构建身份

收到的冻结输入 JSON 原件位于远程 IM 文件 `144115251414105953-1796760942-93552603.json`。15 个文件均与正式 commit blob 字节相同；Windows raw SHA 其中 11 项直接精等，另外四项为 CMake、Remote history test、shared row test 和诊断文档，逐字节只差 CRLF/LF，转换后 15/15 精等。没有将换行差异当成代码差异，也没有声称两平台 raw SHA 全相等。

正常 `maichat` 与 14 个相关目标后台增量重构建退出 0；Release、LOCAL_PREVIEW=OFF、USE_FAKE_CLIENT=OFF，无 CMAKE_PROJECT include hook。不是另建目录的全新构建。正常 App EXE SHA-256 为 `44d644b1ae19b713688806a2e9519df98486294657e9b804d3f983575616ae30`，183657960 bytes；arm64、minOS 14.4，开发 bundle 版本字段仍为 5.0.6，不能据此等同用户实际运行的安装版本。

这只是 build 目录产物，没有重新封装或作为安装原件交付。linker adhoc 信息可读，但该旧增量 bundle 的 strict/deep 校验失败：`code has no resources but signature indicates they must be present`。没有改签或覆盖冻结的 a985 包，也没有拿这个 build bundle 声称可安装、已 smoke 或已验完整依赖闭包。

输入核对、构建日志、EXE 身份、链接依赖与签名只读回执在 `.cache/mac-shared-source-20261209/{input-verification.json,formal-build.log,build-artifact.json,linkedLibraries.txt,buildVersion.txt,signature.txt,strict-bundle-verification.txt}`。

## 实际运行范围与首次失败

仅执行 CLI 或 offscreen never-show 自有组件控制，没有执行包含 panel.show/真实视频窗口的 Creator、Host、Retry 或 legacy GUI 场景。后台首轮八组为七组通过、一组失败：Row45/0、Audio7/0、Core field3/0、App58/0、DB41/0、Host tools29/0、group owned never-show 控件5/0；group data 为15/1。原始 `test-results.json` 和全部日志保留，不改写成首次8/0。

失败为群 writer fixture 的 `ticks >= 4`：实际 SQL 始终 owner=0、worker=1。相同原二进制定点仍2/1，随后完整 group16/0；两个结果均保留。test-only 增加脉冲观测后，`qWait(60)` 一轮为15/30/45/57ms四次、62ms返回，通过；另一轮仅15/30/45ms三次、60ms返回，失败。结合本仓库 Qt `qtestsupport_core.cpp` 中 qWait 的手动 processEvents/qSleep 轮询实现，定位为采样方法在截止边界漏掉第四次交付，不能据此推断群 SQL 回到了 GUI。

## 保留门槛的 fixture 修正

仅修改 `GroupHistoryOrderTest.cpp` 的采样方法：真实 SQLite INSERT 仍由原 gate 持续阻塞，使用正常 QEventLoop 和单次60ms定时器采样，保留原5ms heartbeat、至少四次断言、调用返回小于40ms、owner0/worker>0、账号切换拒绝旧 UI 与 accepted 原文件落库断言。未改产品、数据库实现、查询预算或任何阈值；增加实际脉冲时间日志。

修后独立冷启动三轮均3/0，每轮60–61ms采到12次，典型为6/11/16/21/26/31/36/41/46/51/56/61ms；完整 group16/0。证据在 `group-heartbeat-{diagnostic,pulses-0,pulses-1}.log`、`group-heartbeat-event-loop-results.json` 与 `group-event-loop-*.log`。这是原失败保留后的 test-only 修正结果，不借后次通过抹去首次失败，也不重复无关七组来制造新的首次全绿。

Windows owner 另报告 exact-3f 正常构建203.8s/0、PE3/116与私有包 staging/解压 smoke0；这些是其本端独立回执，不作为 Mac 原生验收。Mac 原生 GUI、App smoke、用户安装/重启均未进行，用户 App、a985 原件、公开5.0.6资产保持原样。Android 非零近顶/按住手势与早前40px差异仍由本端 owner 归因，本记录不将其标为完成。

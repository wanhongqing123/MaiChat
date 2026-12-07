# 普通IM活动状态行与正文对齐

## 复现与预期

用户2026-12-07的Mac截图中，普通IM正文后“正在执行13秒，任务总耗时1分15秒”前的转圈明显向右缩进。操作：进入普通IM机器会话，收到文字及持续activity事件；活动行始终排在正文后。预期整行从正文相同左边界开始，图标后的文字保留间距，时间和事件生命周期不变。

调查只涉及MainWindow.cpp私有RemoteIMActivityBubble及MainWindowLayoutTest活动槽，已与Windows端同步。AgentChatPanel/MarkdownView由对端继续排查缓存，不在本批修改。

初始证据：messageRowIncoming的全文正文左内边距0，activity行layout左边距0；但自绘spinner中心23、外半径9与2像素线宽让可见图标仍从约13开始，文字从42开始。不能仅比较两个QWidget边框证明对齐。

## 验证过程

复用`.cache/remote-tool-cards-20261202/build`，本任务证据`.cache/im-activity-alignment-20261207/`。真实MainWindow配自有Fake IM事件，不使用真实用户正文或付费请求。新增实际截图像素回归覆盖四种机器状态及1x/2x界面缩放，保留失败/修复后日志及自有截图，结果按实际补记。

## 修复与实际结果

只将机器spinner中心23→10、后方文本矩形42→29一起左移13px，保留图文间距和行高。计时、事件、人工输入圆点、协议及缓存不变。

- 初版像素探针忽略了半透明spoke，只测到深色不透明部分，首次8个失败量得约21.5/42.5px；发现后改为在白色聊天画布上合成透明度，原日志`red.log`保留。测量修正后、产品尚未改动的`red-pixels.log`仍8个数据行全部失败，1x正文414.5/spinner427，2x正文599.5/spinner624，即偏移12.5/24.5逻辑像素。
- 产品修复后`green.log`：新增8种状态/缩放组合及原活动生命周期/发消息保持/分钟计时3槽，11个实际用例全部通过；QtTest含init/cleanup总13/0，0跳过。1x正文414.5/spinner414，2x正文599.5/spinner598，可见左边界误差分别0.5/1.5逻辑像素。未放宽原像素要求。
- 已实际查看修复前、修复后1x与2x自有截图，转圈与正文左边界一致，文字保留在图标右侧。resize检查仍共用行边界。
- 正常Release OFF/OFF目标maichat与原生Cocoa测试均构建成功；完整本地MaiChat.app以独立profile执行正常`--smoke`返回0，PID31801，Qt6.12.0/本机arm64。执行文件182899320字节/SHA256 `dfd54bcda23df0f821e67e5e448f763201f767a26994357350a2279712c4f4d8`，详见`normal-artifact.json`。测试与App共用同一MainWindow目标，非预览产品。

## 验证边界

本批不重启或替换`/Applications/MaiChat.app`中的用户运行程序，不改公开5.0.5资产；正常本地构建仍用现有5.0.5版本标记，不宣称公开包已更新。真实IM云端/用户账号未作为夹具，Windows消费同源另由对应端核验。AgentChatPanel/MarkdownView缓存排查及7a3eba7c诊断已快进消费，无产品冲突。原iOS244锁屏启动边界保持原记录，与本批桌面对齐无关。

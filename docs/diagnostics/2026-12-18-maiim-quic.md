# MaiIM Session 可靠 UDP 接入与丢包回归

2026-12-18 北京时间，基线 `902ee8a99`，实现 `397162b01`。使用 macOS 本机、固定 OpenSSL 3.5.9、Node 22.19.0、临时 TLS 身份和内存数据库。没有连接线上账号或变更线上部署。

## 问题与复现

基线的共享 Session 客户端只创建 WebSocket++ 连接，服务端只处理 HTTP Upgrade。旧的 QUIC 探针仅在测试程序里转发数据，正式客户端无法走 UDP。用户反馈公网 WSS 存在秒级延迟，未获得现场的端到端时间分解，无法归结为某一段网络或服务。

目标是让同账号两端在直连时优先走 QUIC。打开远端历史并停止当前轮次，历史分片丢失时控制请求能继续处理。断开 UDP 后恢复 WSS，用原请求号查询执行结果。重复提交同一输入只交付一次。代理设置保持有效。

## 实现与执行步骤

四端共用连接线程、证书信任、MaiIM 消息处理和操作恢复。实时消息使用 QUIC 双向流 0，历史分片和大结果使用服务端单向流 3。服务端新入口只负责传输，原 Session 服务统一核验账号和执行去重。部署参数见 `services/auth/README.md`。

从仓库根目录使用本机已构建的仓库 OpenSSL 目录，运行以下步骤。OUT 指向任务独立的临时目录。

```sh
bash services/auth/scripts/build-maiim-quic.sh "$OPENSSL_BUILD" "$OUT" --with-test-client
node services/auth/bench/maiim-transport.js "$OUT/maiim-quic-client-test" "$OUT/maiim-quic-gateway"
python3 MaiChat/SessionSync/tests/run_routed_socket_test.py
(cd services/auth && node --test)
```

测试进程驱动两份真实共享客户端。计时从测试发起请求到收到宿主提交的回执，宿主由脚本模拟执行，不含模型推理、屏幕触控、绘制或公网传输。代理在两端通过 QUIC 登录后，对手机侧双向数据报每十个丢一个。并行读取 70000 字节正文和执行停止，随后发送 20 条输入并额外重复第一条。再完全阻断手机侧 UDP，记录活动连接切换至 WSS 并查回停止结果的总时间。最后新建一个无法访问 UDP 的客户端，测量冷启动登录和登记。

## 结果

| 北京时间 | 丢弃 / 经过 | 停止至回执 | 输入回执 P50 / P95 | 活动连接切换并查回结果 | UDP 不通时冷启动 |
|---|---|---|---|---|---|
| 11:26:18 | 26 / 258 | 29 ms | 31 / 34 ms | 4031 ms | 478 ms |
| 11:27:11，构建脚本优化版 | 25 / 250 | 5 ms | 4 / 33 ms | 4008 ms | 441 ms |

两轮在阻断前均无 WSS 握手，历史正文一致，20 条输入均只投递一次，停止记录只有一条。拒绝不受信证书和无效登录。原 WSS 域名、备用线路、证书拒绝、无写入重放和本地副本回归通过。服务端 282 项通过。

11:25 Mac Release 构建目录的 MaiChat 使用隔离 HOME 运行 `--smoke`，PID 51681，退出码 0。程序 SHA-256 为 `0dac7a81115a271ffdd171770176a6296955cb219ee1842a15f381e1005028a7`。桌面通道测试 5 项通过，含初始化和清理。iOS 真机及模拟器 arm64 的 maichat_mobile 静态库、Android arm64-v8a 和 armeabi-v7a 的 Debug 原生目标编译通过。未在 Windows 编译，未做手机实机、Linux 主机部署、公网丢包或高并发验收。尚无独立 TCP 直连通道。客户端首次尝试 UDP 可能给仅有 WSS 的服务增加等待，切换后的健康 WSS 连接保持到下次重连。临时测试程序、证书及日志在记录结果后清理。

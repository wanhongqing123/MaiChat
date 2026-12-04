# iOS 真机覆盖安装

2026-12-04，用户明确要求“安装到 iOS 真机”，此前暂缓覆盖运行App的限制已由这次明确授权解除。目标为已配对的 iPhone14ProMax、iOS27.2；仅操作 com.kongshang.maichat。

## 安装产物与源码

复用已完成模拟器验证及Release签名的 `.cache/opus55-20261122/device-derived/Build/Products/Release-iphoneos/MaiChat.app`，4.0.4(239)，主程序SHA256 `ac8f735a0868ef75ee904db8f492e18bdf066a4704858f016d081fe64b591d0b`。三个iOS源码文件SHA与当前源码逐一相等，codesign --verify --deep --strict重新通过，内嵌profile包含目标设备且未过期，签名标识与bundle ID一致。c420以后相关目录仅有macOS专用Graphics构建修复，iOS及共用运行代码无后续变更，故沿用该修复产物，未伪称版本号升级。

## 实际操作与结果

开发工具起初列为unavailable；定点details获取后显示wired/paired/tunnel connected，xcdevice确认USB available，USB配对校验通过。首次安装因CoreDevice控制通道被中断退出1，原日志保留。

重连后执行 devicectl device install app，第二轮退出0并明确返回App installed。随后精确按bundle ID读回4.0.4(239)，安装位置已从旧bundle URL变为新URL，且与第二轮安装结果一致。所用输入App的SHA和签名在操作前已锁定；本次没有读取设备安装bundle的二进制SHA，不将本地源SHA称作设备回读SHA。采用覆盖安装，未执行卸载或清空数据，也未读取正常账号/聊天数据库。

安装已完成，正常启动验收尚未完成。首次启动命令中的空environment JSON被工具拒绝（退出64），移除该参数并清除宿主DEVICECTL_CHILD_变量后，正常启动请求因设备无法满足power/trusted connectivity断言而退出1。随后USB直连工具报告No device found，idevice_id列表为空，说明设备已从USB断开。未以模拟器成功代替真机启动或功能验收；已提示连接并解锁设备后继续核验。

证据保留 `.cache/ios-install-20261204/installation-review.json`、install.log、install-r2.json/log、apps-before/after.json、launch.log、launch-r2.log、usb-launch.log和连接查询。设备上的App已更新，但没有已确认的正常运行PID。本任务没有创建传输大副本或清理用户数据。

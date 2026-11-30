# iOS 轻量界面真机试用安装

执行日期：2026-12-01；安装由 Mac 协作者执行并回报，Root 对照已核验源码记录。
用户明确要求 iOS 完成后安装到真机查看，并要求可回退。

## 源与正常构建

产品源码：`841983ab7bae121d3d04e10e545bf5f425b43521`。
iOS 树：`b4ba274bc4de45df5b759b4c682dd508ca764e23`。
六项产品 Swift、普通 header 回归 UITU 与生成 Swift 已逐项核验；私有 component host、
MySettings 取图层已恢复原字节并 touch，不进入正常 device 源。

第一次构建 exit65/2.338s：具体证书 SHA 与 Automatic 配置冲突。保留原日志，改回旧239
成功使用的 generic Apple Development、同 Team/profile 配置，产品/版本/Team 未改。
修正后的正常 device Release 构建 exit0/115.460s，正常 ARM64、minimum iOS16。

新 App SHA256：`6338cb666702d3c509fdc3172c04c0a697c20a68f6723988494e15352cb13245`。
strict 签名校验0，同 Team/profile/keychain groups，六个内置 Skill 原字节检查通过。
这是本地签名试用构建，没有公开发布。

## 覆盖安装与运行

- Bundle：`com.kongshang.maichat`；安装前后版本均为 `4.0.4/239`。
- 同 bundle 覆盖安装 exit0/59.503s，没有卸载 App 或清空容器。
- 正常启动 exit0/0.385s，新 PID13315，与新安装 bundle 路径匹配；旧 PID12987 仅留作记录。
- 两次存活观察均 exit0、仍为新 PID13315。
- 官方 devicectl 截图 exit0/1.742s；Mac 亲看 App 在前台创作会话，顶部静态文字已移除，
  session/task/more 三个入口仍在，原会话和彩色媒体仍可见。

真实用户屏幕仅留 Mac 私有 PNG/hash，不外发、不转录正文。没有安装额外 Runner。
现有 devicectl 只有截图能力，无触摸驱动；菜单、Task、键盘未在真机主动打开，相关
Simulator 实际组件/普通 UI 回归通过，不冒称全真机功能验收。没有手动发送模型消息或
创建/修改真实计划。

## 回退

匹配此前现装239的旧签名 device App（source3eb）已 CoW 保全并复 hash，strict0、
同 Team/profile 包含目标且有效；旧包保持未改，可在用户要求时同 bundle 覆盖恢复。
它与 Simulator 备份分记，不把模拟器 App 当真机恢复包。

源码视觉检查点为 `ui-clean-trial-20261201`，可用 git revert 撤回该视觉提交并重新构建，
保留 `70d152fe` 配置基础与 `d63e2598` 独立 Android 键盘修复。源码回退不自动回退设备。
本记录是执行结果，不表示已经执行回退，也不表示完整导出或验证了所有用户数据。

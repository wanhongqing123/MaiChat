# 轻量界面试用与回退记录

用户批准聊天/任务设计预览，并明确去掉聊天顶部“创作中心 / 工作助手”静态文字。
四套配置基础与实际外观分开提交。随后用户授权 iOS 完成后安装到真机查看效果。

## 可复现操作与预期

默认 classic 构建后进入创作会话：顶部静态标题消失，会话、任务和更多按钮仍可操作；
动态模型、上下文及用量不移除。打开消息菜单、任务列表/编辑与日历；菜单为清楚的中性
灰边与轻阴影，行距/次级信息更紧凑。表单减少套卡，主按钮深色，危险操作小范围红色。
输入长指令、展开说明、打开键盘再返回，草稿、字节、权限、取消及 owner 关闭合同保持。

## 回退分层

- 原源码基线：`90aa4a3ca19d39dadac81e93b13c7589fa4b8583`，本地检查点
  `ui-before-visual-trial-20261201`。
- 四套构建期配置基础：`70d152fed1e7512645db31ec423ee6547ff48a33`，本地检查点
  `ui-config-foundation-20261201`。
- Android 键盘修复：`d63e2598b7d5af561f1d06a5a9b24f1a27600fb9`，独立于视觉改动。
  撤回外观时保留这项修复；使用 git revert 撤回对应外观提交，不重写 main 历史。
- Windows 原基线与配置基础的 staging/ZIP、Android 配置基础 APK 已保存在私有 QA 目录。
  Android 备份不是从用户设备提取的安装包，不冒称已备份现装 APK。
- Mac 已验证并 CoW 保全现装 iPhone 4.0.4/239 对应的旧 device 签名 App（source3eb），
  strict 校验0，同 Team/profile 包含目标且有效；它与 Simulator 备份分记。

本轮不改变数据库/业务协议。真机采用同 bundle/Team 覆盖更新，不卸载或清应用容器。
若试用不合适，恢复已保全的旧签名构建；不能把源码回退等同已经执行了设备回退。

## 已完成验证

Windows 普通 App/相关目标构建通过。消息菜单增加独立内卡和装饰留白；点击装饰区应
关闭而不执行命令。新增普通槽真实 RED（2pass/1fail，dismissed=false）后修复，完整
MarkdownView35/0。原 action/复制/禁用导航/owner 销毁均保留，Qt-only 层不引入 UiZoom。
Root 已看实际菜单与任务卡图；Task 私有组件图未完全复用 App 字体启动注册，限定为
布局/状态证据，不把其回退字体当实际 App 字体验收。

正式 Main/Task 取图 TU 原字节恢复、touch 强制重编后，Main194/0/2原跳过，其他相关目标
回归通过。截图、原失败日志与普通产物在 `.cache/clean-ui-trial-20261201/` 分开保留。

Android 正常 ARM64 构建通过，35 suites/293 tests 零失败；classic18张明暗实际组件图已看。
任务窗口初始列表没有输入框，AlertDialog 自动添加 FLAG_ALT_FOCUSABLE_IM，后续插入编辑框
无法弹键盘。单独测试真实 RED flags=131072，清标志后 GREEN；实际键盘可见、Back先收键盘、
编辑和草稿保持，原请求/get/save/cancel 逻辑未改。修复已独立提交。完整 native 主流程与
物理 Android 仍未验证，host-only 边界详见 `2026-12-01-android-clean-ui-trial.md`。

iOS 首轮新增父容器 AX ID 向子 Button 传播，覆盖原任务入口 ID，原三个 Task 用例真实失败；
移除多余标记后同 selector/header/cancel/entry/CRUD+owner 四槽全绿，原断言未放宽。
IM 菜单独立绿保留。干净 Task/calendar 组件34.612s通过，看到真实日历与保留的草稿。
Chat 私有 host 初次缺少已有 historyLoaded/standalone 前提，按夹具准备失败保留；不归因
产品，也不拿它冒正常入口验收。最终六产品文件和普通 header UITU 由 Root 逐 hash核对。

## 真机窗口

用户明确授权后才开始准备正常 device 构建、签名、同 bundle 覆盖安装与启动。只操作目标
MaiChat，不动其他 App/设备；不执行真实模型请求或新建计划，不公开发布。实际安装/启动
结果和新产物/进程/源码绑定另附收据，未取得设备结果前不宣称已安装。

Windows 最终默认 trial App 191,078,400 字节，SHA256
`9a175506df87e91df47c65a9373efd6e4c236f7a22e5dff46612619f99806fcf`。
正式 Main194/0/2skip及 UiZoom/MarkdownView/Task 三目标回归通过；staging 与实际 ZIP 解压
smoke 均0，PID24128/28620。Android 普通 APK 1,690,754,871 字节，SHA256
`41566886ab37f23e044c55075b6a93314a96cc6c97dc1bafdb8147ab3c02d523`，Root独立复 hash及293源清单。

视觉提交由检查点 `ui-clean-trial-20261201` 标识。源码回退可执行
`git revert ui-clean-trial-20261201`，随后正常构建；它保留配置基础和独立键盘修复。
这条命令不自动操作设备；已安装的真机需另用保全的旧239签名包覆盖恢复。

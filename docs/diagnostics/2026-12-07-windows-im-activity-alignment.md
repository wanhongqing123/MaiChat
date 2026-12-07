# Windows 普通 IM 活动行正文左沿验收

消费 Mac `a65cc3400a39ef543cb1913c249481d8d44c182f`，不重复修改产品。
源修改仅为机器活动行自绘：spinner中心23→10、文本42→29、右侧宽度减数50→37。
人工输入点、活动事件生命周期、分钟计时、会话状态及创作中心缓存均不变。

操作：自有 MainWindow 收到正文，再分别注入执行/思考/工具/等待四种机器活动；
比较正文可见墨迹与spinner实际外沿，验证resize；再查活动跨会话、发送新消息后保留、
超过一分钟时格式。预期可见左沿对齐，图文间距、右侧余量和计时/事件语义不变。

计划：复用 r311，先把新像素用例放在旧7a3产品上取得Windows RED，再消费a65，
原生windows QPA运行四槽。新槽为UiZoom 1/2×四机器状态，不混称物理DPR 1/2。
查看自有窗口实图；正常Release OFF/OFF构建完成部署和依赖检查后，从私有staging
与ZIP解压目录裸PATH smoke。用户运行App、私人会话及公开505资产保持不变。

证据位于 `.cache/im-activity-alignment-20261207/`，实际结果取得后补记。
创作中心切换性能问题独立跟踪于 `2026-12-07-creator-session-switch-video.md`。

Windows x64 / MSVC14.44 / Qt6.12 / windows QPA，实际同源验证：

- 旧7a3产品仅增加新测试，四状态×UiZoom1/2的8个像素断言全失败（init/cleanup通过）。
  UiZoom1正文x414、spinner426.67，右偏12.67逻辑像素；UiZoom2正文598.67、
  spinner624，右偏25.33。原失败结果与实图保留，没有用控件框位置替代可见墨迹。
- 消费a65后同8行全过，四槽共13 passed、0 failed、0 skipped。UiZoom1两者均x414；
  UiZoom2正文598.67、spinner598，误差-0.67逻辑像素，均在原断言容差内。
  活动跨会话、发送新消息后保留以及分钟显示通过，resize行边界通过。
- 已查看1张旧图与8张最终自有窗口图，图文间距、右侧文案、四状态/两档缩放均正常。
  本轮是UiZoom矩阵，像素探针按截图实际DPR换算，没有把它写成独立物理DPR1/2矩阵。
- 正常Release OFF/OFF maichat构建退出0，windeployqt与运行依赖检查通过。EXE
  191283712字节，SHA-256
  `1aa50c09740bcc7ea780ba24db925f49e681600ba7da778349d801feaa17fffd`。
- 私有staging与ZIP解压载荷各87文件/37PE，逐文件摘要精等，静态导入无缺失。
  裸PATH正常App --smoke均退出0，PID83800与60348，实际EXE和加载Qt模块来源均核齐。
  ZIP262119913字节，SHA-256
  `0fe67c37de07a790aeb20ecd71ebd35a000cd89d196b865c9f0dad0353e29746`，仅作私有验包。

本轮只消费共享产品实现并新增Windows验收记录，未修改AgentChatPanel/MarkdownView。
合成活动事件配合真实MainWindow自绘窗口，不称真实账号端到端事件验收。
主仓暂停Skill与既有Qt补丁保留；正常用户App、数据、公开505资产及Setup均未动。
验证后仅清本任务green/dist、from-zip共1132239727字节，保留小证据与活动构建。

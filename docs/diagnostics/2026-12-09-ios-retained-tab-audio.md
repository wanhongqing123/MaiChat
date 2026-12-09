# iOS retained 主标签的消息音频与动作归属

2026-12-09，Mac arm64 / 专用 iOS26.5 Simulator；源自4d1501a05独立只读审发现的
既有边界，不能称4d新增回归。RootView通过opacity保留Creator，切主标签不会触发
消息行onDisappear；原动作绑定只核账号/Session/turn，故共享音频仍可能继续播放。

## 真正的操作与修复

用实际RootView底部主标签，从Creator播放自有60秒静音WAV（正式AVAudioPlayer），
先把同一真实消息代码横滚，然后切“消息”：页面状态应inactive，原生音频暂停并保持
位置。返回Creator不自动播放，原代码横偏须保持1pt内；再次明确点击才继续原位置。
60秒素材避免把自然结束误当离页暂停；不调用模型/访问用户历史/写剪贴板。

同一pageActive用于普通轮询与展示生命周期。单调page generation进入不可变动作绑定，
active门禁另核当前可见性，true→false→true不能复活旧转发/审批/下载完成回调。
普通Agent后台任务不取消。独立模拟器夹具只更新同一纯生命周期，不启动真实轮询。

内容/媒体的准备归属使用真实account/session/remote-login scope，与动作代际分开。
分页/主标签动作失效不把原row替换为ProgressView，不丢代码横偏/选区/已授权附件缓存。
权限的纯值准备可以缓存同源数据，但动作仍逐次核新lease；避免隐页丢弃首次准备后
返回卡片永久loading。音频mediaOwnerID保持，返回仅换动作绑定，不自动play。

## 本端实际验证

- main-tab-red.xcresult：真实主tab离开路径失败1项，普通音频确已启动、代码已横滚；
  原失败/log保留，不借普通Session ABA当该路径已过。
- 第一候选已到暂停/保位置，测试返回时遇到两个同名Creator元素；改为点击实际
  hittable主标签，不改产品或断言，也不把该轮失败改写通过。
- main-tab-final-green.xcresult：真实主tab槽、原Session音频控制、共用菜单/选区
  最终3/0，47.8秒。保留0.08秒暂停位置与1pt代码横偏硬断言，并验证手动恢复后推进。
- 4d原来的12项原生与Foundation18+5回执继续按各自实际来源记录，不重命名成新一轮全量。

改动只Swift/项目版本/诊断，不改C++核心、移动桥/JNI、Android或桌面。
待该源码提交后正常签名构建253并安装；不提前称253已装。

## 252已安装的独立事实

此前正常252已保数据覆盖安装并普通无参数启动，devicectl读回4.0.4/build252，
实际PID29635及新bundle路径两次相同。输入源4d1501a05，105文件签名清单，主程序
SHA256：6c4564fc82a30311955eae26884aec77927f654495631b74bd71f2c2e4498f4d。
主tab遗留问题当时明确未闭环，不借该安装回执声称已修；253需另记实际回执。
缓存 .cache/ios-shared-presentation-20261209/ 含全部原失败、截图、252manifest/安装/
无参数launch/process记录。本任务不卸载/清数据，不更新运行Mac App，不改a985或public506。

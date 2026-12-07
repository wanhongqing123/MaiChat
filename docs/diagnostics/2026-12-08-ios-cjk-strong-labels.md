# iOS中文粗体标签与原生共用解析

用户01:06提供248真机截图：列表中的**软解：**和**硬解 NT：**仍显示星号。此前506是桌面修复，248仅安装此前iOS显示/重发等修复，不包含这项；本轮明确修iOS并按用户新增要求同步Android。用户原文存于自有UI夹具，无真实账号或付费模型请求。

复现：Core原parse为Foundation AttributedString(markdown:)，未使用桌面md4c扩展。新增testCjkStrongLabelsPreserveCodeAndLiteralMarkers在旧实现有3个失败（正文、样式、列表预览）。原始red.xcresult/log位于.cache/ios-cjk-markdown-20261208/，不修改原文来规避。

## 共享核心与iOS接入

共享提交bd6197c70：Presentation/Markdown/MaiMarkdown.c/h普通同步C入口，复用唯一md4c的CJK规则，输出借用的块/文字/样式/链接事件；没有Qt/JSON/网络/模型依赖。INLINE_ONLY只复用既有行内resolver处理原始行，不识别块级标记；实体使用既有md4c解码器，不新增平台正则。默认文档解析不变。native ASAN测试覆盖完整块元数据、代码/链接实体、原始空白、空输入、无效输入、回调取消；核心八套重构建后8/0，44.02秒，沿用已确认的规范TMPDIR，未更改文件核心或断言。

iOS Core移除Foundation的Markdown解析，只映射原生事件为AttributedString及列表纯文本预览；原生块布局保留。Core.framework编译现有md4c并从App聚合静态库排除对应archive，nm确认md_parse/maiMarkdownParse仅Core.framework定义，App没有第二定义。普通App链接成功，Agent文档工具复用同一份符号。原文/SQLite/工具协议均不改。

保留的中间失败：首次直接xcodegen重建暴露既有工程/YAML手工源清单差异（额外CloudDriveImageThumbnailTests缺App类型），未改该测试或产品；恢复原PBX后只加入本轮5个源和头搜索路径，原失败日志保留。首次新解析HTML回归失败，因为相邻HTML节点在AttributedString中合并；改成在每个原生事件映射时转换br，保持嵌套样式，不放宽断言。six semantic boundaries最终6/0，涵盖用户标签/预览、空白/实体/链接/代码/转义、HTML br、附件原文、任务标记。

## 页面验证

新原文UI（普通IM/创作中心）及旧表格换行、代码复制/成功状态共3/0。已查看两入口实际截图，标签含冒号正确加粗且无原始星号；围栏路径、RENDER_TARGET及日志路径保持。录屏ui.mp4留存。共享事件补齐完整列表/表格元数据后的最终同源两入口和表格UI、正常249签名包及真机回执随后据实补记。当前仅iOS249实现中；Android由Windows协作者接单核验，共享核心/文件范围已同步，不把iOS结果称为Android通过。公开506及用户Mac App不动。

## 最终源、正常包及安装边界

共享核心bd6197c70，iOS249产品8b9d0d8a8均已真实推main。补齐块元数据后最后六个语义用例6/0、实际IM/Creator原文及旧表格UI2/0；之前的代码复制完整用例1/0保留，未把两轮次数相加当独立用例总量。原文两入口实图均已查看。C API测试改为Release/NDEBUG下仍执行的CHECK，并实际用-DNDEBUG及ASAN运行通过；不修改产品解析行为。

正常4.0.4(249) Release构建成功，deep/strict签名、目标UDID profile与单引擎符号检查通过。安装源EXE99650912B/SHA256 b0df876a4d90bf0787fdcd9cec731510063f9d63c80af25aa1b26b06138e3c30，Core.framework SHA256 9ebeafa711debfb6b1fd7746dda6019576ef0c5f6353e7f74950b2c7ee71aa0a。USB保数据覆盖安装成功（install-249），设备应用列表实际读回4.0.4(249)，目录02590467-099E-4B2E-9668-BCF42696D505/MaiChat.app。

正常无测试参数启动两次均被锁屏明确拒绝（CoreDevice10002，底层FBS7 Locked），未取得249新版PID，不以248成功PID代替。已请求用户解锁保持亮屏，正常包、失败/安装/读回原回执保留。至本补记，249安装已核、正常启动与真机同文画面仍待解锁；不宣称完成全部真机验收。

Android实际路径只读核为MarkdownRenderer.java中的Markwon；用户Android需求和共享头/源/commit已按仓库分工多次发给house-maichat，至本记录未收到接单或验收回执，Android JNI/视图改动尚未完成，不能用iOS结果代替。imcli小limit查询先取全局窗口再筛peer，会返回空；扩大到10后之前委托均可见，不据此认定IM记录丢失。Mac本轮没有修改Android产品文件。

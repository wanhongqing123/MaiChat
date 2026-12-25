# Mac 批8 OCR与批10截图状态：私有验证

2026-11-22，任务为核对 house-maichat 的13个postimages，在现有私有正常源码中完成限定审查、普通编译与owned fixtures。此批不属于公开3.1.2，不提交、推送、部署或更改版本。预期：宽行不压掉独立标签，无法安全切分时返回partial；截图诊断的未知观察不伪装为false，离线fixture不得开始采集或请求TCC。

## 输入与源码

ZIP94396B，SHA256 `79124b16060cb6a0cd5af557c689242c41b82101ee4709b43b1f7d8d361a4565`。13件post逐size/rawSHA核等，10旧文件beforeBlob逐等f47，3新helper不存在。私有源码 `/private/tmp/maichat-release-3.1.0-20261120/source` 的HEAD仍f47；一次whole-post消费，Core CMake仅补manifest指定的源与pure-test两注册，不复制Root其他CMake WIP。回执再次核13件rawSHA无漂移。两个扩展result尾字段由当前头和正常依赖构建的直接消费者重编，未运行旧ABI probe。

## 构建和用例

正常同CMAKE_HOME配置0/8.626s。初次请求了本平台未注册测试target，0.153s因unknown desktop_ocr_tools_test退出，非生产编译错误。准确guard为WIN32&&OPENCV，Desktop又强制Core tests OFF，未强开Windows宏或放宽产品路径。

随后普通maichat目标25步正常编译/链接0，日志确认MaiScreenshotMac.mm、Availability.cpp、MaiOcr.cpp、DesktopOcrTools.cpp和相关直接消费者重编。现有Mac工具adapter已编译，JSON元数据传播路径已审；不冒称Mac Qt工具运行用例已执行。

独立owned CMake工程只使用当前普通Core/OCR新archive和原有Qt/OpenCV，不添加库。离线ScreenshotAvailability纯fixture0；MAI_SCREENSHOT_STATE_TEST编译包含实际完整.mm而非机械提取，CF字典缺失/类型错误/False/True与状态失效夹具均0。该main不建SCStream，不读当前系统会话/TCC，不运行native-live分支。普通OcrBaseline0，Windows专属GDI宽行区块未在该目标执行。

对供件的同一BMP直接读RGBA，并以OpenCV INTER_AREA缩放，没有在Mac重画字体。三档实际结果：

| 比例 | status | blocks | partial | skipped_lines | segmented_lines | HELLO标签 |
| --- | ---: | ---: | --- | ---: | ---: | --- |
| 100% | 0 | 4 | false | 0 | 1 | 保留 |
| 50% | 0 | 4 | false | 0 | 1 | 保留 |
| 25% | 0 | 1 | true | 1 | 0 | 保留 |

原尺寸、finite/图内quad、标签原像素位置、归一化片段宽≤2048、相邻片段不重叠均断言通过。三张标注PNG已亲看：前两档为三长行片段与独立标签，四分之一图只标标签，明确partial而未整图失败。模型、字典的固定SHA不变。初始owned CMake include路径及本侧image-view初始化编译错误已更正，仅属夹具搭建失败，不计业务RED，未改供件生产代码凑绿。

## 限定审查与边界

限定审查未发现P1/P2。核了独立背景证据/光暗主题切分、原图quad、分段/推理/时间预算与原子失败、partial元数据、逐字段tri-state与phase、状态锁和历史拒绝生命周期、终止后旧帧不能复活，以及原CGRequest和ensureNative位置。不能据纯fixture认定历史现场的原始false谓词或原生实时采集可用性已找到；窗口/屏幕/TCC实机采集未验，Mac Qt工具运行和移动端ABI消费者未验。

主HEAD11a4e287c及现装PID438/exe SHA `f5144cc2e3f12e2dd72a9b70e3c94d1c719c400014263bc22a7a05c45a5a68cb`保持。未读取用户屏幕/文档，未开始或停止现有采集、未请求权限或改变配对；真实模型/SSH调用0。公开3.1.2、tag和附件不变。供Root串行集成，此处没有额外生产delta。

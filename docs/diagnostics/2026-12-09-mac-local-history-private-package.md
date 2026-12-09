# Mac 本地历史同源私有包恢复构建

2026-12-09，桌面产品源fd6b17fc6f6aeb7942bcf24e38bf0c57723233c9；正常根源码
2d66a7ce3（桌面/Core产品树与fd6精等），当前iOS256实际安装另记其回执，不借用。

## 范围及实际进程

只后台构建、CLI/Qt offscreen自有测试、包静态审计。没有运行Mac正常App/--smoke/
Cocoa界面测试，没有键鼠/截图/录屏用户桌面，没有停止、替换或重启用户MaiChat。
/Applications/MaiChat.app原EXE SHA仍13c74d4dab472c1ecbda8bf4ff711757e87f7630bae40792820115811b428acb。
本包不publish、不动公开5.0.6或此前a985原件；远程发现保持用户暂停范围。

此前.cache/remote-tool-cards-20261202/build等产品缓存已不存在；本端未删除它们，
不能把历史构建/包装结果借给当前源码。因此新任务目录.cache/mac-local-history-20261209
恢复Release/arm64/min14.4/OFFOFF正常构建，仍复用原Qt6.12源码SDK。

## 恢复和实际失败

初次configure到generate因现有maiagent_embedded_fftools include未生成而失败；
执行仓库原Graphics/scripts/build-ffmpeg-runtime.sh以14.4真实构建依赖，再configure退出0。
不靠建立空include目录或改Core/API绕过检查，未接入新第三方库。

首次产品与8个Qt后台目标构建0；8/0（22.56s），包CLI/依赖架构/签名过。
追加逐MachO minOS检查捕获宿主libbrotlicommon.1.dylib=15.0，高于14.4，不能称兼容包。
临时关闭可选br/zstd的候选又捕获libnghttp2=26.0，未交付这份能力不同的候选。

只读核实际旧App已带相同版本且实际min14.4的Brotli1.2.0、Zstd1.5.7、nghttp2 1.69.0，
并有ONNX1.26.0/min14.4；与当前头/公共version API一致。复制这5个既有运行输入到任务
runtime-input，原App不改，源SHA和副本SHA保留。最终恢复br/zstd/HTTP2/HTTP3原能力，
显式指向这些同版输入，不新增库、降协议或提高App最低系统版本。

直接复用旧App的部署后load ID曾让自有CLI到错误的Frameworks目录找库（最终业务前dyld失败，
原3/7回执保留），并使macdeployqt漏复制。只对任务副本恢复绝对构建load ID/邻库loader_path，
重新ad-hoc签名，再正常reconfigure/relink；不改旧App、不patch虚假的minOS字段。
ONNX是原CMake另行复制的动态runtime，私有staging用其同版14.4输入替换，并重核签名/闭包。

## 最终产物与边界

最终正常OFFOFF构建0、同一配置10后台目标10/0（22.24s），包含真实TLS retry/classification
两项，及SDK49、App78、Group18、never-show群UI6、Trigger10、Document39、Layout27。
DB目标也通过，未把其它平台计数借成本端独立计数。原first8/0、临时OFF配置10/0、
部署ID错误3/7均保留；最终只引用final-cli-tests.log对应同输入回执。

最终私有目录 `.cache/mac-local-history-20261209/private-2d66-final/MaiChat-macos-arm64/MaiChat.app`。
正常版本5.0.6；EXE SHA256 `5b9c1dbcd028789cae3fea2811741c98e8ae6f14a8c740774abf77da310284a7`。
348文件逐SHA清单、deep/strict签名0；26个MachO依赖/架构校验0，逐load command minOS均<=14.4，
Info14.4。TRTC独立CoreAudio驱动资源额外架构按原校验器单列，不冒称App加载镜像。

五份既有同版运行输入均只读复制，公共version查询无模型session/推理。只改任务副本load ID
及本地签名；最终stage保原br/zstd/HTTP2/HTTP3，不用临时OFF候选借绿。另补匹配nghttp2/
Brotli/Zstd许可文本，最终ORT同版14.4替换后重新签名、重跑闭包/minOS/清单校验。manifest及
runtime-input/normalized-receipt.json记录输入来源/源SHA/规范化SHA，未把预编译输入称本轮新源码编译。

旧正常PID14910及EXE13c74…再次实读保持。0 Mac正常GUI、0 smoke、0安装、0重启；仍遵守用户
“不操作正在使用的电脑”及此前唯一待确认边界，不把这些后台检查称Mac实际界面验收。
没有生成DMG/公开发布/ZIP中继。最终包、build和runtime输入用于后续获准界面验收与回退，跨轮保留。

三份失败重复App在最终产物静态校验后已清理，本任务移除共1219382969字节（见
failed-candidate-cleanup.json）；每份完整文件SHA清单与原错误日志保留，用户App不动。
原失败日志、库版本/源SHA、配置及构建日志保留在任务缓存；失败staging在替代品校验后仅清
本任务重复App，保留小清单和原始错误证据。正常build及最终回退/验收输入跨轮保留。

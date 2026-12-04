# Mac FFmpeg 静态依赖最低部署目标

5.0.5 发行前，macOS27.2 arm64。既有 `.cache/remote-tool-cards-20261202/build` 的 CMake 声明最低14.4，但外部 FFmpeg脚本未继承目标，decode.o 的 LC_BUILD_VERSION 为 minos27.2，最终 App minos14.4不能替代静态成员取证。

Graphics/CMake 的 Apple 非 iOS 分支显式向外部脚本传 MACOSX_DEPLOYMENT_TARGET。脚本校验非空版本，并记录成功安装的目标stamp；首次或目标变化时只清理独立生成目录，FFmpeg make clean、x264/lame distclean、dav1d ninja clean，重新配置探测。源码/生成路径交叠与符号链接codec目录拒绝清理。只有make/install全部成功才原子写stamp。iOS/Android/Windows路径未改，无新依赖。

本机 Clang C/.S/.s 小对象实测，默认均为27.2，环境14.4均为14.4。首轮真实重建中C对象及三codec已正确，但归档审计发现3个h26x深层汇编对象仍为27.2，上游固定层级clean遗漏。补充不跟随符号链接、跳过独立codec构建树的生成对象递归清理；本次已精确删除上述3个旧生成对象并重新编译，未改对象load command。

最终对11归档执行ar成员清单与otool逐成员交叉检查，2393个对象全部macOS、minOS不高于14.4，缺失/漏解析/高版本均作为失败，不以主程序load command蒙混。首轮3失败记录保留为 `.cache/desktop-release505/static-targets-first.json`，最终 `static-targets.json`。构建日志 build-mac-14.4.log、build-mac-14.4-r2.log。

遵守核心提交检查，复用 MaiAgent/build 构建并运行8套，MaiRuntime/Core/InputQueue/FilePath/Store/ModelClient/TurnRunner/Tool全部通过（35.58s），无付费模型请求。首次命令含两个已移除的测试目标，构建命令退出2，已保留core-eight-build.log；最终采用当前CMake实际注册的8套，core-eight-build-r2.log及core-eight-results.json保留。

同时消费806普通IM命令分组，Mac Cocoa新分组及既有单卡8/0、普通消息回执/正文恢复22/0，已看实际默认收起/展开和原卡图。协议标准5个分组身份字段由Core生成，taskId可选；未读取真实账号DB或回传命令正文。媒体三槽首次4/1，单一速度切换5000ms时限失败（Qt报告6400ms可完成）；同一EXE、同一自有彩条素材隔离定点复跑3/0，保留原失败及非零退出码，不改断言或产品交互。此时间失败会明确进入manifest，而非称完整全绿。

旧公开v5.0.2恢复的5个14.4动态库继续复用；4库有既知install_name relocation，原公开SHA与当前源SHA分别记录，ORT未变，不替换为高版本Homebrew库。包内闭包、签名、三载荷与模型/Skill/启动验证由本轮发行核验继续记录。最低目标取证不等于已有macOS14实体机验收，现场主机仍为27.2。

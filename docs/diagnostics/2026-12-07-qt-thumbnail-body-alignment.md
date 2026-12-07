# Qt接收图片可见边沿与正文/预览锚点对齐

用户18:42桌面截图中，同一竖图缩略图左侧有约半个画布宽的空白。与iOS另加13pt边距不同，Qt行外框已经对齐，但QLabel以最大缩略图矩形占位并AlignCenter，窄图在控件内部居中；openImagePreview还假定起止坐标始终居中。

范围只接MainWindow.cpp图片label对齐和预览sourceGeometry，MainWindowLayoutTest；Windows/Android对应端已同步，不触碰AgentChatPanel/MarkdownView/Loader/Graphics/DPR解码。自有不透明蓝色竖/横/小图×UiZoom1/2与真实MainWindow正文比较实际像素，保持原控件尺寸并核对打开/关闭动画起止rect。旧源码RED、修复后及正常App结果据实补记，复用原正常Release构建目录，证据`.cache/qt-media-alignment-20261207/`。

旧产品RED：竖/小图四个数据行失败，横图两个通过（含init/cleanup总4pass/4fail）。正常1x竖图正文415/图464，约右偏49逻辑像素，小图偏109；UiZoom2偏187.5/247.5。产品先按实际QLabel对齐与自然pixmap尺寸修复，保留占位及发送图片原排布。首轮绿色像素全部过，但横图在1x/2x两行未创建动画；进一步核对是pixmap自然宽度超过受限控件，已经裁切，原sourceGeometry本就要求裁切时直接打开。测试据实际可见完整性分两路：完整图严格比动画起止rect，裁切图要求无伪造动画；未改产品以强行创建动画。首轮11pass/2fail原日志保留。

第二轮绿色像素仍全部通过，但一处sourceFrame在预览前为280宽、返回后正常收敛为560宽，旧same-window槽也抓到解码后尚未容纳完整pixmap的临时布局而走直接打开。现等待普通布局能容纳解码后的自然像素尺寸，再执行稳定来源/动画断言，不调用activate制造测试专用几何，不改产品尺寸或放宽动画断言。第二轮11pass/2fail日志保留。

## 最终Mac验收

- `verified.log`新增竖/横/小图×UiZoom1/2六行、原像素预览/同一窗口开关动画/最大化单实例/背景稳定共五槽，QtTest含init/cleanup合13/0/0，11.118秒。最终六个来源在布局完成后均为完整可见，严格比较实际pixmap矩形与打开startValue/关闭endValue，未放宽断言。
- 全部新图可见左沿分别414（UiZoom1）/598（UiZoom2），对应正文首字墨迹415/600.5，只有1/2.5逻辑像素的字形bearing差。最初的49/109/187.5/247.5居中偏移已去掉。已查看旧竖图、最终竖图/小图实际窗口图。
- 正常Release OFF/OFF maichat与测试目标构建0，注释更新后最终同源构建0，正常bundle独立profile --smoke0。EXE 182917592B/SHA256 `f63ad118ef271dd3be824cd93fc4c8574a72bec1b4edc179eaac4ad2f9fcbd93`。不把字体回退/重复静态库链接警告报成产品编译失败。
- 本轮未修改Loader、Graphics、DPR解码、控件占位大小或已发送图片排布，也未重启或替换用户正在运行的Mac App。公开5.0.5资产未变。Windows对应端消费真实提交后另验，Android299为对端独立结果，本端已读回执及79c00078补记，不能代替Windows验收。

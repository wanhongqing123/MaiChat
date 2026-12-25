// 文件作用：整页 Skia 消息列表容器（UIScrollView + 一块 Skia 画布）。
// IM、创作中心本地/远端都把 Row 数组交给这一个视图，滚动和绘制只有一份代码。
#import <UIKit/UIKit.h>

NS_ASSUME_NONNULL_BEGIN

@interface MaiSkiaListView : UIScrollView
- (void)setSkiaRows:(NSArray<NSDictionary *> *)rows;
- (void)setTextScale:(CGFloat)scale;
@end

NS_ASSUME_NONNULL_END

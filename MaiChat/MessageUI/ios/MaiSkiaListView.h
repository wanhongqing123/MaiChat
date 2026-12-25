// 文件作用：整页 Skia 消息列表容器（UIScrollView + 一块 Skia 画布）。
// IM、创作中心本地/远端都把 Row 数组交给这一个视图，滚动和绘制只有一份代码。
#import <UIKit/UIKit.h>

NS_ASSUME_NONNULL_BEGIN

@interface MaiSkiaListView : UIScrollView
- (void)setSkiaRows:(NSArray<NSDictionary *> *)rows;
- (void)setTextScale:(CGFloat)scale;
// 滚到顶部附近或内容不足一屏时回调，由 Swift 侧触发历史加载。
@property (nonatomic, copy, nullable) void (^onNearTop)(void);
@end

NS_ASSUME_NONNULL_END

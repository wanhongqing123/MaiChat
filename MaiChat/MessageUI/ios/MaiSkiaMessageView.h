// 文件作用：iOS 宿主视图，把 MaiMessageUI 的 Row 用 Skia Graphite/Metal 画出来。
// 先以离屏 Graphite 渲染再上屏（UIImageView），避免依赖 CAMetalLayer 呈现时序。
#import <UIKit/UIKit.h>

NS_ASSUME_NONNULL_BEGIN

@interface MaiSkiaMessageView : UIView
// 每个字典对应 MaiMessageUI.h 的 Row：
// id, kind(text/tool/toolGroup/activity), side(incoming/outgoing), text, timestamp,
// showDivider, deliveryFailed, toolTitle, toolStatus, toolCompleted, toolFailed...
- (void)setSkiaRows:(NSArray<NSDictionary *> *)rows;
@end

NS_ASSUME_NONNULL_END

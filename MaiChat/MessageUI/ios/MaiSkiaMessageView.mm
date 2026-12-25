// 文件作用：Skia Graphite(Metal) 消息列表的 iOS 宿主实现。
// 与 Mac 离屏样本共用同一个 SkiaMessageRenderer；这里只负责 Graphite 上下文、
// Metal 渲染目标、像素回读和 UIImage 呈现。
#import "MaiSkiaMessageView.h"
#import "MaiSkiaListView.h"

#import <Metal/Metal.h>
#import <QuartzCore/QuartzCore.h>

#include "../MaiMessageUISkia.h"

#include "include/core/SkColor.h"
#include "include/core/SkColorSpace.h"
#include "include/core/SkImage.h"
#include "include/core/SkImageInfo.h"
#include "include/core/SkPixmap.h"
#include "include/core/SkSurface.h"
#include "include/gpu/graphite/Context.h"
#include "include/gpu/graphite/ContextOptions.h"
#include "include/gpu/graphite/Recorder.h"
#include "include/gpu/graphite/Surface.h"
#include "include/gpu/graphite/mtl/MtlBackendContext.h"
#include "include/ports/SkFontMgr_mac_ct.h"
#include "modules/skunicode/include/SkUnicode_apple.h"

#include <memory>
#include <string>
#include <vector>

using maichat::messageui::ListStyle;
using maichat::messageui::Row;
using maichat::messageui::RowKind;
using maichat::messageui::Side;
using maichat::messageui::SkiaMessageRenderer;

namespace {

std::string StringValue(NSDictionary *dict, NSString *key, NSString *fallback = @"") {
    id value = dict[key];
    if ([value isKindOfClass:NSString.class]) return std::string([(NSString *)value UTF8String]);
    return std::string([fallback UTF8String]);
}

bool BoolValue(NSDictionary *dict, NSString *key, bool fallback = false) {
    id value = dict[key];
    return [value isKindOfClass:NSNumber.class] ? [(NSNumber *)value boolValue] : fallback;
}

Row RowFromDictionary(NSDictionary *dict) {
    Row row;
    row.id = StringValue(dict, @"id");
    const std::string kind = StringValue(dict, @"kind", @"text");
    if (kind == "tool") row.kind = RowKind::tool;
    else if (kind == "toolGroup") row.kind = RowKind::toolGroup;
    else if (kind == "activity") row.kind = RowKind::activity;
    else row.kind = RowKind::text;
    row.side = StringValue(dict, @"side", @"incoming") == "outgoing" ? Side::outgoing : Side::incoming;
    row.text = StringValue(dict, @"text");
    row.timestamp = StringValue(dict, @"timestamp");
    row.showDivider = BoolValue(dict, @"showDivider", true);
    row.deliveryFailed = BoolValue(dict, @"deliveryFailed", false);
    row.tool.title = StringValue(dict, @"toolTitle");
    row.tool.status = StringValue(dict, @"toolStatus");
    row.tool.completed = BoolValue(dict, @"toolCompleted", false);
    row.tool.failed = BoolValue(dict, @"toolFailed", false);
    row.tool.pending = BoolValue(dict, @"toolPending", false);
    row.tool.running = BoolValue(dict, @"toolRunning", false);
    row.activityText = StringValue(dict, @"activityText");
    row.activityFailed = BoolValue(dict, @"activityFailed", false);
    return row;
}

struct SharedSkiaEngine {
    std::unique_ptr<skgpu::graphite::Context> context;
    std::unique_ptr<skgpu::graphite::Recorder> recorder;
    std::unique_ptr<SkiaMessageRenderer> renderer;
    bool ready = false;
};

SharedSkiaEngine &SharedEngine() {
    static SharedSkiaEngine engine;
    if (!engine.ready) {
        engine.ready = true;
        id<MTLDevice> device = MTLCreateSystemDefaultDevice();
        if (!device) return engine;
        skgpu::graphite::MtlBackendContext backend;
        // sk_cfp 的 reset() 是 adopt，不增加引用；用 __bridge_retained 把所有权交给 sk_cfp。
        backend.fDevice.reset((__bridge_retained CFTypeRef)device);
        backend.fQueue.reset((__bridge_retained CFTypeRef)[device newCommandQueue]);
        skgpu::graphite::ContextOptions options;
        engine.context = skgpu::graphite::ContextFactory::MakeMetal(backend, options);
        if (!engine.context) return engine;
        engine.recorder = engine.context->makeRecorder();
        ListStyle style;
        engine.renderer = std::make_unique<SkiaMessageRenderer>(
            style, SkFontMgr_New_CoreText(nullptr), SkUnicodes::Apple::Make());
    }
    return engine;
}

}  // namespace

@implementation MaiSkiaMessageView {
    UIImageView *_imageView;
    std::vector<Row> _rows;
}

- (instancetype)initWithFrame:(CGRect)frame {
    self = [super initWithFrame:frame];
    if (self) {
        self.backgroundColor = UIColor.whiteColor;
        _imageView = [[UIImageView alloc] initWithFrame:self.bounds];
        _imageView.contentMode = UIViewContentModeTopLeft;
        _imageView.backgroundColor = UIColor.whiteColor;
        [self addSubview:_imageView];
    }
    return self;
}

- (void)layoutSubviews {
    [super layoutSubviews];
    _imageView.frame = self.bounds;
    [self renderSkiaImage];
}

- (void)setSkiaRows:(NSArray<NSDictionary *> *)rows {
    _rows.clear();
    for (NSDictionary *dict in rows) {
        if ([dict isKindOfClass:NSDictionary.class]) _rows.push_back(RowFromDictionary(dict));
    }
    [self setNeedsLayout];
}

- (void)renderSkiaImage {
    SharedSkiaEngine &engine = SharedEngine();
    if (!engine.context || !engine.recorder || !engine.renderer || !_imageView) return;
    const CGFloat width = self.bounds.size.width;
    if (width <= 0) return;
    engine.renderer->setWidth(static_cast<float>(width));
    const float height = engine.renderer->layout(_rows);
    const int pixelWidth = static_cast<int>(width);
    const int pixelHeight = static_cast<int>(ceilf(height));
    if (pixelWidth <= 0 || pixelHeight <= 0) return;
    const SkImageInfo info = SkImageInfo::MakeN32Premul(pixelWidth, pixelHeight, SkColorSpace::MakeSRGB());
    auto surface = SkSurfaces::RenderTarget(engine.recorder.get(), info);
    if (!surface) return;
    SkCanvas *canvas = surface->getCanvas();
    canvas->clear(SK_ColorWHITE);
    engine.renderer->draw(canvas);
    auto recording = engine.recorder->snap();
    if (!recording) return;
    skgpu::graphite::InsertRecordingInfo insert;
    insert.fRecording = recording.get();
    if (engine.context->insertRecording(insert) != skgpu::graphite::InsertStatus::kSuccess) return;
    engine.context->submit(skgpu::graphite::SyncToCpu::kYes);
    auto snapshot = surface->makeImageSnapshot();
    if (!snapshot) return;
    struct Readback { __unsafe_unretained MaiSkiaMessageView *view; int width; int height; };
    auto *pending = new Readback{self, pixelWidth, pixelHeight};
    engine.context->asyncRescaleAndReadPixels(snapshot.get(), info, SkIRect::MakeWH(pixelWidth, pixelHeight),
        SkImage::RescaleGamma::kSrc, SkImage::RescaleMode::kNearest,
        [](SkImage::ReadPixelsContext raw, std::unique_ptr<const SkImage::AsyncReadResult> result) {
            Readback *job = static_cast<Readback *>(raw);
            if (!result || result->count() < 1) { delete job; return; }
            const void *data = result->data(0);
            const size_t bytesPerRow = result->rowBytes(0);
            const int width = job->width, height = job->height;
            MaiSkiaMessageView *__unsafe_unretained view = job->view;
            delete job;
            CFDataRef cf = CFDataCreate(nullptr, static_cast<const UInt8 *>(data), static_cast<CFIndex>(bytesPerRow * height));
            CGDataProviderRef provider = cf ? CGDataProviderCreateWithCFData(cf) : nullptr;
            if (cf) CFRelease(cf);
            CGImageRef cg = provider ? CGImageCreate(width, height, 8, 32, bytesPerRow,
                CGColorSpaceCreateDeviceRGB(), kCGImageAlphaPremultipliedLast, provider, nullptr, false, kCGRenderingIntentDefault) : nullptr;
            if (provider) CGDataProviderRelease(provider);
            if (!cg) return;
            UIImage *image = [UIImage imageWithCGImage:cg];
            CGImageRelease(cg);
            dispatch_async(dispatch_get_main_queue(), ^{ view->_imageView.image = image; });
        }, pending);
}

@end

@interface MaiSkiaListView () <UIScrollViewDelegate>
@end

@implementation MaiSkiaListView {
    UIImageView *_contentView;
    std::vector<Row> _rows;
    CGFloat _laidWidth;
    BOOL _didInitialScroll;
    CGFloat _textScale;
    CGFloat _previousContentHeight;
}

- (void)scrollViewDidScroll:(UIScrollView *)scrollView {
    if (scrollView.contentOffset.y + scrollView.adjustedContentInset.top < 80) {
        if (self.onNearTop) self.onNearTop();
    }
}

- (void)handleBackgroundTap:(UITapGestureRecognizer *)recognizer {
    if (recognizer.state == UIGestureRecognizerStateEnded) {
        // 输入框不在列表的视图树里，endEditing 要作用到整个窗口才能收起键盘。
        for (UIWindow *window in UIApplication.sharedApplication.windows) {
            [window endEditing:YES];
        }
    }
}
- (void)setTextScale:(CGFloat)scale {
    _textScale = scale > 0 ? scale : 1;
    _laidWidth = 0;
    [self setNeedsLayout];
}

- (instancetype)initWithFrame:(CGRect)frame {
    self = [super initWithFrame:frame];
    if (self) {
        self.backgroundColor = UIColor.whiteColor;
        self.alwaysBounceVertical = YES;
        self.keyboardDismissMode = UIScrollViewKeyboardDismissModeInteractive;
        self.delegate = self;
        UITapGestureRecognizer *tap = [[UITapGestureRecognizer alloc] initWithTarget:self action:@selector(handleBackgroundTap:)];
        tap.cancelsTouchesInView = NO;
        [self addGestureRecognizer:tap];
        _contentView = [[UIImageView alloc] init];
        _contentView.contentMode = UIViewContentModeTopLeft;
        _contentView.backgroundColor = UIColor.whiteColor;
        [self addSubview:_contentView];
    }
    return self;
}

- (void)setSkiaRows:(NSArray<NSDictionary *> *)rows {
    _rows.clear();
    for (NSDictionary *dict in rows) {
        if ([dict isKindOfClass:NSDictionary.class]) _rows.push_back(RowFromDictionary(dict));
    }
    _laidWidth = 0;
    [self setNeedsLayout];
}

- (void)layoutSubviews {
    [super layoutSubviews];
    const CGFloat width = self.bounds.size.width;
    if (width <= 0 || _rows.empty() || width == _laidWidth) return;
    SharedSkiaEngine &engine = SharedEngine();
    if (!engine.context || !engine.recorder || !engine.renderer) return;
    _laidWidth = width;
    // 自己创建的 UIScrollView 的 contentScaleFactor 可能仍是 1，必须取屏幕/窗口的真实缩放，
    // 否则 3x 屏上按 1x 渲染，字就会发虚。
    CGFloat scale = self.traitCollection.displayScale;
    if (scale <= 0) scale = self.window.screen.scale;
    if (scale <= 0) scale = UIScreen.mainScreen.scale;
    if (scale <= 0) scale = 3;
    engine.renderer->setWidth(static_cast<float>(width));
    engine.renderer->setTextScale(static_cast<float>(_textScale > 0 ? _textScale : 1));
    const float height = engine.renderer->layout(_rows);
    const int pixelWidth = static_cast<int>(lround(width * scale));
    const int pixelHeight = static_cast<int>(ceilf(height * scale));
    if (pixelWidth <= 0 || pixelHeight <= 0) return;
    const CGFloat oldHeight = _previousContentHeight;
    const CGFloat oldOffset = self.contentOffset.y;
    _previousContentHeight = height;
    _contentView.frame = CGRectMake(0, 0, width, height);
    self.contentSize = CGSizeMake(width, height);
    if (!_didInitialScroll) {
        // 首次排版完成后直接定位到最新消息（底部）。
        _didInitialScroll = YES;
        self.contentOffset = CGPointMake(0, MAX(0, height - self.bounds.size.height));
        if (height <= self.bounds.size.height && self.onNearTop) self.onNearTop();
    } else if (oldHeight > 0 && height != oldHeight) {
        const BOOL wasBottom = oldOffset + self.bounds.size.height >= oldHeight - 1;
        if (wasBottom) {
            // 在底部时跟随最新消息。
            self.contentOffset = CGPointMake(0, MAX(0, height - self.bounds.size.height));
        } else if (height > oldHeight) {
            // 前插历史后补偿偏移，保持正在阅读的位置不动。
            self.contentOffset = CGPointMake(0, oldOffset + (height - oldHeight));
        }
    }
    // 画布按物理像素创建，绘制时缩放按逻辑点排版，避免 3x 屏幕上字体被拉伸失真。
    const SkImageInfo info = SkImageInfo::MakeN32Premul(pixelWidth, pixelHeight);
    auto surface = SkSurfaces::RenderTarget(engine.recorder.get(), info);
    if (!surface) return;
    SkCanvas *canvas = surface->getCanvas();
    canvas->clear(SK_ColorWHITE);
    canvas->scale(scale, scale);
    engine.renderer->draw(canvas);
    auto snapshot = surface->makeImageSnapshot();
    auto recording = engine.recorder->snap();
    if (!snapshot || !recording) return;
    skgpu::graphite::InsertRecordingInfo insert;
    insert.fRecording = recording.get();
    if (engine.context->insertRecording(insert) != skgpu::graphite::InsertStatus::kSuccess) return;
    if (!engine.context->submit(skgpu::graphite::SyncToCpu::kYes)) return;
    // 回读成 RGBA，和 CGImage 的 kCGImageAlphaPremultipliedLast 字节序一致；先提交再读，避免读到未初始化的纹理（洋红）。
    const SkImageInfo readInfo = SkImageInfo::Make(pixelWidth, pixelHeight, kRGBA_8888_SkColorType,
                                                   kPremul_SkAlphaType, SkColorSpace::MakeSRGB());
    struct Readback { __unsafe_unretained MaiSkiaListView *view; int width; int height; };
    auto *pending = new Readback{self, pixelWidth, pixelHeight};
    engine.context->asyncRescaleAndReadPixels(snapshot.get(), readInfo, SkIRect::MakeWH(pixelWidth, pixelHeight),
        SkImage::RescaleGamma::kSrc, SkImage::RescaleMode::kNearest,
        [](SkImage::ReadPixelsContext raw, std::unique_ptr<const SkImage::AsyncReadResult> result) {
            Readback *job = static_cast<Readback *>(raw);
            if (!result || result->count() < 1) { delete job; return; }
            const void *data = result->data(0);
            const size_t bytesPerRow = result->rowBytes(0);
            const int width = job->width, height = job->height;
            MaiSkiaListView *__unsafe_unretained view = job->view;
            delete job;
            CFDataRef cf = CFDataCreate(nullptr, static_cast<const UInt8 *>(data), static_cast<CFIndex>(bytesPerRow * height));
            CGDataProviderRef provider = cf ? CGDataProviderCreateWithCFData(cf) : nullptr;
            if (cf) CFRelease(cf);
            CGImageRef cg = provider ? CGImageCreate(width, height, 8, 32, bytesPerRow,
                CGColorSpaceCreateDeviceRGB(), kCGImageAlphaPremultipliedLast, provider, nullptr, false, kCGRenderingIntentDefault) : nullptr;
            if (provider) CGDataProviderRelease(provider);
            if (!cg) return;
            UIImage *image = [UIImage imageWithCGImage:cg scale:view.traitCollection.displayScale > 0 ? view.traitCollection.displayScale : UIScreen.mainScreen.scale orientation:UIImageOrientationUp];
            CGImageRelease(cg);
            dispatch_async(dispatch_get_main_queue(), ^{ view->_contentView.image = image; });
        }, pending);
}

@end

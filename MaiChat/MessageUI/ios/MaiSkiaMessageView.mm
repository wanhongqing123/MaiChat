// 文件作用：Skia Graphite(Metal) 消息列表的 iOS 宿主实现。
// 与 Mac 离屏样本共用同一个 SkiaMessageRenderer；这里只负责 Graphite 上下文、
// Metal 渲染目标、像素回读和 UIImage 呈现。
#import "MaiSkiaMessageView.h"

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

}  // namespace

@implementation MaiSkiaMessageView {
    UIImageView *_imageView;
    std::unique_ptr<skgpu::graphite::Context> _context;
    std::unique_ptr<skgpu::graphite::Recorder> _recorder;
    std::unique_ptr<SkiaMessageRenderer> _renderer;
    std::vector<Row> _rows;
    BOOL _prepared;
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

- (void)prepareIfNeeded {
    if (_prepared) return;
    _prepared = YES;
    id<MTLDevice> device = MTLCreateSystemDefaultDevice();
    if (!device) return;
    skgpu::graphite::MtlBackendContext backend;
    backend.fDevice.reset((__bridge CFTypeRef)device);
    backend.fQueue.reset((__bridge CFTypeRef)[device newCommandQueue]);
    skgpu::graphite::ContextOptions options;
    _context = skgpu::graphite::ContextFactory::MakeMetal(backend, options);
    if (!_context) return;
    _recorder = _context->makeRecorder();
    if (!_recorder) return;
    ListStyle style;
    style.width = static_cast<float>(MAX(self.bounds.size.width, 1));
    auto fontMgr = SkFontMgr_New_CoreText(nullptr);
    auto unicode = SkUnicodes::Apple::Make();
    _renderer = std::make_unique<SkiaMessageRenderer>(style, std::move(fontMgr), std::move(unicode));
}

- (void)renderSkiaImage {
    [self prepareIfNeeded];
    if (!_context || !_recorder || !_renderer || !_imageView) return;
    const CGFloat width = self.bounds.size.width;
    if (width <= 0) return;
    ListStyle style = _renderer->style();
    style.width = static_cast<float>(width);
    // 重新设置宽度以触发行重排（同一行数据、仅宽度变化）。
    if (style.width != _renderer->style().width) {
        _renderer = std::make_unique<SkiaMessageRenderer>(style, SkFontMgr_New_CoreText(nullptr),
                                                          SkUnicodes::Apple::Make());
    }
    const float height = _renderer->layout(_rows);
    const int pixelWidth = static_cast<int>(width);
    const int pixelHeight = static_cast<int>(ceilf(height));
    if (pixelWidth <= 0 || pixelHeight <= 0) return;
    const SkImageInfo info = SkImageInfo::MakeN32Premul(pixelWidth, pixelHeight, SkColorSpace::MakeSRGB());
    auto surface = SkSurfaces::RenderTarget(_recorder.get(), info);
    if (!surface) return;
    SkCanvas *canvas = surface->getCanvas();
    canvas->clear(SK_ColorWHITE);
    _renderer->draw(canvas);
    auto recording = _recorder->snap();
    if (!recording) return;
    skgpu::graphite::InsertRecordingInfo insert;
    insert.fRecording = recording.get();
    if (_context->insertRecording(insert) != skgpu::graphite::InsertStatus::kSuccess) return;
    _context->submit(skgpu::graphite::SyncToCpu::kYes);

    auto snapshot = surface->makeImageSnapshot();
    if (!snapshot) return;
    struct Readback { __unsafe_unretained MaiSkiaMessageView *view; int width; int height; };
    auto *pending = new Readback{self, pixelWidth, pixelHeight};
    _context->asyncRescaleAndReadPixels(snapshot.get(), info, SkIRect::MakeWH(pixelWidth, pixelHeight),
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

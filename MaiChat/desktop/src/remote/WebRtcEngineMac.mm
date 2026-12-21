// ScreenCaptureKit publishes only after the controller has granted sharing.
// The transport owns no desktop authorization, IM identity or input policy.
#import <AppKit/AppKit.h>
#import <ScreenCaptureKit/ScreenCaptureKit.h>
#import "../../../RemoteDesktop/MCRemotePeer.h"
#include "remote/TrtcEngine.h"
#include <algorithm>
#include <cmath>

@interface MCViewerSurface : RTCMTLNSVideoView
@end
@implementation MCViewerSurface
// Keep pointer and keyboard focus on the existing Qt input capture surface.
- (NSView *)hitTest:(NSPoint)point { return nil; }
@end

@interface MCDisplayOutput : NSObject <SCStreamOutput, SCStreamDelegate>
@property(nonatomic, weak) MCRemotePeer *peer;
@property(nonatomic, strong) SCStream *stream;
@property(nonatomic, copy) void (^failure)(void);
- (void)start:(CGDirectDisplayID)display size:(CGSize)size;
- (void)stop;
@end
@implementation MCDisplayOutput
- (void)start:(CGDirectDisplayID)display size:(CGSize)size {
    __weak MCDisplayOutput *weak = self;
    [SCShareableContent getShareableContentExcludingDesktopWindows:NO onScreenWindowsOnly:YES
        completionHandler:^(SCShareableContent *content, NSError *error) {
        dispatch_async(dispatch_get_main_queue(), ^{
            MCDisplayOutput *current = weak;
            if (!current.peer) return;
            SCDisplay *target = nil;
            for (SCDisplay *item in content.displays)
                if (item.displayID == display) target = item;
            if (!target || error) { current.failure(); return; }
            SCContentFilter *filter = [[SCContentFilter alloc] initWithDisplay:target excludingWindows:@[]];
            SCStreamConfiguration *options = [SCStreamConfiguration new];
            options.width = size.width;
            options.height = size.height;
            options.minimumFrameInterval = CMTimeMake(1, 10);
            options.pixelFormat = kCVPixelFormatType_32BGRA;
            options.queueDepth = 3;
            options.showsCursor = YES;
            options.capturesAudio = NO;
            current.stream = [[SCStream alloc] initWithFilter:filter configuration:options delegate:current];
            NSError *problem = nil;
            if (![current.stream addStreamOutput:current type:SCStreamOutputTypeScreen
                            sampleHandlerQueue:dispatch_get_main_queue() error:&problem]) {
                current.failure(); return;
            }
            [current.stream startCaptureWithCompletionHandler:^(NSError *reason) {
                if (reason) dispatch_async(dispatch_get_main_queue(), ^{
                    MCDisplayOutput *live = weak;
                    if (live.peer) live.failure();
                });
            }];
        });
    }];
}
- (void)stream:(SCStream *)stream didStopWithError:(NSError *)error {
    dispatch_async(dispatch_get_main_queue(), ^{
        if (self.peer && self.stream == stream) self.failure();
    });
}
- (void)stream:(SCStream *)stream didOutputSampleBuffer:(CMSampleBufferRef)sample ofType:(SCStreamOutputType)type {
    if (stream != self.stream || type != SCStreamOutputTypeScreen || !CMSampleBufferIsValid(sample)) return;
    CVPixelBufferRef image = CMSampleBufferGetImageBuffer(sample);
    if (!image) return;
    RTCVideoFrame *frame = [[RTCVideoFrame alloc] initWithBuffer:[[RTCCVPixelBuffer alloc] initWithPixelBuffer:image]
        rotation:RTCVideoRotation_0 timeStampNs:CMTimeConvertScale(CMSampleBufferGetPresentationTimeStamp(sample),
            1000000000, kCMTimeRoundingMethod_Default).value];
    [self.peer pushFrame:frame];
}
- (void)stop {
    self.peer = nil;
    SCStream *stream = self.stream;
    self.stream = nil;
    [stream stopCaptureWithCompletionHandler:^(NSError *error) {}];
}
@end

namespace RemoteDesktop {
class WebRtcEngineMac final : public ITrtcEngine {
public:
    ~WebRtcEngineMac() override { stop(); }
    bool usesWebRtc() const override { return true; }
    QString sdkVersion() const override { return QStringLiteral("Google WebRTC M159"); }
    void setCustomMessageCallback(CustomMessageCallback value) override { input_ = std::move(value); }
    void setRemoteVideoCallback(RemoteVideoCallback value) override { video_ = std::move(value); }
    void setErrorCallback(ErrorCallback value) override { error_ = std::move(value); }
    void setRemoteVideoSizeCallback(RemoteVideoSizeCallback value) override { size_ = std::move(value); }
    void setDescriptionHandler(std::function<void(const QString&)> value) override { send_ = std::move(value); }
    void receiveDescription(const QString& sdp) override { [peer_ receiveDescription:sdp.toNSString()]; }
    bool isActive() const override { return peer_ != nil; }
    bool sendCustomMessage(int cmd, const QByteArray& bytes, bool, bool) override {
        return [peer_ sendInput:bytes.toNSData() command:cmd];
    }
    std::optional<CaptureGeometry> localCaptureGeometry() const override { return geometry_; }
    bool startScreenShare(const TrtcRoomParams& params) override {
        const auto display = CGMainDisplayID();
        const auto width = CGDisplayPixelsWide(display), height = CGDisplayPixelsHigh(display);
        if (!width || !height || (!CGPreflightScreenCaptureAccess() && !CGRequestScreenCaptureAccess())) return false;
        if (!start(params, true)) return false;
        const double scale = std::min({1.0, 1920.0 / width, 1080.0 / height});
        geometry_ = CaptureGeometry{QSize(int(width), int(height)), QRect(0,0,int(width),int(height)),
                                    CaptureContentMode::Fit, 1};
        capture_ = [MCDisplayOutput new];
        capture_.peer = peer_;
        capture_.failure = ^{ fail(QStringLiteral("屏幕采集失败，请检查屏幕录制权限")); };
        [capture_ start:display size:CGSizeMake(2 * std::round(width * scale / 2),
                                                2 * std::round(height * scale / 2))];
        return true;
    }
    bool startViewing(const TrtcRoomParams& params, void *window) override {
        if (!start(params, false)) return false;
        if (window) bindRemoteView(params.peerUserId, window);
        [peer_ startViewer];
        return true;
    }
    void bindRemoteView(const QString& user, void *window) override {
        if (!peer_ || user != remote_) return;
        NSView *parent = (__bridge NSView *)window;
        if (surface_.superview == parent) return;
        [surface_ removeFromSuperview];
        surface_ = nil;
        if (!parent) return;
        surface_ = [[MCViewerSurface alloc] initWithFrame:parent.bounds];
        surface_.autoresizingMask = NSViewWidthSizable | NSViewHeightSizable;
        [parent addSubview:surface_];
    }
    void stop() override {
        [capture_ stop];
        capture_ = nil;
        [peer_ close];
        peer_ = nil;
        [surface_ removeFromSuperview];
        surface_ = nil;
        geometry_.reset();
        resolution_ = {};
        remote_.clear();
    }
private:
    void fail(const QString& reason) {
        stop();
        if (error_) error_(-1, reason);
    }
    bool start(const TrtcRoomParams& params, bool sharing) {
        if (peer_ || params.peerUserId.isEmpty() || params.iceServers.isEmpty()) return false;
        id nodes = [NSJSONSerialization JSONObjectWithData:params.iceServers.toUtf8().toNSData() options:0 error:nullptr];
        if (![nodes isKindOfClass:NSArray.class]) return false;
        peer_ = [[MCRemotePeer alloc] initWithServers:nodes sharing:sharing];
        if (!peer_) return false;
        remote_ = params.peerUserId;
        peer_.sendDescription = ^(NSString *sdp) { if (send_) send_(QString::fromNSString(sdp)); };
        peer_.failed = ^(NSString *reason) { fail(QStringLiteral("远程连接中断，请重新连接")); };
        peer_.receivedInput = ^(int command, NSData *bytes) {
            if (input_) input_(remote_, command, QByteArray::fromNSData(bytes));
        };
        peer_.receivedFrame = ^(RTCVideoFrame *frame) {
            const QSize next(frame.width, frame.height);
            const bool first = resolution_.isEmpty();
            if (first && video_) video_(remote_, true);
            if (resolution_ != next) {
                resolution_ = next;
                if (size_) size_(remote_, next.width(), next.height());
                [surface_ setSize:CGSizeMake(frame.width, frame.height)];
            }
            [surface_ renderFrame:frame];
        };
        return true;
    }
    MCRemotePeer *peer_ = nil;
    MCDisplayOutput *capture_ = nil;
    MCViewerSurface *surface_ = nil;
    QString remote_;
    QSize resolution_;
    std::optional<CaptureGeometry> geometry_;
    std::function<void(const QString&)> send_;
    CustomMessageCallback input_;
    RemoteVideoCallback video_;
    ErrorCallback error_;
    RemoteVideoSizeCallback size_;
};

ITrtcEngine* createWebRtcEngineMac(const TrtcNetworkProxyConfig&) { return new WebRtcEngineMac(); }
}  // namespace RemoteDesktop

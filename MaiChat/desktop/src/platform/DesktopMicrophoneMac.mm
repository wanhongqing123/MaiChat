// The device runs independently of the editor and of any ASR network work.
// Request access only after an explicit press. A late permission grant must
// never open the microphone for a dismissed or replaced recording.
#import <AVFoundation/AVFoundation.h>
#import <CoreMedia/CoreMedia.h>

#include "platform/DesktopMicrophone.h"
#include <atomic>

namespace {
struct Capture {
    std::atomic_bool stopped{false};
    std::function<void(QByteArray)> pcm;
    std::function<void(QString)> error;
    void fail(QString reason) {
        if (!stopped.exchange(true)) error(std::move(reason));
    }
};
}

@interface MaiVoiceReceiver : NSObject <AVCaptureAudioDataOutputSampleBufferDelegate> {
@public
    std::shared_ptr<Capture> capture;
}
@end

@implementation MaiVoiceReceiver
- (void)captureOutput:(AVCaptureOutput*)output didOutputSampleBuffer:(CMSampleBufferRef)sample
       fromConnection:(AVCaptureConnection*)connection {
    if (capture->stopped.load()) return;
    const auto format = CMSampleBufferGetFormatDescription(sample);
    const auto* spec = format ? CMAudioFormatDescriptionGetStreamBasicDescription(format) : nullptr;
    const auto data = CMSampleBufferGetDataBuffer(sample);
    if (!data || !spec || spec->mFormatID != kAudioFormatLinearPCM || spec->mChannelsPerFrame != 1 ||
        spec->mBitsPerChannel != 16 || spec->mSampleRate != 16000 ||
        !(spec->mFormatFlags & kAudioFormatFlagIsSignedInteger) || (spec->mFormatFlags & kAudioFormatFlagIsBigEndian)) {
        capture->fail(QStringLiteral("麦克风输出格式不可用，请检查音频设备"));
        return;
    }
    const auto length = CMBlockBufferGetDataLength(data);
    if (!length) return;
    QByteArray bytes(qsizetype(length), Qt::Uninitialized);
    if (CMBlockBufferCopyDataBytes(data, 0, length, bytes.data()) != noErr) {
        capture->fail(QStringLiteral("读取麦克风失败"));
        return;
    }
    capture->pcm(std::move(bytes));
}
@end

namespace {
struct MacSession {
    AVCaptureSession* session = nil;
    AVCaptureAudioDataOutput* output = nil;
    MaiVoiceReceiver* receiver = nil;

    void open(const std::shared_ptr<Capture>& capture, dispatch_queue_t delivery) {
        if (capture->stopped.load()) return;
        @autoreleasepool {
            AVCaptureDevice* device = [AVCaptureDevice defaultDeviceWithMediaType:AVMediaTypeAudio];
            AVCaptureDeviceInput* input = device ? [AVCaptureDeviceInput deviceInputWithDevice:device error:nullptr] : nil;
            if (!input) return capture->fail(QStringLiteral("无法打开麦克风，请检查系统输入设备"));
            session = [AVCaptureSession new];
            output = [AVCaptureAudioDataOutput new];
            if (![session canAddInput:input]) return capture->fail(QStringLiteral("无法连接麦克风"));
            [session addInput:input];
            if (![session canAddOutput:output]) return capture->fail(QStringLiteral("无法建立音频输出"));
            [session addOutput:output];
            output.audioSettings = @{AVFormatIDKey: @(kAudioFormatLinearPCM), AVSampleRateKey: @16000,
                AVNumberOfChannelsKey: @1, AVLinearPCMBitDepthKey: @16, AVLinearPCMIsFloatKey: @NO,
                AVLinearPCMIsBigEndianKey: @NO, AVLinearPCMIsNonInterleaved: @NO};
            receiver = [MaiVoiceReceiver new];
            receiver->capture = capture;
            [output setSampleBufferDelegate:receiver queue:delivery];
            if (!capture->stopped.load()) [session startRunning];
            if (!session.running) capture->fail(QStringLiteral("录音启动失败，请检查麦克风"));
        }
    }
};

class MacMicrophone final : public DesktopMicrophone {
    dispatch_queue_t control_ = dispatch_queue_create("com.maichat.voice.control", DISPATCH_QUEUE_SERIAL);
    dispatch_queue_t delivery_ = dispatch_queue_create("com.maichat.voice.pcm", DISPATCH_QUEUE_SERIAL);
    std::shared_ptr<Capture> capture_ = std::make_shared<Capture>();
    std::shared_ptr<MacSession> session_ = std::make_shared<MacSession>();
public:
    ~MacMicrophone() override { stop(); }
    void start(std::function<void(QByteArray)> pcm, std::function<void(QString)> error) override {
        capture_->pcm = std::move(pcm);
        capture_->error = std::move(error);
        auto state = capture_;
        auto device = session_;
        auto control = control_;
        auto delivery = delivery_;
        void (^ready)(BOOL) = ^(BOOL allowed) {
            dispatch_async(control, ^{
                if (!allowed) state->fail(QStringLiteral("请在系统设置的隐私与安全性中允许麦克风访问"));
                else device->open(state, delivery);
            });
        };
        auto status = [AVCaptureDevice authorizationStatusForMediaType:AVMediaTypeAudio];
        if (status == AVAuthorizationStatusNotDetermined)
            [AVCaptureDevice requestAccessForMediaType:AVMediaTypeAudio completionHandler:ready];
        else ready(status == AVAuthorizationStatusAuthorized);
    }
    void stop() override {
        if (!session_) return;
        capture_->stopped.store(true);
        auto state = std::move(session_);
        dispatch_sync(control_, ^{
            [state->output setSampleBufferDelegate:nil queue:nullptr];
            [state->session stopRunning];
        });
        dispatch_sync(delivery_, ^{});
    }
};
}
std::unique_ptr<DesktopMicrophone> makeDesktopMicrophone() { return std::make_unique<MacMicrophone>(); }

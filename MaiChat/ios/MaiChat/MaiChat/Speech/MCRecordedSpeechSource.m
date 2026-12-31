#import "MCRecordedSpeechSource.h"

@implementation MCRecordedSpeechSource {
    NSData *_pcm;
    NSMutableData *_capture;
    BOOL _accepting;
    NSTimeInterval _firstFrameUptime;
    BOOL _useSnapshot;
    NSUInteger _offset;
    BOOL _running;
    NSTimeInterval _started;
    NSTimeInterval _nextSilence;
}
- (instancetype)initWithPCM:(NSData *)pcm {
    self = [super init];
    if (self) _pcm = [pcm copy];
    return self;
}
+ (instancetype)captureSource { return [[self alloc] initForCapture]; }
- (instancetype)initForCapture {
    self = [super init];
    if (self) {
        _capture = [NSMutableData data];
        _pcm = _capture;
        _accepting = YES;
    }
    return self;
}
- (BOOL)appendPCM:(NSData *)data {
    @synchronized(self) {
        // A late audio tap after release is harmless. Bound the input to
        // the same 20 minutes as recorded speech, with no file on disk.
        if (!_accepting) return YES;
        if (data.length % 2 || data.length > 32000 * 1200 - _pcm.length) return NO;
        if (!_firstFrameUptime && data.length) _firstFrameUptime = NSProcessInfo.processInfo.systemUptime;
        [_capture appendData:data];
        return YES;
    }
}
- (BOOL)sealCaptureForStreaming:(BOOL)streaming {
    @synchronized(self) {
        if (_accepting) {
            _accepting = NO;
            // No SDK has pulled a real sample yet. Skip opening a remote
            // stream just to replay the entire utterance after release.
            _useSnapshot = !streaming || _offset == 0;
        }
        return _useSnapshot;
    }
}
// Sample only the latest 20 ms for the low-rate waveform. Do not walk
// the entire recording or dispatch UI work from a capture callback.
- (double)meterLevel {
    int16_t samples[320];
    NSUInteger n;
    @synchronized(self) {
        n = MIN(_pcm.length / sizeof(int16_t), 320);
        if (!n) return 0;
        [_pcm getBytes:samples range:NSMakeRange(_pcm.length - n * 2, n * 2)];
    }
    double power = 0;
    for (NSUInteger i = 0; i < n; i++) power += (double)samples[i] * samples[i];
    if (!power) return 0;
    double db = 10 * log10(power / (n * 32768.0 * 32768.0));
    return MAX(0.0, MIN(1.0, (db + 55) / 50));
}
- (double)firstFrameUptime { @synchronized(self) { return _firstFrameUptime; } }
- (NSData *)sealedPCM {
    @synchronized(self) {
        return _accepting ? [NSData data] : [_pcm copy];
    }
}
- (NSString *)audioFilePath { return @""; }
- (BOOL)running { @synchronized(self) { return _running; } }
- (void)setRunning:(BOOL)running { @synchronized(self) { _running = running; } }
- (BOOL)recording { return self.running; }
- (double)durationSeconds { @synchronized(self) { return _pcm.length / 32000.0; } }
- (BOOL)exhausted { @synchronized(self) { return !_accepting && _offset == _pcm.length; } }
- (void)beginReading { self.running = YES; }
- (void)beginRealtimeReading {
    @synchronized(self) {
        if (_running) return;
        _started = NSProcessInfo.processInfo.systemUptime;
        _running = YES;
    }
}
// NUI requests input before opening its socket and reports MIC_ERROR
// after two seconds without data. Prime that path with silence only.
// Keep real samples at offset zero until TranscriptionStarted arrives.
- (NSData *)readNuiFrame:(NSInteger)length {
    @synchronized(self) {
        if (length <= 0 || _useSnapshot) return nil;
        if (!_started) {
            NSTimeInterval now = NSProcessInfo.processInfo.systemUptime;
            if (now < _nextSilence) return nil;
            _nextSilence = now + length / 32000.0;
            return [NSMutableData dataWithLength:(NSUInteger)length];
        }
    }
    return [self readData:length];
}
// The Objective-C SDK expects nil on success despite the header's nonnull
// default. Keep this callback at its native boundary, outside Swift actors.
- (void)start:(void (^)(BOOL, NSError * _Nullable))completion {
    [self beginReading];
    completion(YES, nil);
}
- (void)stop { self.running = NO; }

- (NSData *)readData:(NSInteger)expectLength {
    @synchronized(self) {
        if (!_running || _useSnapshot || expectLength <= 0 || _offset >= _pcm.length) return nil;
        if (_accepting && _pcm.length - _offset < (NSUInteger)expectLength) return nil;
        // Like the microphone buffer, return no data while the next sample
        // is not due. Do not sleep or call SDK control APIs on a pull thread.
        if (_started > 0 && NSProcessInfo.processInfo.systemUptime - _started < _offset / 32000.0)
            return nil;
        // Tencent requires complete frames. Only pad the final packet.
        NSMutableData *packet = [NSMutableData dataWithLength:(NSUInteger)expectLength];
        NSUInteger count = MIN(packet.length, _pcm.length - _offset);
        [_pcm getBytes:packet.mutableBytes range:NSMakeRange(_offset, count)];
        _offset += count;
        return packet;
    }
}
@end

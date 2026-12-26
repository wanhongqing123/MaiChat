#import "MCRecordedSpeechSource.h"

@implementation MCRecordedSpeechSource {
    NSData *_pcm;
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
- (NSString *)audioFilePath { return @""; }
- (BOOL)running { @synchronized(self) { return _running; } }
- (void)setRunning:(BOOL)running { @synchronized(self) { _running = running; } }
- (BOOL)recording { return self.running; }
- (double)durationSeconds { return _pcm.length / 32000.0; }
- (BOOL)exhausted { @synchronized(self) { return _offset == _pcm.length; } }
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
        if (length <= 0) return nil;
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
        if (!_running || expectLength <= 0 || _offset >= _pcm.length) return nil;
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

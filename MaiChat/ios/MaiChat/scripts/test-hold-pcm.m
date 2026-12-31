// Local microphone frames and remote ASR readiness have independent lifetimes.
// Exercise the real provider data source with synthetic samples and no network.
// From MaiChat/ios/MaiChat, compile with clang -fobjc-arc -fblocks
// -framework Foundation -F Pods/QCloudRealTime/standard/sdk/QCloudRealTime.xcframework/ios-arm64_armv7
// scripts/test-hold-pcm.m MaiChat/Speech/MCRecordedSpeechSource.m -o /tmp/maichat-hold-test
#import "../MaiChat/Speech/MCRecordedSpeechSource.h"
#include <assert.h>

int main(void) {
    @autoreleasepool {
        NSData *a = [@"abcd" dataUsingEncoding:NSUTF8StringEncoding];
        NSData *b = [@"ef" dataUsingEncoding:NSUTF8StringEncoding];
        NSData *expected = [@"abcdef" dataUsingEncoding:NSUTF8StringEncoding];

        MCRecordedSpeechSource *late = [[MCRecordedSpeechSource alloc] initForCapture];
        assert(late.firstFrameUptime == 0 && late.meterLevel == 0);
        assert([late appendPCM:a]);
        assert(late.meterLevel > 0 && late.meterLevel <= 1);
        double first = late.firstFrameUptime;
        assert(first > 0 && [late appendPCM:b] && late.firstFrameUptime == first);
        assert([late readData:4] == nil);
        assert([late sealCaptureForStreaming:NO]);
        assert([[late sealedPCM] isEqualToData:expected]);
        [late beginReading];
        assert([late readData:4] == nil);
        assert([late appendPCM:a] && [[late sealedPCM] isEqualToData:expected]);

        MCRecordedSpeechSource *live = [[MCRecordedSpeechSource alloc] initForCapture];
        [live beginReading];
        assert([live appendPCM:a] && [live readData:6] == nil);
        assert([live appendPCM:b] && [[live readData:4] isEqualToData:a]);
        assert(![live sealCaptureForStreaming:YES]);
        assert([[live readData:4] isEqualToData:[NSData dataWithBytes:"ef\0\0" length:4]]);
        assert(live.exhausted && [live readData:4] == nil);

        MCRecordedSpeechSource *waiting = [[MCRecordedSpeechSource alloc] initForCapture];
        assert([waiting appendPCM:a]);
        assert([[waiting readNuiFrame:4] isEqualToData:[NSMutableData dataWithLength:4]]);
        assert([waiting sealCaptureForStreaming:YES]);
        [waiting beginRealtimeReading];
        assert([waiting readNuiFrame:4] == nil && [[waiting sealedPCM] isEqualToData:a]);

        MCRecordedSpeechSource *empty = [[MCRecordedSpeechSource alloc] initForCapture];
        assert([empty sealCaptureForStreaming:NO]);
        assert([empty appendPCM:a] && empty.sealedPCM.length == 0);
        assert(empty.firstFrameUptime == 0);

        MCRecordedSpeechSource *file = [[MCRecordedSpeechSource alloc] initWithPCM:a];
        [file beginReading];
        assert([[file readData:4] isEqualToData:a] && file.exhausted);
        // Race a provider's first read against release. Exactly one path
        // should consume the recording, even if the reader starts late.
        for (int i = 0; i < 1000; i++) {
            MCRecordedSpeechSource *source = [MCRecordedSpeechSource captureSource];
            assert([source appendPCM:a]);
            [source beginReading];
            __block NSData *packet = nil;
            __block BOOL snapshot = NO;
            dispatch_apply(2, dispatch_get_global_queue(QOS_CLASS_USER_INITIATED, 0), ^(size_t index) {
                if (index == 0) packet = [source readData:4];
                else snapshot = [source sealCaptureForStreaming:YES];
            });
            assert((snapshot && !packet && [source.sealedPCM isEqualToData:a]) ||
                   (!snapshot && [packet isEqualToData:a] && source.exhausted));
        }
        puts("5 hold PCM cases and 1000 release races passed");
    }
}

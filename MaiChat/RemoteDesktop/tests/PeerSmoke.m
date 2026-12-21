// No screen access. Feed a synthetic frame through two real native peers.
// Reads transient TURN servers from stdin and never logs the SDP or keys.
#import "MCRemotePeer.h"
#import <CoreVideo/CoreVideo.h>

int main(int argc, char **argv) {
    // Host defaults must be safe even when one TCP route is unavailable.
    signal(SIGPIPE, SIG_DFL);
    @autoreleasepool {
        if ([[MCRemotePeer alloc] initWithServers:@[] sharing:NO] ||
            [[MCRemotePeer alloc] initWithServers:@[@{@"urls":@[@"stun:example.org"]}] sharing:NO]) return 2;
        NSData *data = [[NSFileHandle fileHandleWithStandardInput] readDataToEndOfFile];
        NSArray *servers = [NSJSONSerialization JSONObjectWithData:data options:0 error:nil];
        if (![servers isKindOfClass:NSArray.class] || !servers.count) return 2;
        MCRemotePeer *viewer = [[MCRemotePeer alloc] initWithServers:servers sharing:NO];
        MCRemotePeer *host = [[MCRemotePeer alloc] initWithServers:servers sharing:YES];
        if (!viewer || !host) return 3;
        __block BOOL failed = NO, frame = NO, key = NO, move = NO;
        __block int descriptions = 0;
        viewer.failed = host.failed = ^(NSString *reason) {
            fprintf(stderr, "Failure %s\n", reason.UTF8String);
            failed = YES;
        };
        viewer.sendDescription = ^(NSString *sdp) {
            ++descriptions;
            [host receiveDescription:sdp];
        };
        host.sendDescription = ^(NSString *sdp) {
            ++descriptions;
            [viewer receiveDescription:sdp];
        };
        viewer.receivedFrame = ^(RTCVideoFrame *video) {
            frame = video.width == 640 && video.height == 360;
        };
        NSData *button = [@"release" dataUsingEncoding:NSUTF8StringEncoding];
        NSData *pointer = [@"move" dataUsingEncoding:NSUTF8StringEncoding];
        host.receivedInput = ^(int cmd, NSData *packet) {
            if (cmd == 3 && [packet isEqual:button]) key = YES;
            else if (cmd == 2 && [packet isEqual:pointer]) move = YES;
            else failed = YES;
        };
        CVPixelBufferRef pixels = NULL;
        if (CVPixelBufferCreate(NULL, 640, 360, kCVPixelFormatType_32BGRA, NULL, &pixels)) return 4;
        CVPixelBufferLockBaseAddress(pixels, 0);
        memset(CVPixelBufferGetBaseAddress(pixels), 0x88, CVPixelBufferGetDataSize(pixels));
        CVPixelBufferUnlockBaseAddress(pixels, 0);
        RTCCVPixelBuffer *source = [[RTCCVPixelBuffer alloc] initWithPixelBuffer:pixels];
        CVPixelBufferRelease(pixels);
        [viewer startViewer];
        NSProcessInfo *info = [NSProcessInfo processInfo];
        double end = info.systemUptime + 24;
        while (!failed && !(frame && key && move) && info.systemUptime < end) {
            @autoreleasepool {
                [[NSRunLoop mainRunLoop] runUntilDate:[NSDate dateWithTimeIntervalSinceNow:.1]];
                if (!viewer.inputReady || !host.inputReady) continue;
                [host pushFrame:[[RTCVideoFrame alloc] initWithBuffer:source rotation:RTCVideoRotation_0
                    timeStampNs:(int64_t)(info.systemUptime * 1e9)]];
                if (!move) [viewer sendInput:pointer command:2];
                if (!key) [viewer sendInput:button command:3];
            }
        }
        [viewer close];
        [host close];
        fprintf(stdout, "relay-only sdp=%d frame=%d key=%d move=%d\n", descriptions, frame, key, move);
        return !failed && descriptions == 2 && frame && key && move &&
            ![viewer sendInput:button command:3] ? 0 : 5;
    }
}

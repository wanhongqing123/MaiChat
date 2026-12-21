// A single authorized one-to-one screen session. The owner must match the
// account, device and session before passing any IM signaling to this object.
#import <Foundation/Foundation.h>
#import <WebRTC/WebRTC.h>

NS_ASSUME_NONNULL_BEGIN
@interface MCRemotePeer : NSObject
@property(nonatomic, copy, nullable) void (^sendDescription)(NSString *sdp);
@property(nonatomic, copy, nullable) void (^receivedInput)(int command, NSData *packet);
@property(nonatomic, copy, nullable) void (^receivedFrame)(RTCVideoFrame *frame);
@property(nonatomic, copy, nullable) void (^failed)(NSString *reason);
@property(nonatomic, readonly) BOOL inputReady;
- (nullable instancetype)initWithServers:(NSArray<NSDictionary *> *)servers
                                 sharing:(BOOL)sharing;
- (instancetype)init NS_UNAVAILABLE;
// Start the viewer only after Accept. The sharing peer waits for its offer.
- (void)startViewer;
- (void)receiveDescription:(NSString *)sdp;
- (BOOL)sendInput:(NSData *)packet command:(int)command;
- (void)pushFrame:(RTCVideoFrame *)frame;
- (void)close;
@end
NS_ASSUME_NONNULL_END

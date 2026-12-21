// Apple implementation of MaiChat's native WebRTC transport. All session
// mutations and outward callbacks are serialized on the application's main queue.
#import "MCRemotePeer.h"
#include <signal.h>

@interface MCRemotePeer () <RTCPeerConnectionDelegate, RTCDataChannelDelegate, RTCVideoRenderer>
@end

// Both endpoints must use TURN. Reject a mixed or empty description before
// giving it to the peer or copying it to the IM transport.
static BOOL relayDescription(NSString *sdp) {
    if (![sdp hasPrefix:@"v=0"] || [sdp lengthOfBytesUsingEncoding:NSUTF8StringEncoding] > 32768)
        return NO;
    BOOL relay = NO;
    for (NSString *line in [sdp componentsSeparatedByCharactersInSet:NSCharacterSet.newlineCharacterSet]) {
        if (![line hasPrefix:@"a=candidate:"]) continue;
        NSArray *fields = [line componentsSeparatedByString:@" "];
        if (fields.count < 8 || ![fields[6] isEqual:@"typ"] || ![fields[7] isEqual:@"relay"]) return NO;
        relay = YES;
    }
    return relay;
}

@implementation MCRemotePeer {
    RTCPeerConnectionFactory *_factory;
    RTCPeerConnection *_connection;
    RTCVideoSource *_video;
    RTCVideoCapturer *_capturer;
    RTCVideoTrack *_remote;
    RTCDataChannel *_motion;
    RTCDataChannel *_reliable;
    BOOL _sharing, _started, _received, _published, _closed, _localReady;
    RTCVideoFrame *_initialFrame;
    BOOL _primingVideo, _gatheringGraceStarted;
    int64_t _lastVideoTime;
    NSUInteger _connectionRevision;
}

- (instancetype)initWithServers:(NSArray<NSDictionary *> *)servers sharing:(BOOL)sharing {
    self = [super init];
    if (!self) return nil;
    static dispatch_once_t once;
    static BOOL sslReady;
    dispatch_once(&once, ^{
        // Darwin may raise SIGPIPE on a failed TURN TCP write before the
        // peer can report a transport error. Preserve custom host handlers.
        struct sigaction action = {0};
        if (sigaction(SIGPIPE, NULL, &action) != 0) return;
        if (action.sa_handler == SIG_DFL) {
            action.sa_handler = SIG_IGN;
            if (sigaction(SIGPIPE, &action, NULL) != 0) return;
        }
        sslReady = RTCInitializeSSL();
    });
    if (!sslReady) return nil;
    _sharing = sharing;
    NSMutableArray *ice = [NSMutableArray array];
    for (NSDictionary *item in servers) {
        if (![item isKindOfClass:NSDictionary.class]) return nil;
        NSArray *urls = item[@"urls"];
        if (![urls isKindOfClass:NSArray.class] || !urls.count) return nil;
        for (NSString *url in urls) {
            if (![url isKindOfClass:NSString.class] ||
                (![url hasPrefix:@"turn:"] && ![url hasPrefix:@"turns:"])) return nil;
        }
        NSString *username = item[@"username"], *credential = item[@"credential"];
        if (![username isKindOfClass:NSString.class] ||
            ![credential isKindOfClass:NSString.class] || !username.length || !credential.length) return nil;
        [ice addObject:[[RTCIceServer alloc] initWithURLStrings:urls username:username credential:credential]];
    }
    if (!ice.count) return nil;
    RTCConfiguration *config = [RTCConfiguration new];
    config.sdpSemantics = RTCSdpSemanticsUnifiedPlan;
    config.iceServers = ice;
    config.bundlePolicy = RTCBundlePolicyMaxBundle;
    // Never disclose local candidates or fall back to a direct media path.
    config.iceTransportPolicy = RTCIceTransportPolicyRelay;
    _factory = [[RTCPeerConnectionFactory alloc] initWithEncoderFactory:[RTCDefaultVideoEncoderFactory new]
                                                        decoderFactory:[RTCDefaultVideoDecoderFactory new]];
    RTCMediaConstraints *constraints = [[RTCMediaConstraints alloc] initWithMandatoryConstraints:nil
                                                                            optionalConstraints:nil];
    _connection = [_factory peerConnectionWithConfiguration:config constraints:constraints delegate:self];
    RTCRtpTransceiverInit *options = [RTCRtpTransceiverInit new];
    if (sharing) {
        _video = [_factory videoSourceForScreenCast:YES];
        _capturer = [[RTCVideoCapturer alloc] initWithDelegate:_video];
        RTCVideoTrack *track = [_factory videoTrackWithSource:_video trackId:@"screen"];
        // addTrack allows Unified Plan to associate this sender with the
        // viewer’s recvonly offer. A pre-created transceiver would stay unbound.
        RTCRtpSender *sender = [_connection addTrack:track streamIds:@[@"desktop"]];
        if (!sender) return nil;
        RTCRtpParameters *parameters = sender.parameters;
        for (RTCRtpEncodingParameters *encoding in parameters.encodings) {
            encoding.maxBitrateBps = @1600000;
            encoding.maxFramerate = @10;
        }
        sender.parameters = parameters;
    } else {
        options.direction = RTCRtpTransceiverDirectionRecvOnly;
        if (![_connection addTransceiverOfType:RTCRtpMediaTypeVideo init:options]) return nil;
    }
    // Negotiated SCTP stream IDs equal the existing remote input command IDs.
    // Mouse motion is superseded by the next packet. Keys and releases cannot be lost.
    _motion = [self channel:2 reliable:NO];
    _reliable = [self channel:3 reliable:YES];
    if (!_motion || !_reliable) return nil;
    // The other device may disappear before sending an offer. Stop even if
    // the ICE state never changed and there was no disconnect callback.
    __weak MCRemotePeer *weak = self;
    dispatch_after(dispatch_time(DISPATCH_TIME_NOW, 30*NSEC_PER_SEC), dispatch_get_main_queue(), ^{
        MCRemotePeer *peer = weak;
        if (peer && !peer->_closed && !peer.inputReady) [peer fail:@"negotiation-timeout"];
    });
    return self;
}

- (RTCDataChannel *)channel:(int)stream reliable:(BOOL)reliable {
    RTCDataChannelConfiguration *config = [RTCDataChannelConfiguration new];
    config.isNegotiated = YES;
    config.channelId = stream;
    config.isOrdered = reliable;
    if (!reliable) config.maxRetransmits = 0;
    RTCDataChannel *channel = [_connection dataChannelForLabel:reliable ? @"input" : @"motion"
                                                 configuration:config];
    channel.delegate = self;
    return channel;
}

- (void)fail:(NSString *)reason {
    if (_closed) return;
    void (^callback)(NSString *) = self.failed;
    [self close];
    if (callback) callback(reason);
}

- (void)startViewer {
    if (_closed || _sharing || _started) return;
    _started = YES;
    [self makeDescription];
}

// Publish a single SDP with its gathered candidates. No candidate can race the
// original invitation, or be forwarded to another session as a standalone IM.
- (void)makeDescription {
    __weak MCRemotePeer *weak = self;
    [_connection setLocalDescriptionWithCompletionHandler:^(NSError *error) {
        dispatch_async(dispatch_get_main_queue(), ^{
            MCRemotePeer *peer = weak;
            if (!peer || peer->_closed) return;
            if (error) { [peer fail:@"local-description"]; return; }
            peer->_localReady = YES;
            if (peer->_connection.iceGatheringState == RTCIceGatheringStateComplete) [peer publish];
            dispatch_after(dispatch_time(DISPATCH_TIME_NOW, 5*NSEC_PER_SEC), dispatch_get_main_queue(), ^{
                [weak publish];
            });
        });
    }];
}

- (void)publish {
    if (_closed || _published || !_localReady) return;
    NSString *sdp = _connection.localDescription.sdp;
    if (!self.sendDescription || !relayDescription(sdp)) {
        [self fail:@"ice-gathering"];
        return;
    }
    _published = YES;
    self.sendDescription(sdp);
}

- (void)receiveDescription:(NSString *)sdp {
    if (_closed || _received || (!_sharing && !_published)) return;
    if (!relayDescription(sdp) || [sdp containsString:@"m=audio"] || ![sdp containsString:@"m=video"] ||
        ![sdp containsString:@"m=application"]) { [self fail:@"invalid-description"]; return; }
    _received = YES;
    RTCSessionDescription *description = [[RTCSessionDescription alloc]
        initWithType:_sharing ? RTCSdpTypeOffer : RTCSdpTypeAnswer sdp:sdp];
    __weak MCRemotePeer *weak = self;
    [_connection setRemoteDescription:description completionHandler:^(NSError *error) {
        dispatch_async(dispatch_get_main_queue(), ^{
            MCRemotePeer *peer = weak;
            if (!peer || peer->_closed) return;
            if (error) [peer fail:@"remote-description"];
            else if (peer->_sharing) [peer makeDescription];
        });
    }];
}

- (void)sendScreenFrame:(RTCVideoFrame *)frame {
    int64_t now = (int64_t)(NSProcessInfo.processInfo.systemUptime * 1e9);
    _lastVideoTime = MAX(_lastVideoTime + 1, now);
    RTCVideoFrame *sample = [[RTCVideoFrame alloc] initWithBuffer:frame.buffer
        rotation:frame.rotation timeStampNs:_lastVideoTime];
    [_video capturer:_capturer didCaptureVideoFrame:sample];
}

- (void)pushFrame:(RTCVideoFrame *)frame {
    if (!_sharing || _closed) return;
    // ScreenCaptureKit may pause entirely on an unchanged desktop. Keep
    // at most one sample until the encoder and receiver have both started.
    if (_connection.connectionState != RTCPeerConnectionStateConnected) {
        _initialFrame = frame;
        return;
    }
    _initialFrame = _primingVideo ? frame : nil;
    [self sendScreenFrame:frame];
}

- (void)primeScreenVideo:(NSUInteger)revision {
    // ICE connected does not mean the first sample reached the decoder.
    // Re-submit the latest image briefly with fresh capture timestamps.
    // Stop immediately on close/reconnect and never loop on a stale frame.
    _primingVideo = YES;
    if (_initialFrame) [self sendScreenFrame:_initialFrame];
    __weak MCRemotePeer *weak = self;
    for (NSNumber *delay in @[@160, @400, @900, @1800]) {
        dispatch_after(dispatch_time(DISPATCH_TIME_NOW, delay.longLongValue * NSEC_PER_MSEC),
                       dispatch_get_main_queue(), ^{
            MCRemotePeer *peer = weak;
            if (!peer || peer->_closed || peer->_connectionRevision != revision) return;
            if (peer->_initialFrame && peer->_connection.connectionState == RTCPeerConnectionStateConnected)
                [peer sendScreenFrame:peer->_initialFrame];
            if (delay.intValue == 1800) {
                peer->_initialFrame = nil;
                peer->_primingVideo = NO;
            }
        });
    }
}

- (BOOL)inputReady {
    return !_closed && _reliable.readyState == RTCDataChannelStateOpen &&
        _motion.readyState == RTCDataChannelStateOpen;
}

- (BOOL)sendInput:(NSData *)packet command:(int)command {
    if (_sharing || !self.inputReady || !packet.length || packet.length > 1024) return NO;
    RTCDataChannel *channel = command == 2 ? _motion : (command == 3 ? _reliable : nil);
    if (!channel || channel.bufferedAmount > 65536) return NO;
    return [channel sendData:[[RTCDataBuffer alloc] initWithData:packet isBinary:YES]];
}

- (void)dataChannel:(RTCDataChannel *)channel didReceiveMessageWithBuffer:(RTCDataBuffer *)buffer {
    if (!buffer.isBinary || !buffer.data.length || buffer.data.length > 1024) return;
    dispatch_async(dispatch_get_main_queue(), ^{
        if (self->_closed || !self->_sharing || !self.receivedInput) return;
        if (channel == self->_motion || channel == self->_reliable)
            self.receivedInput(channel == self->_motion ? 2 : 3, buffer.data);
    });
}

- (void)dataChannelDidChangeState:(RTCDataChannel *)channel {
    dispatch_async(dispatch_get_main_queue(), ^{
        if (channel.readyState == RTCDataChannelStateClosed) [self fail:@"input-closed"];
    });
}

- (void)peerConnection:(RTCPeerConnection *)pc didChangeIceGatheringState:(RTCIceGatheringState)state {
    if (state == RTCIceGatheringStateComplete) dispatch_async(dispatch_get_main_queue(), ^{ [self publish]; });
}

- (void)peerConnection:(RTCPeerConnection *)pc didChangeConnectionState:(RTCPeerConnectionState)state {
    dispatch_async(dispatch_get_main_queue(), ^{
        if (self->_closed) return;
        NSUInteger revision = ++self->_connectionRevision;
        if (state == RTCPeerConnectionStateConnected && self->_sharing) {
            [self primeScreenVideo:revision];
        } else if (state == RTCPeerConnectionStateFailed || state == RTCPeerConnectionStateClosed) {
            [self fail:@"connection-lost"];
        } else if (state == RTCPeerConnectionStateDisconnected) {
            // Allow short mobile network interruptions, never resume a stopped session.
            __weak MCRemotePeer *weak = self;
            dispatch_after(dispatch_time(DISPATCH_TIME_NOW, 8*NSEC_PER_SEC), dispatch_get_main_queue(), ^{
                MCRemotePeer *live = weak;
                if (live && !live->_closed && live->_connectionRevision == revision)
                    [live fail:@"connection-lost"];
            });
        }
    });
}

- (void)peerConnection:(RTCPeerConnection *)pc didAddReceiver:(RTCRtpReceiver *)receiver
               streams:(NSArray<RTCMediaStream *> *)streams {
    dispatch_async(dispatch_get_main_queue(), ^{
        if (self->_closed || self->_sharing || ![receiver.track isKindOfClass:RTCVideoTrack.class]) return;
        [self->_remote removeRenderer:self];
        self->_remote = (RTCVideoTrack *)receiver.track;
        [self->_remote addRenderer:self];
    });
}

- (void)renderFrame:(RTCVideoFrame *)frame {
    if (!frame) return;
    dispatch_async(dispatch_get_main_queue(), ^{
        if (!self->_closed && self.receivedFrame) self.receivedFrame(frame);
    });
}

- (void)setSize:(CGSize)size {}
- (void)peerConnection:(RTCPeerConnection *)pc didOpenDataChannel:(RTCDataChannel *)channel { [channel close]; }
- (void)peerConnection:(RTCPeerConnection *)pc didChangeSignalingState:(RTCSignalingState)state {}
- (void)peerConnection:(RTCPeerConnection *)pc didChangeIceConnectionState:(RTCIceConnectionState)state {}
- (void)peerConnection:(RTCPeerConnection *)pc didAddStream:(RTCMediaStream *)stream {}
- (void)peerConnection:(RTCPeerConnection *)pc didRemoveStream:(RTCMediaStream *)stream {}
- (void)peerConnectionShouldNegotiate:(RTCPeerConnection *)pc {}
- (void)peerConnection:(RTCPeerConnection *)pc didGenerateIceCandidate:(RTCIceCandidate *)candidate {
    // A slow/unreachable second TURN node must not consume the full gathering
    // timeout on both peers. Allow other relays a short window to join the
    // same SDP. Keep the original deadline when there is no relay candidate.
    if (![candidate.sdp containsString:@" typ relay"]) return;
    dispatch_async(dispatch_get_main_queue(), ^{
        if (self->_closed || self->_published || self->_gatheringGraceStarted) return;
        self->_gatheringGraceStarted = YES;
        __weak MCRemotePeer *weak = self;
        dispatch_after(dispatch_time(DISPATCH_TIME_NOW, 800 * NSEC_PER_MSEC), dispatch_get_main_queue(), ^{
            MCRemotePeer *peer = weak;
            if (peer && !peer->_closed && !peer->_published && relayDescription(peer->_connection.localDescription.sdp))
                [peer publish];
        });
    });
}
- (void)peerConnection:(RTCPeerConnection *)pc didRemoveIceCandidates:(NSArray<RTCIceCandidate *> *)candidates {}

- (void)close {
    if (_closed) return;
    _closed = YES;
    [_remote removeRenderer:self];
    _connection.delegate = nil;
    _motion.delegate = nil;
    _reliable.delegate = nil;
    [_connection close];
    _connection = nil;
    _remote = nil;
    _initialFrame = nil;
    _video = nil;
    _capturer = nil;
    _motion = nil;
    _reliable = nil;
    self.receivedFrame = nil;
    self.receivedInput = nil;
    self.sendDescription = nil;
    self.failed = nil;
}
@end

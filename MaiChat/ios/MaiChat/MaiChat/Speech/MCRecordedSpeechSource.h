// Both ASR SDKs pull mono, signed 16-bit 16 kHz PCM. This source is single-use
// and its cursor is shared only with callbacks for the current recognition.
#import <Foundation/Foundation.h>
#import <QCloudRealTime/QCloudAudioDataSource.h>

NS_ASSUME_NONNULL_BEGIN
NS_SWIFT_SENDABLE
@interface MCRecordedSpeechSource : NSObject <QCloudAudioDataSource>
- (instancetype)initWithPCM:(NSData *)pcm NS_SWIFT_NAME(init(pcm:));
- (instancetype)init NS_UNAVAILABLE;
// A hold produces PCM before credentials or a socket are ready. Sealing
// stops appends and selects exactly one consumer for the complete utterance.
+ (instancetype)captureSource NS_SWIFT_NAME(makeCapture());
- (instancetype)initForCapture;
- (BOOL)appendPCM:(NSData *)data NS_SWIFT_NAME(append(_:));
- (BOOL)sealCaptureForStreaming:(BOOL)streaming NS_SWIFT_NAME(seal(streaming:));
@property(nonatomic, readonly, copy) NSData *sealedPCM;
// Monotonic time of the first converted microphone frame. No samples logged.
@property(nonatomic, readonly) double firstFrameUptime;
@property(nonatomic, readonly) double meterLevel;
- (void)beginReading;
// NUI may pull the complete file before StartTranscription is acknowledged.
// Open this clock only after the service's TranscriptionStarted event.
- (void)beginRealtimeReading;
- (nullable NSData *)readNuiFrame:(NSInteger)length;
@property(nonatomic, readonly) BOOL exhausted;
@property(nonatomic, readonly) double durationSeconds;
@end
NS_ASSUME_NONNULL_END

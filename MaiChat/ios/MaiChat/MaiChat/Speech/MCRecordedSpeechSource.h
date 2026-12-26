// Both ASR SDKs pull mono, signed 16-bit 16 kHz PCM. This source is single-use
// and its cursor is shared only with callbacks for the current recognition.
#import <Foundation/Foundation.h>
#import <QCloudRealTime/QCloudAudioDataSource.h>

NS_ASSUME_NONNULL_BEGIN
NS_SWIFT_SENDABLE
@interface MCRecordedSpeechSource : NSObject <QCloudAudioDataSource>
- (instancetype)initWithPCM:(NSData *)pcm NS_SWIFT_NAME(init(pcm:));
- (instancetype)init NS_UNAVAILABLE;
- (void)beginReading;
// NUI may pull the complete file before StartTranscription is acknowledged.
// Open this clock only after the service's TranscriptionStarted event.
- (void)beginRealtimeReading;
- (nullable NSData *)readNuiFrame:(NSInteger)length;
@property(nonatomic, readonly) BOOL exhausted;
@property(nonatomic, readonly) double durationSeconds;
@end
NS_ASSUME_NONNULL_END

#import <Foundation/Foundation.h>

NS_ASSUME_NONNULL_BEGIN

/// Callback delivering one RGBA8888 software frame from the emulation thread.
/// `rgbaBytes` is valid only for the duration of the callback (size = width * height * 4).
typedef void (^RommVideoFrameHandler)(const uint8_t *rgbaBytes,
                                      uint32_t width,
                                      uint32_t height,
                                      double aspectRatio);

/// Objective-C bridge around the shared C++17 `romm::EmulationSession` engine.
@interface RommLibretroBridge : NSObject

@property (nonatomic, copy, nullable) RommVideoFrameHandler onVideoFrame;
@property (nonatomic, readonly) BOOL isRunning;
@property (nonatomic, readonly) uint64_t frameCount;
@property (nonatomic, readonly) uint32_t lastWidth;
@property (nonatomic, readonly) uint32_t lastHeight;
@property (nonatomic, readonly) double displayAspectRatio;
@property (nonatomic, readonly) uint64_t audioUnderrunFrames;
@property (nonatomic, readonly) uint64_t audioOverrunFrames;
@property (nonatomic, readonly, copy) NSString *lastError;

- (instancetype)init;

/// Resolves the executable path inside `<bundle>/Frameworks/<libraryStem>.framework/<libraryStem>`.
+ (nullable NSString *)bundledCorePathForStem:(NSString *)libraryStem;

- (BOOL)startWithCorePath:(NSString *)corePath
                systemDir:(NSString *)systemDir
                  saveDir:(NSString *)saveDir
              contentPath:(NSString *)contentPath
              coreOptions:(nullable NSDictionary<NSString *, NSString *> *)coreOptions
                    error:(NSError * _Nullable * _Nullable)error;

- (void)stop;
- (void)setPaused:(BOOL)paused;

- (void)updateInputForPort:(int32_t)port
               buttonsMask:(int32_t)buttonsMask
                     leftX:(int16_t)leftX
                     leftY:(int16_t)leftY
                    rightX:(int16_t)rightX
                    rightY:(int16_t)rightY
               leftTrigger:(int16_t)leftTrigger
              rightTrigger:(int16_t)rightTrigger;

- (BOOL)checkpointSaveRamToPath:(NSString *)savePath;
- (BOOL)restoreSaveRamFromPath:(NSString *)savePath;
- (BOOL)checkpointStateToPath:(NSString *)statePath;
- (BOOL)restoreStateFromPath:(NSString *)statePath;
- (void)configureAutosaveAtPath:(NSString *)savePath intervalSeconds:(int32_t)intervalSeconds;

@end

NS_ASSUME_NONNULL_END

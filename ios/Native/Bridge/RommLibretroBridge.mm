#import "RommLibretroBridge.h"

#import <AVFoundation/AVFoundation.h>
#import <os/log.h>
#import <dlfcn.h>

#include "emulation_session.h"
#include "audio_ring_buffer.h"
#include "pixel_format.h"
#include <native/engine/AudioSink.h>
#include <native/engine/DynamicLibrary.h>
#include <native/engine/LogSink.h>
#include <native/engine/VideoSink.h>

#include <atomic>
#include <cmath>
#include <cstring>
#include <memory>
#include <mutex>
#include <vector>

namespace {

// MARK: - IOSLogSink

class IOSLogSink final : public romm::log::LogSink {
public:
    IOSLogSink() : logger_(os_log_create("com.devduford.rommulus", "engine")) {}

    void log(romm::log::Severity severity, const std::string& tag, const std::string& message) override {
        os_log_type_t type = OS_LOG_TYPE_DEFAULT;
        switch (severity) {
            case romm::log::Severity::Debug: type = OS_LOG_TYPE_DEBUG; break;
            case romm::log::Severity::Info:  type = OS_LOG_TYPE_INFO; break;
            case romm::log::Severity::Warn:  type = OS_LOG_TYPE_DEFAULT; break;
            case romm::log::Severity::Error: type = OS_LOG_TYPE_ERROR; break;
        }
        os_log_with_type(logger_, type, "[%{public}s] %{public}s", tag.c_str(), message.c_str());
    }

private:
    os_log_t logger_;
};

// MARK: - IOSDynamicLibrary

class IOSDynamicLibrary final : public romm::dynamiclib::DynamicLibrary {
public:
    ~IOSDynamicLibrary() override { close(); }

    bool open(const std::string& path) override {
        close();
        dlerror();
        handle_ = dlopen(path.c_str(), RTLD_NOW | RTLD_LOCAL);
        if (!handle_) {
            const char* err = dlerror();
            lastError_ = err ? err : "dlopen failed";
            return false;
        }
        lastError_.clear();
        return true;
    }

    std::optional<void*> resolve(const std::string& symbol) override {
        if (!handle_) return std::nullopt;
        dlerror();
        void* sym = dlsym(handle_, symbol.c_str());
        if (!sym) {
            const char* err = dlerror();
            if (err) lastError_ = err;
            return std::nullopt;
        }
        return sym;
    }

    void close() override {
        if (handle_) {
            dlclose(handle_);
            handle_ = nullptr;
        }
    }

    std::string lastError() const override { return lastError_; }

private:
    void* handle_ = nullptr;
    std::string lastError_;
};

// MARK: - IOSAudioSink (AVAudioEngine + AVAudioSourceNode + lock-free ring buffer)

class IOSAudioSink final : public romm::audio::AudioSink {
public:
    IOSAudioSink() : ring_(16384) {}
    ~IOSAudioSink() override { stop(); }

    bool start(const romm::audio::StartConfig& config) override {
        stop();

        double rate = (config.sampleRate > 8000.0 && config.sampleRate <= 192000.0)
            ? config.sampleRate
            : 44100.0;
        ring_.reset();
        underruns_.store(0, std::memory_order_relaxed);
        overruns_.store(0, std::memory_order_relaxed);
        paused_.store(false, std::memory_order_relaxed);

        @autoreleasepool {
            NSError *sessionErr = nil;
            AVAudioSession *audioSession = [AVAudioSession sharedInstance];
            [audioSession setCategory:AVAudioSessionCategoryPlayback
                          withOptions:AVAudioSessionCategoryOptionMixWithOthers
                                error:&sessionErr];
            [audioSession setActive:YES error:&sessionErr];

            AVAudioFormat *format = [[AVAudioFormat alloc] initWithCommonFormat:AVAudioPCMFormatFloat32
                                                                     sampleRate:rate
                                                                       channels:2
                                                                    interleaved:NO];
            if (!format) return false;

            AVAudioEngine *engine = [[AVAudioEngine alloc] init];
            romm::AudioRingBuffer *ringPtr = &ring_;
            std::atomic<uint64_t> *underrunsPtr = &underruns_;
            std::atomic<bool> *pausedPtr = &paused_;

            // Pre-allocated scratch buffer for the realtime audio thread (no heap allocations in render block).
            auto scratch = std::make_shared<std::vector<int16_t>>(4096 * 2);

            AVAudioSourceNode *sourceNode = [[AVAudioSourceNode alloc]
                initWithFormat:format
                   renderBlock:^OSStatus(BOOL *isSilence,
                                         const AudioTimeStamp *timestamp,
                                         AVAudioFrameCount frameCount,
                                         AudioBufferList *outputData) {
                (void)timestamp;
                if (outputData->mNumberBuffers < 2) return noErr;
                float *left = (float *)outputData->mBuffers[0].mData;
                float *right = (float *)outputData->mBuffers[1].mData;
                if (!left || !right) return noErr;

                if (pausedPtr->load(std::memory_order_relaxed)) {
                    memset(left, 0, frameCount * sizeof(float));
                    memset(right, 0, frameCount * sizeof(float));
                    *isSilence = YES;
                    return noErr;
                }

                size_t toRead = std::min<size_t>(frameCount, scratch->size() / 2);
                size_t got = ringPtr->read(scratch->data(), toRead);
                constexpr float kScale = 1.0f / 32768.0f;
                for (size_t i = 0; i < got; ++i) {
                    left[i] = static_cast<float>((*scratch)[i * 2]) * kScale;
                    right[i] = static_cast<float>((*scratch)[i * 2 + 1]) * kScale;
                }
                if (got < frameCount) {
                    memset(left + got, 0, (frameCount - got) * sizeof(float));
                    memset(right + got, 0, (frameCount - got) * sizeof(float));
                    underrunsPtr->fetch_add(frameCount - got, std::memory_order_relaxed);
                    if (got == 0) *isSilence = YES;
                }
                return noErr;
            }];

            [engine attachNode:sourceNode];
            [engine connect:sourceNode to:engine.mainMixerNode format:format];
            NSError *startErr = nil;
            if (![engine startAndReturnError:&startErr]) {
                return false;
            }
            engine_ = engine;
            sourceNode_ = sourceNode;
        }
        return true;
    }

    void stop() override {
        @autoreleasepool {
            if (engine_) {
                [engine_ stop];
                if (sourceNode_) {
                    [engine_ detachNode:sourceNode_];
                }
                sourceNode_ = nil;
                engine_ = nil;
            }
        }
    }

    void pushSamples(const int16_t* interleaved, size_t frames) override {
        if (!interleaved || frames == 0) return;
        size_t written = ring_.write(interleaved, frames);
        if (written < frames) {
            overruns_.fetch_add(frames - written, std::memory_order_relaxed);
        }
    }

    void pause() override { paused_.store(true, std::memory_order_relaxed); }
    void resume() override { paused_.store(false, std::memory_order_relaxed); }
    uint64_t underrunFrames() const override { return underruns_.load(std::memory_order_relaxed); }
    uint64_t overrunFrames() const override { return overruns_.load(std::memory_order_relaxed); }

private:
    romm::AudioRingBuffer ring_;
    std::atomic<uint64_t> underruns_{0};
    std::atomic<uint64_t> overruns_{0};
    std::atomic<bool> paused_{false};
    AVAudioEngine *engine_ = nil;
    AVAudioSourceNode *sourceNode_ = nil;
};

// MARK: - IOSVideoSink

class IOSVideoSink final : public romm::video::VideoSink {
public:
    void setFrameHandler(RommVideoFrameHandler handler) {
        std::lock_guard<std::mutex> lock(mutex_);
        handler_ = [handler copy];
    }

    void attachWindow(romm::video::NativeWindowHandle /*window*/) override {}
    void detachWindow() override {
        std::lock_guard<std::mutex> lock(mutex_);
        handler_ = nil;
    }

    void setDisplayAspectRatio(double aspectRatio) override {
        aspectRatio_.store(aspectRatio, std::memory_order_relaxed);
    }

    void submitFrame(const void* data, unsigned width, unsigned height, size_t pitch,
                     enum retro_pixel_format format) override {
        if (!data || width == 0 || height == 0) return;

        RommVideoFrameHandler localHandler = nil;
        {
            std::lock_guard<std::mutex> lock(mutex_);
            localHandler = handler_;
        }
        if (!localHandler) return;

        const size_t requiredBytes = static_cast<size_t>(width) * static_cast<size_t>(height) * 4;
        if (rgbaBuffer_.size() < requiredBytes) {
            rgbaBuffer_.resize(requiredBytes);
        }

        const auto* srcBytes = static_cast<const uint8_t*>(data);
        for (unsigned row = 0; row < height; ++row) {
            const uint8_t* srcRow = srcBytes + static_cast<size_t>(row) * pitch;
            uint8_t* dstRow = rgbaBuffer_.data() + static_cast<size_t>(row) * width * 4;
            romm::video::convertRow(format, srcRow, dstRow, width);
        }

        double aspect = aspectRatio_.load(std::memory_order_relaxed);
        if (aspect <= 0.0) {
            aspect = static_cast<double>(width) / static_cast<double>(height);
        }
        localHandler(rgbaBuffer_.data(), width, height, aspect);
    }

private:
    std::mutex mutex_;
    RommVideoFrameHandler handler_ = nil;
    std::vector<uint8_t> rgbaBuffer_;
    std::atomic<double> aspectRatio_{0.0};
};

// Shared platform sink pointers installed once per process.
IOSVideoSink* gVideoSinkRaw = nullptr;
std::once_flag gPlatformInitOnce;

void ensurePlatformSinksInstalled() {
    std::call_once(gPlatformInitOnce, []() {
        romm::log::setSink(std::make_unique<IOSLogSink>());
        romm::dynamiclib::setFactory([]() -> std::unique_ptr<romm::dynamiclib::DynamicLibrary> {
            return std::make_unique<IOSDynamicLibrary>();
        });
        romm::audio::setSink(std::make_unique<IOSAudioSink>());
        auto videoSink = std::make_unique<IOSVideoSink>();
        gVideoSinkRaw = videoSink.get();
        romm::video::setSink(std::move(videoSink));
    });
}

}  // namespace

@implementation RommLibretroBridge {
    std::unique_ptr<romm::EmulationSession> _session;
    BOOL _ownsActiveSession;
}

- (instancetype)init {
    self = [super init];
    if (self) {
        ensurePlatformSinksInstalled();
        _session = std::make_unique<romm::EmulationSession>();
        _ownsActiveSession = NO;
    }
    return self;
}

- (void)dealloc {
    if (_ownsActiveSession) {
        [self stop];
    }
}

+ (nullable NSString *)bundledCorePathForStem:(NSString *)libraryStem {
    NSString *frameworksDir = [[NSBundle mainBundle] privateFrameworksPath];
    if (!frameworksDir) return nil;
    NSString *frameworkBinary = [[frameworksDir stringByAppendingPathComponent:[NSString stringWithFormat:@"%@.framework", libraryStem]]
        stringByAppendingPathComponent:libraryStem];
    if ([[NSFileManager defaultManager] fileExistsAtPath:frameworkBinary]) {
        return frameworkBinary;
    }
    // Fallback for bare dylib layout during local Simulator testing.
    NSString *dylibPath = [frameworksDir stringByAppendingPathComponent:[NSString stringWithFormat:@"lib%@.dylib", libraryStem]];
    if ([[NSFileManager defaultManager] fileExistsAtPath:dylibPath]) {
        return dylibPath;
    }
    return nil;
}

- (void)setOnVideoFrame:(RommVideoFrameHandler)onVideoFrame {
    _onVideoFrame = [onVideoFrame copy];
    if (_ownsActiveSession && gVideoSinkRaw) {
        gVideoSinkRaw->setFrameHandler(_onVideoFrame);
    }
}

- (BOOL)startWithCorePath:(NSString *)corePath
                systemDir:(NSString *)systemDir
                  saveDir:(NSString *)saveDir
              contentPath:(NSString *)contentPath
              coreOptions:(nullable NSDictionary<NSString *, NSString *> *)coreOptions
                    error:(NSError * _Nullable * _Nullable)error {
    if (!_session) {
        _session = std::make_unique<romm::EmulationSession>();
    }
    if (!_session->acquireProcessSlot()) {
        if (error) {
            *error = [NSError errorWithDomain:@"com.devduford.rommulus.emulation"
                                         code:1
                                     userInfo:@{NSLocalizedDescriptionKey: @"Another emulation session is already active."}];
        }
        return NO;
    }
    _ownsActiveSession = YES;
    if (gVideoSinkRaw && _onVideoFrame) {
        gVideoSinkRaw->setFrameHandler(_onVideoFrame);
    }

    if (coreOptions) {
        for (NSString *key in coreOptions) {
            NSString *val = coreOptions[key];
            _session->setCoreOptionOverride(key.UTF8String, val.UTF8String);
        }
    }

    bool ok = _session->start(corePath.UTF8String,
                              systemDir.UTF8String,
                              saveDir.UTF8String,
                              contentPath.UTF8String);
    if (!ok) {
        NSString *msg = [NSString stringWithUTF8String:_session->lastError().c_str()];
        if (gVideoSinkRaw) {
            gVideoSinkRaw->setFrameHandler(nil);
        }
        _session->releaseProcessSlot();
        _ownsActiveSession = NO;
        if (error) {
            *error = [NSError errorWithDomain:@"com.devduford.rommulus.emulation"
                                         code:2
                                     userInfo:@{NSLocalizedDescriptionKey: msg ?: @"Failed to start libretro core."}];
        }
        return NO;
    }
    return YES;
}

- (void)stop {
    if (!_ownsActiveSession) {
        return;
    }
    _ownsActiveSession = NO;
    if (gVideoSinkRaw) {
        gVideoSinkRaw->setFrameHandler(nil);
    }
    if (_session) {
        _session->stop();
        _session->releaseProcessSlot();
    }
}

- (void)setPaused:(BOOL)paused {
    if (_session) {
        _session->setPaused(paused ? true : false);
    }
}

- (void)updateInputForPort:(int32_t)port
               buttonsMask:(int32_t)buttonsMask
                     leftX:(int16_t)leftX
                     leftY:(int16_t)leftY
                    rightX:(int16_t)rightX
                    rightY:(int16_t)rightY
               leftTrigger:(int16_t)leftTrigger
              rightTrigger:(int16_t)rightTrigger {
    if (_session) {
        _session->updateInputState(port, buttonsMask, leftX, leftY, rightX, rightY, leftTrigger, rightTrigger);
    }
}

- (BOOL)checkpointSaveRamToPath:(NSString *)savePath {
    return _session ? (_session->checkpointSaveRam(savePath.UTF8String) ? YES : NO) : NO;
}

- (BOOL)restoreSaveRamFromPath:(NSString *)savePath {
    return _session ? (_session->restoreSaveRam(savePath.UTF8String) ? YES : NO) : NO;
}

- (BOOL)checkpointStateToPath:(NSString *)statePath {
    return _session ? (_session->checkpointState(statePath.UTF8String) ? YES : NO) : NO;
}

- (BOOL)restoreStateFromPath:(NSString *)statePath {
    return _session ? (_session->restoreState(statePath.UTF8String) ? YES : NO) : NO;
}

- (void)configureAutosaveAtPath:(NSString *)savePath intervalSeconds:(int32_t)intervalSeconds {
    if (_session) {
        _session->configureAutosave(savePath.UTF8String, std::chrono::seconds(intervalSeconds));
    }
}

- (BOOL)isRunning {
    return _session ? (_session->isRunning() ? YES : NO) : NO;
}

- (uint64_t)frameCount {
    return _session ? _session->diagnostics().frameCount.load() : 0;
}

- (uint32_t)lastWidth {
    return _session ? _session->diagnostics().lastWidth.load() : 0;
}

- (uint32_t)lastHeight {
    return _session ? _session->diagnostics().lastHeight.load() : 0;
}

- (double)displayAspectRatio {
    if (!_session) return 4.0 / 3.0;
    uint32_t micros = _session->diagnostics().displayAspectRatioMicros.load();
    return micros > 0 ? (static_cast<double>(micros) / 1000000.0) : (4.0 / 3.0);
}

- (uint64_t)audioUnderrunFrames {
    return _session ? _session->diagnostics().audioUnderrunFrames.load() : 0;
}

- (uint64_t)audioOverrunFrames {
    return _session ? _session->diagnostics().audioOverrunFrames.load() : 0;
}

- (NSString *)lastError {
    if (!_session) return @"";
    return [NSString stringWithUTF8String:_session->lastError().c_str()] ?: @"";
}

@end

#include "transport.hpp"
#include "video.h"
#include "../ui/romm_app_dsi.hpp"
#include "rommdsi/romm_url.hpp"
#include <nds.h>
#include <nds/cothread.h>
#include <nds/system_counter.h>
#include <opus.h>
#include <algorithm>
#include <atomic>
#include <cstdio>
#include <cstring>

namespace {
char decoderMessage[128];
}

extern "C" void log_printf(const char* format, ...) {
    va_list args;
    va_start(args, format);
    std::vsnprintf(decoderMessage, sizeof(decoderMessage), format, args);
    va_end(args);
}

namespace rommdsi {
namespace {
using namespace stream;

// Only one thread uses the HTTP handle at a time. Join before releasing the
// claim so a delayed heartbeat can't race the final DELETE.
class Heartbeat {
    Sessions& sessions_;
    const StreamingSessionClaim& claim_;
    cothread_t worker_ = -1;
    uint64_t last_ = nowMs();
    HttpResponse response_;
public:
    Heartbeat(Sessions& sessions, const StreamingSessionClaim& claim) : sessions_(sessions), claim_(claim) {}
    ~Heartbeat() {
        if (worker_ < 0) return;
        while (!cothread_has_joined(worker_)) cothread_yield_irq(IRQ_VBLANK);
        cothread_delete(worker_);
    }
    bool update(uint64_t now) {
        if (worker_ >= 0) {
            cothread_yield();
            if (!cothread_has_joined(worker_)) return true;
            cothread_delete(worker_);
            worker_ = -1;
            if (!response_.ok()) return false;
        }
        if (now - last_ < 15000) return true;
        last_ = now;
        worker_ = cothread_create_priority([](void* ctx) {
            auto& self = *static_cast<Heartbeat*>(ctx);
            self.response_ = self.sessions_.heartbeat(self.claim_);
            return 0;
        }, this, 48 * 1024, 0, 0);
        return worker_ >= 0;
    }
};

// The ARM7 plays a looping PCM buffer. Track its read head using the same
// bus clock divider as the sound timer, and never overwrite unplayed audio.
class Audio {
    static constexpr int Rate = AudioRate;
    static constexpr int Divider = (BUS_CLOCK / 2 + Rate / 2) / Rate;
    static constexpr int Capacity = 4096;
    static constexpr int Prebuffer = Rate * 100 / 1000;
    static constexpr unsigned StackSize = 64 * 1024;
    static constexpr unsigned MaxAgeMs = 100;
    struct Job {
        uint64_t arrival;
        uint32_t timestamp;
        uint8_t data[4096];
        int length;
        int16_t pcm[Rate * 120 / 1000];
        int samples;
    };
    std::array<Job, 16> jobs_;
    unsigned submitted_ = 0, consumed_ = 0;
    cosema_t pending_{}, completed_{};
    std::atomic<bool> stopping_{false};
    cothread_t worker_ = -1;
    void* stack_ = nullptr;
    OpusDecoder* fastDecoder_ = nullptr;
    OpusDecoder* decoder_ = nullptr;
    int channel_ = -1;
    uint64_t start_ = 0, written_ = 0;
    uint32_t expectedTimestamp_ = 0;
    int16_t bridge_[MaxGapSamples];
    uint16_t next_ = 0;
    bool started_ = false;
    alignas(32) int16_t ring_[Capacity]{};

    // Only the worker touches the decoder. The session owns each slot until
    // submission and again after completion, including all ARM7 sound calls.
    int decode() {
        unsigned index = 0;
        for (;;) {
            cosema_wait(&pending_);
            if (stopping_.load()) return 0;
            auto& job = jobs_[index++ % jobs_.size()];
            job.samples = nowMs() - job.arrival > MaxAgeMs ? 0 :
                opus_decode(decoder_, job.data, job.length, job.pcm, std::size(job.pcm), 0);
            cosema_signal(&completed_);
            // Share the CPU with the media thread, but never process an entire
            // audio burst before giving the pad and video a turn.
            cothread_yield();
        }
    }

    bool start() {
        if (!cosema_init(&pending_, 0) || !cosema_init(&completed_, 0)) return false;
        if (fastDecoder_) {
            if (opus_decoder_init(fastDecoder_, Rate, 1) != OPUS_OK) return false;
            decoder_ = fastDecoder_;
        } else {
            int error;
            decoder_ = opus_decoder_create(Rate, 1, &error);
        }
        if (!decoder_) return false;
        stopping_.store(false);
        auto entry = [](void* ctx) { return static_cast<Audio*>(ctx)->decode(); };
        worker_ = stack_ ? cothread_create_priority_manual(entry, this, stack_, StackSize, 0, 0)
                         : cothread_create_priority(entry, this, StackSize, 0, 0);
        if (worker_ < 0) return false;
        soundEnable();
        return true;
    }

    void stop() {
        if (channel_ >= 0) soundKill(channel_);
        channel_ = -1;
        written_ = 0;
    }
public:
    unsigned drops = 0, packets = 0, underruns = 0, decodedSamples = 0, bridgedSamples = 0;
    ~Audio() { reset(); }
    bool reserveMemory() {
        // Reclaim the same prefix on every AVC reset before PVAVC can allocate.
        if (fastmem_size() < 512 * 1024) return true;
        void* base = fastmem_alloc(StackSize, 32);
        if (!base || (stack_ && base != stack_)) return false;
        stack_ = base;
        auto* state = static_cast<OpusDecoder*>(fastmem_alloc(opus_decoder_get_size(1), 32));
        if (!state || (fastDecoder_ && state != fastDecoder_)) return false;
        fastDecoder_ = state;
        return true;
    }
    void reset() {
        stop();
        if (worker_ >= 0) {
            stopping_.store(true);
            cosema_signal(&pending_);
            while (!cothread_has_joined(worker_)) cothread_yield_irq(IRQ_VBLANK);
            cothread_delete(worker_);
            worker_ = -1;
            soundDisable();
        }
        if (decoder_) {
            if (decoder_ != fastDecoder_) opus_decoder_destroy(decoder_);
            decoder_ = nullptr;
        }
        submitted_ = consumed_ = 0;
        started_ = false;
    }
    bool tick() {
        if (worker_ < 0) return true;
        while (cosema_try_wait(&completed_)) {
            auto& job = jobs_[consumed_++ % jobs_.size()];
            if (job.samples < 0) return false;
            // A completed packet is already paid for. Don't discard it just
            // because video kept the session thread busy after decoding.
            if (!job.samples) ++drops;
            else {
                decodedSamples += job.samples;
                if (!play(job.pcm, job.samples, job.timestamp)) return false;
            }
        }
        if (channel_ >= 0 && (systemCounterGetTicks() - start_) * 32 / Divider >= written_) {
            ++underruns;
            stop();
        }
        return true;
    }
    bool push(const rtc::RtpHeaderInfo& h, const uint8_t* data, PlaybackPacing& pacing) {
        if (!h.payloadLen || (started_ && static_cast<int16_t>(h.seq - next_) < 0)) return true;
        ++packets;
        bool continuous = started_ && h.seq == next_;
        next_ = h.seq + 1;
        started_ = true;
        if (worker_ < 0 && !start()) return false;
        const auto now = nowMs();
        int samples = opus_packet_get_nb_samples(data, h.payloadLen, Rate);
        if (samples < 0) return false;
        if (pacing.shouldBridge(now, continuous ? samples : 0)) {
            ++drops;
            return true;
        }
        if (submitted_ - consumed_ >= jobs_.size() && !tick()) return false;
        if (submitted_ - consumed_ >= jobs_.size()) {
            ++drops;
            return true;
        }
        auto& job = jobs_[submitted_++ % jobs_.size()];
        if (h.payloadLen > sizeof(job.data)) return false;
        job.arrival = now;
        job.timestamp = h.timestamp;
        job.length = h.payloadLen;
        std::memcpy(job.data, data, h.payloadLen);
        cosema_signal(&pending_);
        return true;
    }
private:
    void append(const int16_t* pcm, int n) {
        int offset = written_ % Capacity;
        int first = std::min(n, Capacity - offset);
        std::memcpy(ring_ + offset, pcm, first * sizeof(int16_t));
        DC_FlushRange(ring_ + offset, first * sizeof(int16_t));
        if (first < n) {
            std::memcpy(ring_, pcm + first, (n - first) * sizeof(int16_t));
            DC_FlushRange(ring_, (n - first) * sizeof(int16_t));
        }
        written_ += n;
    }
    bool play(const int16_t* pcm, int n, uint32_t timestamp) {
        uint64_t read = 0;
        if (channel_ >= 0) {
            read = (systemCounterGetTicks() - start_) * 32 / Divider;
            if (read >= written_) {
                ++underruns;
                stop();
                read = 0;
            } else if (written_ + n > read + Capacity) {
                // Keep the playing buffer intact on a burst rather than
                // killing the channel and starting a new prebuffer.
                ++drops;
                expectedTimestamp_ = timestamp + n * (OpusClock / Rate);
                return true;
            }
        }
        unsigned gap = bridgeAudioGap(expectedTimestamp_, timestamp, ring_, Capacity, written_, pcm, n, bridge_);
        if (gap && written_ + gap + n <= read + Capacity && written_ - read < Prebuffer) {
            append(bridge_, gap);
            bridgedSamples += gap;
        }
        expectedTimestamp_ = timestamp + n * (OpusClock / Rate);
        append(pcm, n);
        if (channel_ < 0 && written_ >= Prebuffer) {
            channel_ = soundPlaySample(ring_, SoundFormat_16Bit, sizeof(ring_), Rate, 100, 64, true, 0);
            if (channel_ < 0) return false;
            start_ = systemCounterGetTicks();
        }
        return true;
    }
};

class Player {
    static constexpr unsigned VideoStackSize = 48 * 1024;
    VideoFrames frames_;
    PlaybackPacing pacing_;
    void* videoStack_ = nullptr;
    void* decoder_ = nullptr;
    cothread_t videoWorker_ = -1;
    cosema_t submitted_{}, completed_{};
    std::atomic<bool> stopping_{false};
    bool busy_ = false, display_ = true, decoded_ = false, screenReady_ = false;
    uint32_t timestamp_ = 0, decodeTicks_ = 0;
    unsigned skipped_ = 0, maxQueueMs_ = 0, totalQueueMs_ = 0, queuedFrames_ = 0;
    Audio audio_;
    PadRefresh padRefresh_;
    bool pad_ = false;
    uint64_t lastPad_ = 0, lastInput_ = 0;
    bool videoActive_ = false;
    uint32_t videoTicks_ = 0;
    unsigned maxInputMs_ = 0;
    unsigned decodeErrors_ = 0, waiting_ = 0, lastPictures_ = 0;

    void picture(const VideoQueue::Packet& packet, bool newerFrame) {
        const auto& h = packet.header;
        auto result = frames_.push(h, packet.payload.data());
        if (result == VideoFrames::Result::Pending) return;
        if (result == VideoFrames::Result::NeedKeyframe) {
            if (h.marker) ++waiting_;
            transport.requestKeyframe();
            return;
        }
        if (!decoder_) {
            if (!reserveMemory()) {
                transport.error = "Cannot reserve stream memory";
                return;
            }
            VdecOptions options{};
            options.kind = VDEC_PVAVC;
            decoder_ = vdec_backend_pvavc.open(&options);
            if (!decoder_) {
                transport.error = "No memory for AVC";
                return;
            }
        }
        // Hand off at most one access unit. Keep reference pictures decoded,
        // but save the RGB conversion and VBlank wait when already behind.
        uint64_t now = nowMs();
        unsigned queuedMs = now - packet.arrived;
        maxQueueMs_ = std::max(maxQueueMs_, queuedMs);
        totalQueueMs_ += queuedMs;
        ++queuedFrames_;
        display_ = !videoActive_ || pacing_.shouldDisplay(now, queuedMs, newerFrame);
        timestamp_ = h.timestamp;
        busy_ = true;
        cosema_signal(&submitted_);
    }

    bool reserveMemory() {
        // Recreate the worker reservations at the same addresses on an AVC
        // reset, before any new decoder allocation can reuse their memory.
        fastmem_reset();
        if (fastmem_size() < 512 * 1024) return true;
        void* base = fastmem_alloc(VideoStackSize, 32);
        if (!base || (videoStack_ && base != videoStack_)) return false;
        videoStack_ = base;
        return audio_.reserveMemory();
    }

    int decodeVideo() {
        for (;;) {
            cosema_wait(&submitted_);
            if (stopping_.load()) return 0;
            uint32_t before = systemCounterGetTicks();
            auto& au = frames_.frame;
            const size_t size = au.size();
            au.resize(size + 64, 0); // Word reads at the end of the last NAL.
            VdecPicture pic{};
            decoded_ = vdec_backend_pvavc.decode(decoder_, au.data(), size, timestamp_, false, &pic) == 1 &&
                       pic.width == Width && pic.height == Height;
            if (decoded_ && display_) {
                if (!screenReady_) {
                    setup_video(Width, Height);
                    screenReady_ = true;
                }
                render_picture(&pic);
                present_picture();
            }
            decodeTicks_ = uint32_t(systemCounterGetTicks()) - before;
            cosema_signal(&completed_);
        }
    }

    void finishVideo() {
        if (!busy_ || !cosema_try_wait(&completed_)) return;
        busy_ = false;
        videoTicks_ += decodeTicks_;
        if (!decoded_) {
            ++decodeErrors_;
            vdec_backend_pvavc.close(decoder_);
            decoder_ = nullptr;
            frames_.lost();
            transport.requestKeyframe();
            return;
        }
        if (!display_) {
            ++skipped_;
            return;
        }
        videoActive_ = true;
        ++pictures;
        lastFrame = nowMs();
    }

public:
    Transport transport;
    unsigned pictures = 0;
    uint64_t lastFrame = 0;
    bool audioEnabled() const { return pacing_.audioEnabled(); }
    explicit Player(bool audioOn = true) : pacing_(audioOn) {
        transport.video = [this](const auto& packet, bool newerFrame) {
            picture(packet, newerFrame);
        };
        transport.audio = [this](const auto& h, const auto* data) {
            if (!videoActive_ || !audioEnabled()) return;
            if (busy_) {
                auto now = nowMs();
                pacing_.observeQueue(now, transport.queuedVideoMs(now));
            }
            if (!audio_.push(h, data, pacing_)) transport.error = "Opus playback failed";
        };
    }
    bool startVideo() {
        if (!cosema_init(&submitted_, 0) || !cosema_init(&completed_, 0)) return false;
        if (!reserveMemory()) return false;
        auto entry = [](void* ctx) { return static_cast<Player*>(ctx)->decodeVideo(); };
        videoWorker_ = videoStack_ ? cothread_create_priority_manual(entry, this, videoStack_, VideoStackSize, 0, 0)
                                   : cothread_create_priority(entry, this, VideoStackSize, 0, 0);
        return videoWorker_ >= 0;
    }
    bool pump() {
        finishVideo();
        return transport.pump(!busy_, pacing_.targetFps());
    }
    void toggleAudio() {
        pacing_ = PlaybackPacing(!audioEnabled());
        if (!audioEnabled()) audio_.reset();
    }
    StreamStats sample(uint64_t elapsedMs) {
        auto percent = [elapsedMs](uint32_t ticks) {
            return unsigned((uint64_t(ticks) * 100000) / ((BUS_CLOCK / 64) * elapsedMs));
        };
        StreamStats result;
        result.fps = (pictures - lastPictures_) * 1000 / elapsedMs;
        result.targetFps = pacing_.targetFps();
        result.incomingFps = transport.stats.markers * 1000 / elapsedMs;
        result.gaps = transport.stats.gaps;
        result.recovered = transport.stats.recovered;
        result.skipped = skipped_ + transport.stats.skipped;
        result.avgQueueMs = queuedFrames_ ? totalQueueMs_ / queuedFrames_ : 0;
        result.maxQueueMs = maxQueueMs_;
        result.errors = decodeErrors_ + transport.stats.rejected;
        result.waiting = waiting_;
        result.videoPercent = percent(videoTicks_);
        result.audioDrops = audio_.drops;
        result.audioPackets = audio_.packets;
        result.audioUnderruns = audio_.underruns;
        result.audioMs = audio_.decodedSamples * 1000 / AudioRate;
        result.bridgedMs = audio_.bridgedSamples * 1000 / AudioRate;
        result.maxInputMs = maxInputMs_;
        result.srtpPercent = percent(transport.stats.srtpTicks);
        transport.stats = {};
        videoTicks_ = audio_.drops = maxInputMs_ = decodeErrors_ = waiting_ = skipped_ = maxQueueMs_ = 0;
        totalQueueMs_ = queuedFrames_ = 0;
        audio_.packets = audio_.underruns = audio_.decodedSamples = audio_.bridgedSamples = 0;
        lastPictures_ = pictures;
        return result;
    }
    ~Player() {
        if (videoWorker_ >= 0) {
            stopping_.store(true);
            cosema_signal(&submitted_);
            while (!cothread_has_joined(videoWorker_)) cothread_yield_irq(IRQ_VBLANK);
            cothread_delete(videoWorker_);
        }
        audio_.reset();
        if (screenReady_) stop_video();
        if (decoder_) vdec_backend_pvavc.close(decoder_);
        fastmem_reset();
    }
    std::string timeout() const {
        if (!transport.ready()) return "No Selkies DataChannel";
        if (!frames_.formatError.empty()) return frames_.formatError;
        if (!busy_ && std::strstr(decoderMessage, "failed")) return decoderMessage;
        return "Waiting for 192x144 timed out";
    }
    bool sendPad(const MappedPad& pad, uint64_t now) {
        if (!transport.ready()) return true;
        if (lastInput_) maxInputMs_ = std::max(maxInputMs_, unsigned(now - lastInput_));
        lastInput_ = now;
        if (!pad_) {
            if (!transport.sendText(protocol::buildGamepadConnectCommand(0, "Nintendo DSi"))) return false;
            pad_ = true;
        }
        const uint32_t changed = padRefresh_.buttons(pad.buttons, now);
        for (int i = 0; i < 16; ++i) {
            if ((changed & BIT(i)) &&
                !transport.sendText(protocol::buildGamepadButtonCommand(0, i, (pad.buttons & BIT(i)) ? 1 : 0))) {
                return false;
            }
        }
        const uint32_t axes = padRefresh_.axes4(pad.axes, now);
        if ((axes & 1u) && !transport.sendText(protocol::buildGamepadAxisCommand(0, 0, pad.axes.lx / 10.f))) return false;
        if ((axes & 2u) && !transport.sendText(protocol::buildGamepadAxisCommand(0, 1, pad.axes.ly / 10.f))) return false;
        if ((axes & 4u) && !transport.sendText(protocol::buildGamepadAxisCommand(0, 2, pad.axes.rx / 10.f))) return false;
        if ((axes & 8u) && !transport.sendText(protocol::buildGamepadAxisCommand(0, 3, pad.axes.ry / 10.f))) return false;
        const bool anyActive = pad.buttons || pad.axes.lx || pad.axes.ly || pad.axes.rx || pad.axes.ry;
        if (anyActive && now - lastPad_ >= 100) {
            lastPad_ = now;
            if (!transport.sendText(protocol::buildGamepadHeartbeatCommand(0))) return false;
        }
        if (!audio_.tick()) {
            transport.error = "Opus playback failed";
            return false;
        }
        return true;
    }
    bool releaseInputs(uint64_t now) {
        return sendPad(MappedPad{}, now);
    }
    void disconnect() {
        if (pad_ && releaseInputs(nowMs())) transport.sendText(protocol::buildGamepadDisconnectCommand(0));
    }
};
} // namespace

void RommAppDSi::streamDetail() {
    if (!canStreamDetail() || !PlatformDSi::isWifiConnected()) {
        showToast("Stream unavailable");
        return;
    }
    // Keep streaming setup and codec calls off the small ARM9 main stack.
    auto worker = cothread_create([](void* ctx) {
        static_cast<RommAppDSi*>(ctx)->runStreamSession();
        return 0;
    }, this, 96 * 1024, 0);
    if (worker < 0) {
        showToast("Cannot allocate stream thread");
        return;
    }
    while (!cothread_has_joined(worker)) cothread_yield_irq(IRQ_VBLANK);
    cothread_delete(worker);
    scanKeys();
    telemetry_ = PlatformDSi::readTelemetry();
}

void RommAppDSi::runStreamSession() {
    using namespace stream;
    Sessions sessions(http_, settings_.serverOrigin);
    const char* stage = nullptr;
    auto progress = [&](const char* message, float amount) {
        scanKeys();
        if ((keysDown() & KEY_B) || (keysHeld() & KEY_LID)) return false;
        if (message != stage) {
            stage = message;
            drawProgressOverlayFrame(detail_.title, message, amount, "B: Cancel");
        }
        return true;
    };
    if (!progress("Claiming stream", 0.1f)) return;
    auto claim = sessions.claim(detail_.id);
    if (!claim.success) {
        showToast(claim.errorMessage, 240);
        return;
    }
    bool saveOnExit = false;
    auto run = [&]() -> std::string {
        std::string room;
        uint64_t deadline = nowMs() + 60000;
        while (nowMs() < deadline) {
            if (!progress("Starting game", 0.3f)) return "Stream cancelled";
            auto status = sessions.status(claim.value);
            if (!status.success) return status.errorMessage;
            if (status.value.status == "ended" || status.value.status == "error")
                return "Server ended stream";
            if (!status.value.host.empty()) {
                room = resolveRelativeUrl(settings_.serverOrigin, status.value.host);
                break;
            }
            for (int i = 0; i < 30; ++i) {
                swiWaitForVBlank();
                if (!progress("Starting game", 0.3f)) return "Stream cancelled";
            }
        }
        if (room.empty()) return "Container startup timed out";
        if (!progress("Loading stream context", 0.45f)) return "Stream cancelled";
        auto context = sessions.context(room);
        if (!context.success) return context.errorMessage;
        setCpuClock(true);
        if (!(REG_SCFG_CLK & SCFG_CLK_ARM9_TWL)) return "Enable DSi CPU speed";
        if (!fastmem_init()) return "DSi NWRAM unavailable";
        Heartbeat heartbeat(sessions, claim.value);
        auto player = std::make_unique<Player>(settings_.streamAudioEnabled);
        auto& transport = player->transport;
        bool heartbeatOk = true;
        auto connecting = [&](const char* message, float amount) {
            if (heartbeatOk) heartbeatOk = heartbeat.update(nowMs());
            return heartbeatOk && progress(message, amount);
        };
        if (!transport.connect(room, context.value, settings_, http_.sessionCookie(), connecting))
            return heartbeatOk ? transport.error : "Stream heartbeat failed";
        if (!player->startVideo()) return "Cannot start video worker";
        if (cothread_set_priority(0, 1) != 0) return "Cannot prioritize stream input";

        struct BacklightGuard {
            ~BacklightGuard() { powerOn(PM_BACKLIGHT_BOTTOM); }
        } backlightGuard;

        StreamControlsMenu controlsMenu;
        controlsMenu.load(storage_.baseDir());
        PadMapper padMapper;

        HudMode hud = static_cast<HudMode>(std::clamp(settings_.streamHudMode, 0, 2));
        TouchDeckState deckState;
        deckState.deck = static_cast<TouchDeck>(std::clamp(settings_.streamTouchDeck, 0, 2));
        TouchShoulders shoulders = resolveTouchShoulders(controlsMenu.layout());

        bool menuOpen = false;
        int menuSel = 0;
        bool dimmed = false;
        bool prevPlayed = false;

        StreamStats stats;
        drawStreamControls(stats, player->audioEnabled(), false, hud, deckState, shoulders);

        uint64_t start = nowMs(), lastRate = start;
        scanKeys();
        uint32_t initialHeld = keysHeld();
        padMapper.pause(dsiPadInput(initialHeld));
        bool waitTouchRelease = (initialHeld & KEY_TOUCH) != 0;

        uint32_t prevPressed = 0, prevLocked = 0;
        bool prevStickTouched = false;
        int prevStickX = 0, prevStickY = 0;

        auto redrawDeck = [&](bool playedNow) {
            drawStreamControls(stats, player->audioEnabled(), playedNow, hud, deckState, shoulders);
            prevPressed = deckState.pressedButtons;
            prevLocked = deckState.lockedButtons;
            prevStickTouched = deckState.stickTouched;
            prevStickX = deckState.stickX;
            prevStickY = deckState.stickY;
        };

        auto wakeBottom = [&](bool playedNow, bool redraw) {
            if (!dimmed) return;
            dimmed = false;
            powerOn(PM_BACKLIGHT_BOTTOM);
            if (redraw) redrawDeck(playedNow);
        };

        auto dimBottom = [&]() {
            if (dimmed) return;
            deckState.clearTransient();
            dimmed = true;
            drawStreamDimmed();
            powerOff(PM_BACKLIGHT_BOTTOM);
        };

        auto openMenu = [&](uint64_t now, uint32_t heldNow) -> bool {
            wakeBottom(player->pictures != 0, false);
            deckState.clearAll();
            menuOpen = true;
            menuSel = 0;
            waitTouchRelease = (heldNow & KEY_TOUCH) != 0;
            if (!player->releaseInputs(now)) return false;
            drawStreamMenu(menuSel, player->audioEnabled(), hud, deckState.deck, controlsMenu.loadFailed());
            return true;
        };

        auto resumeFromMenu = [&](uint32_t heldNow, bool playedNow) {
            menuOpen = false;
            controlsMenu.close();
            padMapper.pause(dsiPadInput(heldNow));
            waitTouchRelease = (heldNow & KEY_TOUCH) != 0;
            redrawDeck(playedNow);
        };

        while (player->pump()) {
            uint64_t now = nowMs();
            const bool played = player->pictures != 0;
            scanKeys();
            uint32_t held = keysHeld();
            uint32_t down = keysDown();

            if (held & KEY_LID) {
                player->disconnect();
                return played ? "" : "Stream cancelled";
            }

            if (played && !prevPlayed) {
                prevPlayed = true;
                if (!dimmed && !menuOpen && !controlsMenu.active()) {
                    drawStreamControls(stats, player->audioEnabled(), true, hud, deckState, shoulders, true);
                }
            }

            bool touchHeld = (held & KEY_TOUCH) != 0;
            bool touchTap = (down & KEY_TOUCH) != 0;
            touchPosition touch{};
            if (touchHeld) touchRead(&touch);

            if (waitTouchRelease) {
                if (!touchHeld) {
                    waitTouchRelease = false;
                } else {
                    touchHeld = false;
                    touchTap = false;
                }
            }

            constexpr uint32_t shouldersMask = KEY_L | KEY_R;
            const bool menuChord = ((held & shouldersMask) == shouldersMask) && ((down & KEY_START) != 0);

            if (controlsMenu.active()) {
                if (controlsMenu.update(down, held, touch.px, touch.py, touchTap, now)) {
                    if (controlsMenu.active()) {
                        const auto pal = paletteForTheme(settings_.theme);
                        controlsMenu.draw(bottomFb_, pal, now);
                        bottomFb_.presentToVram(bgGetGfxPtr(bottomBg_));
                    } else {
                        shoulders = resolveTouchShoulders(controlsMenu.layout());
                        waitTouchRelease = (held & KEY_TOUCH) != 0;
                        drawStreamMenu(menuSel, player->audioEnabled(), hud, deckState.deck, controlsMenu.loadFailed());
                    }
                }
                if (!player->releaseInputs(now)) return transport.error;
            } else if (menuOpen) {
                bool menuDirty = false;
                if ((down & KEY_B) || menuChord) {
                    resumeFromMenu(held, played);
                } else {
                    constexpr int kMenuItems = 8;
                    if (down & KEY_UP) {
                        menuSel = (menuSel + kMenuItems - 1) % kMenuItems;
                        menuDirty = true;
                    } else if (down & KEY_DOWN) {
                        menuSel = (menuSel + 1) % kMenuItems;
                        menuDirty = true;
                    }

                    int step = 0;
                    if (down & KEY_LEFT) step = -1;
                    else if (down & KEY_RIGHT) step = 1;

                    bool activate = (down & KEY_A) != 0;
                    if (touchTap) {
                        if (RectI{184, 6, 64, 20}.contains(touch.px, touch.py)) {
                            resumeFromMenu(held, played);
                            activate = false;
                        } else if (touch.px >= 14 && touch.px < 242 && touch.py >= 29 && touch.py < 29 + 6 * 20) {
                            int row = (touch.py - 29) / 20;
                            if (row >= 0 && row < 6) {
                                menuSel = row;
                                activate = true;
                                menuDirty = true;
                            }
                        } else if (RectI{14, 154, 110, 24}.contains(touch.px, touch.py)) {
                            menuSel = 6;
                            activate = true;
                        } else if (RectI{132, 154, 110, 24}.contains(touch.px, touch.py)) {
                            menuSel = 7;
                            activate = true;
                        }
                    }

                    if (menuOpen) {
                        if (menuSel == 6 && step > 0) { menuSel = 7; menuDirty = true; step = 0; }
                        else if (menuSel == 7 && step < 0) { menuSel = 6; menuDirty = true; step = 0; }

                        if (menuSel == 0 && activate) {
                            resumeFromMenu(held, played);
                        } else if (menuSel == 1 && (activate || step != 0)) {
                            player->toggleAudio();
                            settings_.streamAudioEnabled = player->audioEnabled();
                            storage_.saveSettings(settings_);
                            menuDirty = true;
                        } else if (menuSel == 2 && (activate || step != 0)) {
                            int dir = step ? step : 1;
                            hud = static_cast<HudMode>((static_cast<int>(hud) + dir + 3) % 3);
                            settings_.streamHudMode = static_cast<int>(hud);
                            storage_.saveSettings(settings_);
                            menuDirty = true;
                        } else if (menuSel == 3 && (activate || step != 0)) {
                            int dir = step ? step : 1;
                            deckState.deck = static_cast<TouchDeck>((static_cast<int>(deckState.deck) + dir + 3) % 3);
                            settings_.streamTouchDeck = static_cast<int>(deckState.deck);
                            storage_.saveSettings(settings_);
                            menuDirty = true;
                        } else if (menuSel == 4 && activate) {
                            controlsMenu.open();
                            waitTouchRelease = (held & KEY_TOUCH) != 0;
                            const auto pal = paletteForTheme(settings_.theme);
                            controlsMenu.draw(bottomFb_, pal, now);
                            bottomFb_.presentToVram(bgGetGfxPtr(bottomBg_));
                            menuDirty = false;
                        } else if (menuSel == 5 && activate) {
                            menuOpen = false;
                            padMapper.pause(dsiPadInput(held));
                            waitTouchRelease = (held & KEY_TOUCH) != 0;
                            dimBottom();
                            menuDirty = false;
                        } else if ((menuSel == 6 || menuSel == 7) && activate) {
                            saveOnExit = played && (menuSel == 6);
                            player->disconnect();
                            return played ? "" : "Stream cancelled";
                        }

                        if (menuOpen && !controlsMenu.active() && menuDirty) {
                            drawStreamMenu(menuSel, player->audioEnabled(), hud, deckState.deck, controlsMenu.loadFailed());
                        }
                    }
                }
                if (!player->releaseInputs(now)) return transport.error;
            } else {
                // Active gameplay
                if (!played && (down & KEY_B)) {
                    player->disconnect();
                    return "Stream cancelled";
                }
                if (menuChord) {
                    if (!openMenu(now, held)) return transport.error;
                } else {
                    if (dimmed) {
                        if (touchTap) {
                            wakeBottom(played, true);
                            waitTouchRelease = true;
                        }
                    } else {
                        TouchAction act = deckState.update(touchHeld, touchTap, touch.px, touch.py, hud, shoulders);
                        if (act == TouchAction::OpenMenu) {
                            if (!openMenu(now, held)) return transport.error;
                        } else if (act == TouchAction::CycleDeck) {
                            deckState.clearLocks();
                            deckState.deck = static_cast<TouchDeck>((static_cast<int>(deckState.deck) + 1) % 3);
                            settings_.streamTouchDeck = static_cast<int>(deckState.deck);
                            storage_.saveSettings(settings_);
                            waitTouchRelease = true;
                            redrawDeck(played);
                        } else if (act == TouchAction::ToggleAudio) {
                            player->toggleAudio();
                            settings_.streamAudioEnabled = player->audioEnabled();
                            storage_.saveSettings(settings_);
                            waitTouchRelease = true;
                            redrawDeck(played);
                        } else if (act == TouchAction::DimScreen) {
                            waitTouchRelease = true;
                            dimBottom();
                        } else if (act == TouchAction::FlipStandardStick ||
                                   act == TouchAction::UnlockAll ||
                                   act == TouchAction::ToggleLockLeftShoulder ||
                                   act == TouchAction::ToggleLockRightShoulder ||
                                   act == TouchAction::ToggleLockL3 ||
                                   act == TouchAction::ToggleLockR3) {
                            waitTouchRelease = true;
                            redrawDeck(played);
                        } else if (deckState.pressedButtons != prevPressed ||
                                   deckState.lockedButtons != prevLocked ||
                                   deckState.stickTouched != prevStickTouched) {
                            redrawDeck(played);
                        } else if (deckState.stickTouched &&
                                   (deckState.stickX != prevStickX || deckState.stickY != prevStickY)) {
                            drawStreamStick(computeDeckGeometry(deckState.deck, hud).stickPad,
                                            deckState, prevStickX, prevStickY);
                            prevStickX = deckState.stickX;
                            prevStickY = deckState.stickY;
                        }
                    }

                    if (!menuOpen) {
                        MappedPad pad = padMapper.sample(controlsMenu.layout(), dsiPadInput(held), now);
                        if (!dimmed) deckState.applyTo(pad);
                        else pad.buttons |= deckState.lockedButtons;
                        if (!player->sendPad(pad, now)) return transport.error;
                    }
                }
            }

            if (now - (played ? player->lastFrame : start) > 15000) return player->timeout();
            if (!played || now - player->lastFrame > 1000) {
                if (transport.ready()) transport.requestKeyframe();
            }
            if (!heartbeat.update(now)) return "Stream heartbeat failed";
            if (played && now - lastRate >= 2000) {
                stats = player->sample(now - lastRate);
                if (hud != HudMode::Off && !dimmed && !menuOpen && !controlsMenu.active()) {
                    drawStreamControls(stats, player->audioEnabled(), true, hud, deckState, shoulders, true);
                }
                lastRate = now;
            }
        }
        return transport.error;
    };
    std::string result = run();
    drawProgressOverlayFrame(detail_.title, saveOnExit ? "Saving & closing stream" : "Closing stream", 0.95f, "");
    auto closed = sessions.release(claim.value, saveOnExit);
    if (!closed.ok()) showToast("Stream close failed: HTTP " + std::to_string(closed.statusCode), 300);
    else showToast(result.empty() ? "Stream closed" : result, 240);
}
} // namespace rommdsi

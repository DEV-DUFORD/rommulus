#pragma once

#include "romm_api.hpp"
#include "rommdsi/stream_controls.hpp"
#include "romm3ds/streaming_protocol.hpp"
#include "romm3ds/webrtc_protocol.hpp"
#include <array>

namespace rommdsi::stream {

namespace protocol = romm3ds::streaming;
namespace rtc = romm3ds::webrtc;
using romm3ds::StreamingConfig;
using romm3ds::StreamingSessionClaim;
using romm3ds::StreamingSessionStatus;
using romm3ds::WebstationSessionContext;

constexpr int Width = 192, Height = 144, Fps = 30, AudioStartFps = 24, Kbps = 300;
constexpr int AudioRate = 16000, AudioBitrate = 32000;
constexpr unsigned OpusClock = 48000, MaxGapSamples = AudioRate * 40 / 1000;
unsigned bridgeAudioGap(uint32_t expected, uint32_t timestamp, const int16_t* ring,
                        size_t capacity, uint64_t written, const int16_t* next,
                        unsigned samples, int16_t* output);
std::string streamSettings(unsigned targetFps);
void configureAudio(rtc::ParsedSdpOffer& offer);
bool offersVideoNack(const std::string& sdp, int payloadType);

struct StreamStats {
    unsigned fps = 0, incomingFps = 0, gaps = 0, errors = 0, waiting = 0, recovered = 0;
    unsigned targetFps = Fps;
    unsigned videoPercent = 0, audioDrops = 0, srtpPercent = 0, maxInputMs = 0, skipped = 0;
    unsigned audioPackets = 0, audioUnderruns = 0, audioMs = 0, bridgedMs = 0;
    unsigned avgQueueMs = 0, maxQueueMs = 0;
};

class PlaybackPacing {
public:
    explicit PlaybackPacing(bool audioEnabled = true)
        : audioEnabled_(audioEnabled), targetFps_(audioEnabled ? AudioStartFps : Fps) {}
    void observeQueue(uint64_t now, unsigned queuedMs);
    bool shouldDisplay(uint64_t now, unsigned queuedMs, bool newerFrame);
    bool shouldBridge(uint64_t now, unsigned samples);
    bool audioEnabled() const { return audioEnabled_; }
    unsigned targetFps() const { return targetFps_; }
private:
    void updateRate(uint64_t now, unsigned queuedMs);
    bool audioEnabled_;
    unsigned targetFps_, queueSum_ = 0, frames_ = 0, lightWindows_ = 0;
    bool skipped_ = false;
    uint64_t catchUpUntil_ = 0, overloadUntil_ = 0;
    unsigned audioRun_ = 0;
};

struct LeftStick {
    int x = 0, y = 0;
    static LeftStick fromDpad(bool left, bool right, bool up, bool down);
};

class PadRefresh {
public:
    uint32_t buttons(uint32_t held, uint64_t now);
    uint32_t axes(LeftStick stick, uint64_t now);
    uint32_t axes4(StickAxes stick, uint64_t now);
private:
    uint32_t previous_ = 0, releases_ = 0;
    uint64_t refreshAt_ = 0;
    LeftStick previousStick_;
    uint64_t axesAt_ = 0;
    bool repeatCenter_ = false;
    StickAxes previousAxes4_;
    uint64_t axes4At_ = 0;
    bool repeatCenterLeft_ = false;
    bool repeatCenterRight_ = false;
};

// Hold authenticated RTP until its predecessor arrives or the gap expires.
class VideoQueue {
public:
    struct Packet {
        rtc::RtpHeaderInfo header;
        std::vector<uint8_t> payload;
        uint64_t arrived = 0;
        bool occupied = false;
    };
    void push(const rtc::RtpHeaderInfo& header, const uint8_t* payload, uint64_t now);
    const Packet* pop(uint64_t now);
    std::vector<uint8_t> requestMissing(uint32_t sender, uint64_t now);
    bool ready() const { return slots_[next_ % Capacity].occupied; }
    const Packet* firstFrameEnd() const;
    bool hasCompleteFrame() const { return firstFrameEnd() != nullptr; }
    unsigned skipToKeyframe();
    unsigned gaps = 0, recovered = 0;
private:
    static constexpr size_t Capacity = 32;
    std::array<Packet, Capacity> slots_{};
    uint32_t ssrc_ = 0;
    uint16_t next_ = 0;
    bool started_ = false;
    size_t count_ = 0;
    bool requested_ = false;
    uint64_t requestedAt_ = 0;
};

class Sessions {
public:
    Sessions(IHttpClient& http, const std::string& origin) : http_(http), origin_(origin) {}
    ApiResult<StreamingConfig> config();
    ApiResult<StreamingSessionClaim> claim(int64_t romId);
    ApiResult<StreamingSessionStatus> status(const StreamingSessionClaim& claim);
    ApiResult<WebstationSessionContext> context(const std::string& room);
    HttpResponse heartbeat(const StreamingSessionClaim& claim);
    HttpResponse release(const StreamingSessionClaim& claim, bool save);
private:
    IHttpClient& http_;
    std::string origin_;
};

// Only feed complete, correctly sized Baseline pictures to the ARM9 decoder.
class VideoFrames {
public:
    enum class Result { Pending, NeedKeyframe, Ready };
    Result push(const rtc::RtpHeaderInfo& packet, const uint8_t* payload);
    void lost();
    std::vector<uint8_t> frame;
    std::string formatError;
private:
    rtc::H264RtpDepacketizer depacketizer_;
    std::vector<uint8_t> sps_, pps_, slices_;
    bool waiting_ = true, idr_ = false, started_ = false;
    uint16_t next_ = 0;
    uint32_t timestamp_ = 0, ssrc_ = 0;
};

enum class IceCheck { Invalid, Valid, Nominated };
IceCheck verifyIceCheck(const uint8_t* data, size_t length, const std::string& password);

} // namespace rommdsi::stream

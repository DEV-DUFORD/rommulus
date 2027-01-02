#pragma once

#include "rommdsi/stream.hpp"
#include <functional>
#include <memory>

namespace rommdsi::stream {

uint64_t nowMs();
using Progress = std::function<bool(const char*, float)>;

class Transport {
public:
    Transport();
    ~Transport();
    bool connect(const std::string& room, const WebstationSessionContext& ctx,
                 const AppSettings& settings, const std::string& cookie, const Progress& progress);
    bool sendText(const std::string& command);
    void requestKeyframe();
    bool pump(bool videoIdle, unsigned targetFps);
    bool ready() const;
    unsigned queuedVideoMs(uint64_t now) const;
    struct Stats {
        unsigned markers = 0, gaps = 0, rejected = 0, recovered = 0, skipped = 0;
        uint32_t srtpTicks = 0;
    } stats;
    std::function<void(const VideoQueue::Packet&, bool)> video;
    std::function<void(const rtc::RtpHeaderInfo&, const uint8_t*)> audio;
    std::string error;
private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

} // namespace rommdsi::stream

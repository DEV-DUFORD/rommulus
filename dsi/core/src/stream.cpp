#include "rommdsi/stream.hpp"
#include "rommdsi/romm_url.hpp"
#include <algorithm>
#include <nlohmann/json.hpp>

namespace rommdsi::stream {
namespace {

template<class T>
ApiResult<T> parse(const HttpResponse& response, bool (*parser)(const std::string&, T&)) {
    if (!response.ok()) {
        return ApiResult<T>::fail(response.errorMessage.empty()
            ? "Stream HTTP " + std::to_string(response.statusCode) : response.errorMessage,
            response.statusCode, response.statusCode == 401, response.tlsError);
    }
    T value;
    if (!parser(response.body, value)) return ApiResult<T>::fail("Invalid stream response");
    return ApiResult<T>::ok(std::move(value), response.statusCode);
}

std::string sessionUrl(const std::string& origin, const StreamingSessionClaim& claim,
                       const std::string& action, bool save = false) {
    std::vector<std::pair<std::string, std::string>> params;
    if (action.empty()) params.emplace_back("save", save ? "true" : "false");
    if (!claim.container.empty() && action != "/status") params.emplace_back("container", claim.container);
    if (!claim.claimedAt.empty()) params.emplace_back("claimed_at", claim.claimedAt);
    return buildApiUrl(origin, "streaming/sessions/" + urlEncodeSegment(claim.platform) + action, params);
}

HttpRequest request(std::string url, const char* method = "GET") {
    HttpRequest req;
    req.method = method;
    req.url = std::move(url);
    req.maxResponseBytes = 128 * 1024;
    req.timeoutSeconds = 10;
    return req;
}

} // namespace

std::string streamSettings(unsigned targetFps) {
    auto command = protocol::buildSettingsCommand(Width, Height, targetFps, Kbps, true);
    auto settings = nlohmann::json::parse(command.substr(sizeof("SETTINGS,") - 1));
    // Selkies can route x264enc to a GPU that emits Main or High instead of Baseline.
    settings["use_cpu"] = true;
    // PVAVC fails on the multi-slice IDRs produced by x264's sliced threading.
    settings["cpu_encode_threading"] = false;
    settings["audio_bitrate"] = AudioBitrate;
    return "SETTINGS," + settings.dump();
}

void configureAudio(rtc::ParsedSdpOffer& offer) {
    for (auto& media : offer.media) {
        if (media.type != "audio" || media.preferredPt < 0) continue;
        // Opus always uses a 48 kHz RTP clock. Advertise the actual receiver
        // limits rather than echoing the sender's stereo/full-band preferences.
        media.fmtpLine = "stereo=0;maxplaybackrate=" + std::to_string(AudioRate) +
                         ";maxaveragebitrate=" + std::to_string(AudioBitrate);
    }
}

bool offersVideoNack(const std::string& sdp, int payloadType) {
    const std::string match = "a=rtcp-fb:" + std::to_string(payloadType) + " nack";
    bool video = false;
    for (size_t pos = 0; pos < sdp.size();) {
        size_t end = sdp.find_first_of("\r\n", pos);
        auto line = sdp.substr(pos, end - pos);
        if (line.rfind("m=", 0) == 0) video = line.rfind("m=video ", 0) == 0;
        if (video && (line == match || line == "a=rtcp-fb:* nack")) return true;
        if (end == std::string::npos) break;
        pos = end + 1;
    }
    return false;
}

void PlaybackPacing::observeQueue(uint64_t now, unsigned queuedMs) {
    constexpr unsigned frameMs = 1000 / Fps;
    if (queuedMs >= frameMs / 2) catchUpUntil_ = now + 300;
    if (queuedMs >= frameMs) overloadUntil_ = now + 150;
}

void PlaybackPacing::updateRate(uint64_t now, unsigned queuedMs) {
    // Sample once per picture, not per audio packet. Cap each contribution
    // so a single stalled keyframe cannot lower the server rate.
    constexpr unsigned window = 8;
    queueSum_ += std::min(queuedMs, 1000u / Fps);
    if (++frames_ < window) return;
    if (queueSum_ >= window * 12) {
        targetFps_ = AudioStartFps;
        lightWindows_ = 0;
    } else if (targetFps_ < Fps && queueSum_ <= window * 6 && now >= catchUpUntil_) {
        // Require several seconds of headroom before probing a higher rate.
        if (++lightWindows_ == 12) {
            targetFps_ += 3;
            lightWindows_ = 0;
        }
    } else {
        lightWindows_ = 0;
    }
    frames_ = queueSum_ = 0;
}

bool PlaybackPacing::shouldDisplay(uint64_t now, unsigned queuedMs, bool newerFrame) {
    observeQueue(now, queuedMs);
    if (newerFrame) catchUpUntil_ = now + 300;
    if (audioEnabled_) updateRate(now, queuedMs);
    // One frame of jitter shouldn't halve the display rate. Even during a
    // sustained backlog, never hide two consecutive decoded pictures.
    skipped_ = newerFrame && queuedMs >= 1000 / Fps && !skipped_;
    return !skipped_;
}

bool PlaybackPacing::shouldBridge(uint64_t now, unsigned samples) {
    if (!samples || samples > AudioRate / 100) {
        audioRun_ = 0;
        return false;
    }
    // Count the preceding real packets even at full quality so we can give
    // the waiting frame CPU time on the very next eligible audio packet.
    if (now >= catchUpUntil_) {
        audioRun_ = std::min(2u, audioRun_ + 1);
        return false;
    }
    // Only replace isolated short packets. Keep a real packet on both sides
    // so bridgeAudioGap can use the adjacent PCM to reconstruct the interval.
    const unsigned interval = now < overloadUntil_ ? 2 : 3;
    if (++audioRun_ < interval) return false;
    audioRun_ = 0;
    return true;
}

unsigned bridgeAudioGap(uint32_t expected, uint32_t timestamp, const int16_t* ring,
                        size_t capacity, uint64_t written, const int16_t* next,
                        unsigned samples, int16_t* output) {
    // The Opus RTP clock stays at 48 kHz regardless of the PCM playback rate.
    constexpr unsigned ticksPerSample = OpusClock / AudioRate;
    const uint32_t ticks = timestamp - expected;
    const unsigned missing = ticks / ticksPerSample;
    if (!missing || ticks % ticksPerSample || missing > MaxGapSamples ||
        missing > written || missing > capacity || !samples) return 0;

    // Mirror neighboring PCM and crossfade into the next packet. This covers
    // short holes without scheduling another Opus decode while already behind.
    const unsigned overlap = std::min(missing, samples);
    const unsigned fadeStart = missing - overlap;
    size_t pos = written % capacity;
    const int step = 32768 / overlap;
    for (unsigned i = 0; i < missing; ++i) {
        if (!pos) pos = capacity;
        int value = ring[--pos];
        if (i >= fadeStart) {
            int weight = step * (i - fadeStart + 1);
            value += ((int(next[missing - 1 - i]) - value) * weight) >> 15;
        }
        output[i] = static_cast<int16_t>(value);
    }
    return missing;
}

LeftStick LeftStick::fromDpad(bool left, bool right, bool up, bool down) {
    return {10 * (int(right) - int(left)), 10 * (int(down) - int(up))};
}

uint32_t PadRefresh::axes(LeftStick stick, uint64_t now) {
    uint32_t changed = (stick.x != previousStick_.x ? 1u : 0u) |
                       (stick.y != previousStick_.y ? 2u : 0u);
    if (changed) {
        repeatCenter_ = !stick.x && !stick.y;
        axesAt_ = now + 150;
    } else if (now >= axesAt_ && (stick.x || stick.y || repeatCenter_)) {
        changed = 3;
        repeatCenter_ = false;
        axesAt_ = now + 150;
    }
    previousStick_ = stick;
    return changed;
}

uint32_t PadRefresh::axes4(StickAxes stick, uint64_t now) {
    uint32_t changed = (stick.lx != previousAxes4_.lx ? 1u : 0u) |
                       (stick.ly != previousAxes4_.ly ? 2u : 0u) |
                       (stick.rx != previousAxes4_.rx ? 4u : 0u) |
                       (stick.ry != previousAxes4_.ry ? 8u : 0u);
    if (changed & 3u) repeatCenterLeft_ = !stick.lx && !stick.ly;
    if (changed & 12u) repeatCenterRight_ = !stick.rx && !stick.ry;
    if (changed) {
        axes4At_ = now + 150;
    } else if (now >= axes4At_) {
        if (stick.lx || stick.ly || repeatCenterLeft_) {
            changed |= 3u;
            repeatCenterLeft_ = false;
        }
        if (stick.rx || stick.ry || repeatCenterRight_) {
            changed |= 12u;
            repeatCenterRight_ = false;
        }
        if (changed) axes4At_ = now + 150;
    }
    previousAxes4_ = stick;
    return changed;
}

uint32_t PadRefresh::buttons(uint32_t held, uint64_t now) {
    uint32_t send = held ^ previous_;
    releases_ |= previous_ & ~held;
    releases_ &= ~held;
    // The DataChannel is unordered. Reassert held buttons and repeat each
    // release once, so a lost or delayed edge doesn't leave a stuck button.
    if (now >= refreshAt_) {
        send |= held | releases_;
        releases_ &= previous_;
        refreshAt_ = now + 150;
    }
    previous_ = held;
    return send;
}

void VideoQueue::push(const rtc::RtpHeaderInfo& h, const uint8_t* payload, uint64_t now) {
    bool newSource = !started_ || h.ssrc != ssrc_;
    int delta = static_cast<int16_t>(h.seq - next_);
    if (!newSource && delta < 0) return;
    if (newSource || delta >= static_cast<int>(Capacity)) {
        // Bound latency and memory after a large jump, even across sequence wrap.
        if (!newSource) ++gaps;
        started_ = true;
        ssrc_ = h.ssrc;
        next_ = h.seq;
        requested_ = false;
        for (auto& slot : slots_) slot.occupied = false;
        count_ = 0;
    }
    auto& slot = slots_[h.seq % Capacity];
    if (slot.occupied) return;
    slot.header = h;
    slot.occupied = true;
    slot.payload.assign(payload, payload + h.payloadLen);
    slot.arrived = now;
    ++count_;
}

std::vector<uint8_t> VideoQueue::requestMissing(uint32_t sender, uint64_t now) {
    if (!count_ || ready() || requested_ || count_ >= Capacity - 1) return {};
    // RFC 4585 Generic NACK: PID is the first hole, then one bit for each
    // missing sequence up to 16 packets later. Never request unseen future data.
    unsigned last = Capacity - 1;
    while (last && !slots_[(next_ + last) % Capacity].occupied) --last;
    uint16_t mask = 0;
    for (unsigned i = 1; i < last && i <= 16; ++i)
        if (!slots_[(next_ + i) % Capacity].occupied) mask |= 1u << (i - 1);
    requested_ = true;
    requestedAt_ = now;
    return {0x81, 205, 0, 3,
            uint8_t(sender >> 24), uint8_t(sender >> 16), uint8_t(sender >> 8), uint8_t(sender),
            uint8_t(ssrc_ >> 24), uint8_t(ssrc_ >> 16), uint8_t(ssrc_ >> 8), uint8_t(ssrc_),
            uint8_t(next_ >> 8), uint8_t(next_), uint8_t(mask >> 8), uint8_t(mask)};
}

const VideoQueue::Packet* VideoQueue::firstFrameEnd() const {
    for (size_t i = 0; i < count_; ++i) {
        const auto& slot = slots_[(next_ + i) % Capacity];
        if (!slot.occupied) return nullptr;
        if (slot.header.marker && slot.header.payloadLen) return &slot;
    }
    return nullptr;
}

unsigned VideoQueue::skipToKeyframe() {
    // Never discard a reference chain on the promise of a PLI response.
    // A fresh assembler requires a complete, compatible SPS/PPS and IDR.
    size_t start = 0, skip = 0;
    unsigned pictures = 0, dropped = 0;
    for (size_t i = 0; i < count_; ++i) {
        const auto& slot = slots_[(next_ + i) % Capacity];
        if (!slot.occupied) break;
        if (!slot.header.marker || slot.payload.empty()) continue;
        const unsigned type = slot.payload[0] & 31;
        if (start && (type == 5 || type == 24 ||
                      (type == 28 && slot.payload.size() >= 2 && (slot.payload[1] & 31) == 5))) {
            VideoFrames probe;
            for (size_t j = start; j <= i; ++j) {
                const auto& packet = slots_[(next_ + j) % Capacity];
                if (probe.push(packet.header, packet.payload.data()) == VideoFrames::Result::Ready) {
                    skip = start;
                    dropped = pictures;
                }
            }
        }
        start = i + 1;
        ++pictures;
    }
    for (size_t i = 0; i < skip; ++i) {
        slots_[next_ % Capacity].occupied = false;
        ++next_;
        --count_;
    }
    if (skip) requested_ = false;
    return dropped;
}

const VideoQueue::Packet* VideoQueue::pop(uint64_t now) {
    if (!count_) return nullptr;
    auto* slot = &slots_[next_ % Capacity];
    if (!slot->occupied) {
        uint64_t oldest = now;
        for (size_t i = 1; i < Capacity; ++i) {
            auto& candidate = slots_[(next_ + i) % Capacity];
            if (!candidate.occupied) continue;
            if (!slot->occupied) slot = &candidate;
            oldest = std::min(oldest, candidate.arrived);
        }
        // Keep the repair window below one display refresh, even when NACK is negotiated.
        if (count_ < Capacity - 1 && (requested_ ? now - requestedAt_ < 12 : now - oldest < 8))
            return nullptr;
        ++gaps;
    } else if (requested_) {
        ++recovered;
    }
    requested_ = false;
    next_ = slot->header.seq + 1;
    slot->occupied = false;
    --count_;
    return slot;
}

ApiResult<StreamingConfig> Sessions::config() {
    auto response = http_.execute(request(buildApiUrl(origin_, "streaming/config")));
    if (response.statusCode == 404) return ApiResult<StreamingConfig>::ok({}, 404);
    return parse(response, protocol::parseStreamingConfig);
}

ApiResult<StreamingSessionClaim> Sessions::claim(int64_t romId) {
    auto req = request(buildApiUrl(origin_, "streaming/sessions"), "POST");
    req.timeoutSeconds = 45;
    req.headers["Content-Type"] = "application/json";
    req.body = nlohmann::json{{"rom_id", romId}, {"multiplayer", false}}.dump();
    auto result = http_.execute(req);
    if (result.statusCode == 409) return ApiResult<StreamingSessionClaim>::fail("Stream container busy", 409);
    return parse(result, protocol::parseSessionClaim);
}

ApiResult<StreamingSessionStatus> Sessions::status(const StreamingSessionClaim& claim) {
    return parse(http_.execute(request(sessionUrl(origin_, claim, "/status"))), protocol::parseSessionStatus);
}

ApiResult<WebstationSessionContext> Sessions::context(const std::string& room) {
    auto server = normalizeServerAddress(origin_);
    auto target = normalizeServerAddress(room);
    if (!server.valid || !target.valid || server.host != target.host || server.port != target.port ||
        server.scheme != target.scheme || room.find_first_of("\r\n\\") != std::string::npos)
        return ApiResult<WebstationSessionContext>::fail("Expected a same-origin RomM room");
    auto req = request(protocol::buildSessionContextUrl(room));
    req.followRedirects = false;
    return parse(http_.execute(req), protocol::parseWebstationContext);
}

HttpResponse Sessions::heartbeat(const StreamingSessionClaim& claim) {
    return http_.execute(request(sessionUrl(origin_, claim, "/heartbeat"), "POST"));
}

HttpResponse Sessions::release(const StreamingSessionClaim& claim, bool save) {
    auto req = request(sessionUrl(origin_, claim, "", save), "DELETE");
    req.timeoutSeconds = save ? 45 : 10;
    return http_.execute(req);
}

void VideoFrames::lost() {
    waiting_ = true;
    idr_ = false;
    slices_.clear();
    depacketizer_.reset();
}

VideoFrames::Result VideoFrames::push(const rtc::RtpHeaderInfo& packet, const uint8_t* payload) {
    if (started_ && ssrc_ != packet.ssrc) {
        lost();
        sps_.clear();
        pps_.clear();
        started_ = false;
    }
    if (started_ && static_cast<int16_t>(packet.seq - next_) < 0) return Result::Pending;
    if (started_ && (next_ != packet.seq || (packet.timestamp != timestamp_ && !slices_.empty())))
        lost();
    started_ = true;
    ssrc_ = packet.ssrc;
    timestamp_ = packet.timestamp;
    next_ = packet.seq + 1;
    std::vector<std::vector<uint8_t>> nalus;
    depacketizer_.pushRtpPayload(payload, packet.payloadLen, packet.seq, nalus);
    for (const auto& nal : nalus) {
        if (nal.size() < 4) continue;
        unsigned type = nal[3] & 31;
        if (type == 7) {
            int w = 0, h = 0;
            if (nal != sps_) {
                lost();
                sps_.clear();
                pps_.clear();
            }
            if (nal.size() > 1024 || !rtc::parseH264SpsDimensions(nal.data(), nal.size(), w, h)) {
                formatError = "Invalid H.264 SPS";
                return Result::NeedKeyframe;
            }
            if (w != Width || h != Height) {
                formatError = "Need 192x144; got " + std::to_string(w) + "x" + std::to_string(h);
                return Result::NeedKeyframe;
            }
            if (nal[4] != 66) {
                formatError = "H.264 profile " + std::to_string(nal[4]) + "; need Baseline";
                return Result::NeedKeyframe;
            }
            formatError.clear();
            sps_ = nal;
        } else if (type == 8 && !sps_.empty() && nal.size() <= 1024) {
            pps_ = nal;
        } else if (type == 1 || type == 5) {
            if (slices_.size() + nal.size() + 1 > 96 * 1024) {
                lost();
                return Result::NeedKeyframe;
            }
            idr_ |= type == 5;
            // Shared WebRTC emits three-byte Annex B starts. PVAVC requires four.
            slices_.push_back(0);
            slices_.insert(slices_.end(), nal.begin(), nal.end());
        }
    }
    if (!packet.marker) return Result::Pending;
    if (slices_.empty() || (waiting_ && !idr_) || sps_.empty() || pps_.empty()) {
        lost();
        return Result::NeedKeyframe;
    }
    frame.clear();
    if (idr_) {
        frame.push_back(0);
        frame.insert(frame.end(), sps_.begin(), sps_.end());
        frame.push_back(0);
        frame.insert(frame.end(), pps_.begin(), pps_.end());
    }
    frame.insert(frame.end(), slices_.begin(), slices_.end());
    slices_.clear();
    waiting_ = idr_ = false;
    return Result::Ready;
}

IceCheck verifyIceCheck(const uint8_t* data, size_t length, const std::string& password) {
    auto be16 = [](const uint8_t* p) { return size_t(p[0]) * 256 + p[1]; };
    if (length < 44 || be16(data + 2) + 20 != length || password.empty()) return IceCheck::Invalid;
    bool useCandidate = false, controlling = false;
    for (size_t i = 20; i + 4 <= length;) {
        const size_t type = be16(data + i);
        const size_t size = be16(data + i + 2);
        if (i + 4 + size > length) return IceCheck::Invalid;
        if (type == 0x0025 && size == 0) useCandidate = true;
        if (type == 0x802a && size == 8) controlling = true;
        if (type == 8) {
            if (size != 20) return IceCheck::Invalid;
            // RFC 5389: the HMAC covers preceding attributes with the length through MESSAGE-INTEGRITY.
            std::vector<uint8_t> prefix(data, data + i);
            prefix[2] = (i + 4) >> 8;
            prefix[3] = i + 4;
            auto tag = rtc::hmacSha1(reinterpret_cast<const uint8_t*>(password.data()), password.size(),
                                     prefix.data(), prefix.size());
            uint8_t difference = 0;
            for (size_t j = 0; j < tag.size(); ++j) difference |= tag[j] ^ data[i + 4 + j];
            if (difference != 0) return IceCheck::Invalid;
            // Only attributes covered by MESSAGE-INTEGRITY may select the media path.
            return be16(data) == 1 && controlling && useCandidate ? IceCheck::Nominated : IceCheck::Valid;
        }
        i += 4 + ((size + 3) & ~size_t(3));
    }
    return IceCheck::Invalid;
}
} // namespace rommdsi::stream

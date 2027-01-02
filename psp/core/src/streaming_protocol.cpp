#include "rommpsp/streaming_protocol.hpp"
#include "rommpsp/emulator_registry.hpp"
#include "rommpsp/crypto_utils.hpp"
#include "rommpsp/romm_url.hpp"
#include <nlohmann/json.hpp>
#include <algorithm>
#include <cctype>
#include <cstdio>
#include <cstring>

namespace rommpsp {

namespace {
using json = nlohmann::json;

std::string strOr(const json& o, const char* k, const std::string& def = "") {
    if (!o.is_object() || !o.contains(k) || !o[k].is_string()) return def;
    return o[k].get<std::string>();
}

int intOr(const json& o, const char* k, int def = 0) {
    if (!o.is_object() || !o.contains(k)) return def;
    if (o[k].is_number_integer()) return o[k].get<int>();
    return def;
}

int64_t int64Or(const json& o, const char* k, int64_t def = 0) {
    if (!o.is_object() || !o.contains(k)) return def;
    if (o[k].is_number_integer()) return o[k].get<int64_t>();
    return def;
}

bool boolOr(const json& o, const char* k, bool def = false) {
    if (!o.is_object() || !o.contains(k) || !o[k].is_boolean()) return def;
    return o[k].get<bool>();
}

uint16_t readBe16(const uint8_t* p) {
    return (static_cast<uint16_t>(p[0]) << 8) | static_cast<uint16_t>(p[1]);
}

std::string base64UrlEncode(const std::string& input) {
    std::string b64 = base64Encode(input);
    std::string out;
    out.reserve(b64.size());
    for (char c : b64) {
        if (c == '+') out.push_back('-');
        else if (c == '/') out.push_back('_');
        else if (c != '=') out.push_back(c);
    }
    return out;
}

std::string lowerTrim(const std::string& s) {
    size_t a = 0;
    while (a < s.size() && std::isspace(static_cast<unsigned char>(s[a]))) ++a;
    size_t b = s.size();
    while (b > a && std::isspace(static_cast<unsigned char>(s[b - 1]))) --b;
    std::string out = s.substr(a, b - a);
    std::transform(out.begin(), out.end(), out.begin(),
                   [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    return out;
}

} // namespace

const StreamingContainerConfig* StreamingConfig::containerForPlatform(const std::string& platformSlug) const {
    if (!enabled) return nullptr;
    std::string raw = lowerTrim(platformSlug);
    std::string canon = EmulatorRegistry::canonicalSystemSlug(raw);
    for (const auto& c : containers) {
        std::string cp = lowerTrim(c.platform);
        if (cp == raw || cp == canon || EmulatorRegistry::canonicalSystemSlug(cp) == canon) {
            return &c;
        }
    }
    return nullptr;
}

bool StreamingConfig::isPlatformStreamable(const std::string& platformSlug) const {
    return containerForPlatform(platformSlug) != nullptr;
}

namespace streaming {

bool parseStreamingConfig(const std::string& body, StreamingConfig& out) {
    auto doc = json::parse(body, nullptr, false);
    if (doc.is_discarded() || !doc.is_object()) return false;

    out = StreamingConfig{};
    out.enabled = boolOr(doc, "enabled", false);

    if (doc.contains("emulator_labels") && doc["emulator_labels"].is_object()) {
        for (auto it = doc["emulator_labels"].begin(); it != doc["emulator_labels"].end(); ++it) {
            if (it.value().is_string()) {
                out.emulatorLabels[it.key()] = it.value().get<std::string>();
            }
        }
    }

    if (doc.contains("containers") && doc["containers"].is_array()) {
        for (const auto& item : doc["containers"]) {
            if (!item.is_object()) continue;
            StreamingContainerConfig c;
            c.platform = strOr(item, "platform");
            if (c.platform.empty()) continue;
            c.host = strOr(item, "host");
            c.emulator = strOr(item, "emulator");
            c.label = strOr(item, "label");
            if (c.label.empty()) c.label = !c.emulator.empty() ? c.emulator : c.platform;
            c.supportsMemoryCards = boolOr(item, "supports_memory_cards", false);
            c.supportsSavePicker = boolOr(item, "supports_save_picker", false);
            c.supportsLiveStates = boolOr(item, "supports_live_states", false);
            if (item.contains("capabilities") && item["capabilities"].is_object()) {
                const auto& cap = item["capabilities"];
                c.capabilities.maxSlots = intOr(cap, "max_slots", 0);
                c.capabilities.hasAutosave = boolOr(cap, "has_autosave", false);
                c.capabilities.autosaveSlot = intOr(cap, "autosave_slot", 0);
                c.capabilities.hasMemoryCard = boolOr(cap, "has_memory_card", false);
                c.capabilities.supportsDiscSwap = boolOr(cap, "supports_disc_swap", false);
            }
            if (item.contains("import_kinds") && item["import_kinds"].is_array()) {
                for (const auto& k : item["import_kinds"]) {
                    if (k.is_string()) c.importKinds.push_back(k.get<std::string>());
                }
            }
            out.containers.push_back(std::move(c));
        }
    }
    return true;
}

bool parseSessionClaim(const std::string& body, StreamingSessionClaim& out) {
    auto doc = json::parse(body, nullptr, false);
    if (doc.is_discarded() || !doc.is_object()) return false;
    out = StreamingSessionClaim{};
    out.platform = strOr(doc, "platform");
    out.container = strOr(doc, "container");
    out.label = strOr(doc, "label");
    out.romName = strOr(doc, "rom_name");
    out.claimedAt = strOr(doc, "claimed_at");
    return !out.platform.empty();
}

bool parseClaimConflict(const std::string& body, StreamingClaimConflict& out) {
    out = {};
    auto doc = json::parse(body, nullptr, false);
    if (!doc.is_object() || !doc.contains("detail") || !doc["detail"].is_object()) return false;
    const auto& detail = doc["detail"];
    out.draining = boolOr(detail, "draining");
    if (out.draining) return true;
    out.claimedAt = strOr(detail, "claimed_at");
    out.romName = strOr(detail, "rom_name");
    return !out.claimedAt.empty();
}

bool parseSessionStatus(const std::string& body, StreamingSessionStatus& out) {
    auto doc = json::parse(body, nullptr, false);
    if (doc.is_discarded() || !doc.is_object()) return false;
    out = StreamingSessionStatus{};
    out.status = strOr(doc, "status");
    out.platform = strOr(doc, "platform");
    out.host = strOr(doc, "host");
    out.core = strOr(doc, "core");
    out.extractionPhase = strOr(doc, "extraction_phase");
    if (doc.contains("termination") && doc["termination"].is_object()) {
        out.terminationReason = strOr(doc["termination"], "reason");
        out.endedBy = strOr(doc["termination"], "ended_by");
    }
    return !out.status.empty();
}

bool parseExitStatus(const std::string& body, StreamingExitStatus& out) {
    out = {};
    const auto doc = json::parse(body, nullptr, false);
    if (!doc.is_object()) return false;
    const auto status = strOr(doc, "status");
    if (status != "ok" && status != "not_found") return false;
    if (!doc.contains("saved") || !doc["saved"].is_boolean()) return false;
    out.saved = status == "ok" && doc["saved"].get<bool>();
    out.released = boolOr(doc, "released", false);
    return true;
}

bool parseJoinableSessions(const std::string& body, const std::string& origin, std::vector<JoinableStreamSession>& out) {
    auto doc = json::parse(body, nullptr, false);
    if (doc.is_discarded() || !doc.is_object()) return false;
    out.clear();
    if (!doc.contains("sessions") || !doc["sessions"].is_array()) return true;
    for (const auto& s : doc["sessions"]) {
        if (!s.is_object()) continue;
        JoinableStreamSession j;
        j.container = strOr(s, "container");
        j.label = strOr(s, "label");
        j.platform = strOr(s, "platform");
        if (j.platform.empty()) continue;
        j.romId = int64Or(s, "rom_id", 0);
        j.romName = strOr(s, "rom_name");
        j.hostUsername = strOr(s, "host_username");
        j.claimedAt = strOr(s, "claimed_at");
        j.platformDisplayName = strOr(s, "platform_display_name");
        std::string cov = strOr(s, "path_cover_large");
        if (cov.empty()) cov = strOr(s, "path_cover_small");
        if (cov.empty()) cov = strOr(s, "url_cover");
        j.coverUrl = resolveRelativeUrl(origin, cov);
        out.push_back(std::move(j));
    }
    return true;
}

bool parseWebstationContext(const std::string& body, WebstationSessionContext& out) {
    auto doc = json::parse(body, nullptr, false);
    if (doc.is_discarded() || !doc.is_object()) return false;
    out = WebstationSessionContext{};
    out.userToken = strOr(doc, "userToken");
    if (out.userToken.empty()) return false;
    out.sessionId = strOr(doc, "sessionId");
    out.userRole = strOr(doc, "userRole", "controller");
    out.userPublicId = strOr(doc, "userPublicId");
    out.username = strOr(doc, "username");
    out.gameName = strOr(doc, "gameName");
    out.multiplayer = boolOr(doc, "multiplayer", false);
    out.emulator = strOr(doc, "emulator");
    out.phase = strOr(doc, "phase");
    out.iframeSrc = strOr(doc, "iframeSrc", "stream/");
    if (out.iframeSrc.empty()) out.iframeSrc = "stream/";
    return true;
}

bool parseStreamApiStatus(const std::string& body, StreamApiStatus& out) {
    auto doc = json::parse(body, nullptr, false);
    if (doc.is_discarded() || !doc.is_object()) return false;
    out = StreamApiStatus{};
    out.currentMode = lowerTrim(strOr(doc, "current_mode"));
    out.enableDualMode = boolOr(doc, "enable_dual_mode", false);
    if (doc.contains("available_modes") && doc["available_modes"].is_array()) {
        for (const auto& m : doc["available_modes"]) {
            if (m.is_string()) {
                std::string lm = lowerTrim(m.get<std::string>());
                if (!lm.empty()) out.availableModes.push_back(std::move(lm));
            }
        }
    }
    return !out.currentMode.empty();
}

std::string resolveRoomUrl(const std::string& origin, const std::string& rawHost) {
    return resolveRelativeUrl(origin, rawHost);
}

static std::string stripQueryFragment(const std::string& url) {
    size_t cut = url.find_first_of("?#");
    return (cut == std::string::npos) ? url : url.substr(0, cut);
}

static std::string ensureTrailingSlash(std::string s) {
    if (!s.empty() && s.back() != '/') s.push_back('/');
    return s;
}

static std::string buildStreamBaseHttpUrl(const std::string& roomUrl, const std::string& iframeSrc) {
    std::string base = ensureTrailingSlash(stripQueryFragment(roomUrl));
    std::string cleanIframe = stripQueryFragment(iframeSrc);
    while (!cleanIframe.empty() && cleanIframe.front() == '/') cleanIframe.erase(cleanIframe.begin());
    if (cleanIframe.empty()) cleanIframe = "stream/";
    cleanIframe = ensureTrailingSlash(cleanIframe);
    return base + cleanIframe;
}

std::string buildSessionContextUrl(const std::string& roomUrl) {
    // Preserve ?token=... query if present on roomUrl
    size_t q = roomUrl.find('?');
    std::string base = ensureTrailingSlash(stripQueryFragment(roomUrl));
    std::string query = (q != std::string::npos) ? roomUrl.substr(q) : "";
    return base + "api/session/context" + query;
}

std::string buildStreamApiStatusUrl(const std::string& roomUrl, const std::string& iframeSrc) {
    return buildStreamBaseHttpUrl(roomUrl, iframeSrc) + "api/status";
}

std::string buildStreamApiSwitchUrl(const std::string& roomUrl, const std::string& iframeSrc) {
    return buildStreamBaseHttpUrl(roomUrl, iframeSrc) + "api/switch";
}

std::string buildStreamModeSwitchBody(const std::string& mode) {
    return json{{"mode", mode}}.dump();
}

std::string buildMediaWsUrl(const std::string& roomUrl, const std::string& iframeSrc) {
    std::string url = buildStreamBaseHttpUrl(roomUrl, iframeSrc) + "api/websockets";
    if (url.rfind("https://", 0) == 0) url.replace(0, 8, "wss://");
    else if (url.rfind("http://", 0) == 0) url.replace(0, 7, "ws://");
    return url;
}

std::string buildRoomWsUrl(const std::string& roomUrl, const std::string& userToken) {
    std::string base = ensureTrailingSlash(stripQueryFragment(roomUrl));
    if (base.rfind("https://", 0) == 0) base.replace(0, 8, "wss://");
    else if (base.rfind("http://", 0) == 0) base.replace(0, 7, "ws://");
    return base + "ws/room?token=" + urlEncodeQueryValue(userToken);
}

ParsedWsUrl parseWebSocketUrl(const std::string& wsUrl) {
    ParsedWsUrl out;
    size_t pos = 0;
    if (wsUrl.rfind("wss://", 0) == 0) {
        out.useTls = true;
        out.port = 443;
        pos = 6;
    } else if (wsUrl.rfind("ws://", 0) == 0) {
        out.useTls = false;
        out.port = 80;
        pos = 5;
    } else {
        return out;
    }

    size_t slash = wsUrl.find('/', pos);
    std::string authority = (slash == std::string::npos) ? wsUrl.substr(pos) : wsUrl.substr(pos, slash - pos);
    out.pathAndQuery = (slash == std::string::npos) ? "/" : wsUrl.substr(slash);

    size_t colon = authority.rfind(':');
    if (colon != std::string::npos && authority.find(']') == std::string::npos) {
        out.host = authority.substr(0, colon);
        std::string portStr = authority.substr(colon + 1);
        char* endPtr = nullptr;
        long p = std::strtol(portStr.c_str(), &endPtr, 10);
        if (!endPtr || *endPtr != '\0') return out;
        out.port = static_cast<int>(p);
    } else {
        out.host = authority;
    }
    if (out.host.empty() || out.port <= 0 || out.port > 65535) return out;

    out.originHeader = (out.useTls ? "https://" : "http://") + out.host;
    if ((out.useTls && out.port != 443) || (!out.useTls && out.port != 80)) {
        out.originHeader += ":" + std::to_string(out.port);
    }
    out.valid = true;
    return out;
}

std::string buildSubprotocolHeader(const std::string& userToken) {
    if (userToken.empty()) return "selkies";
    return "selkies, selkies.token." + base64UrlEncode(userToken);
}

bool parseVideoPacket(const uint8_t* data, size_t len, SelkiesVideoPacket& out) {
    out = SelkiesVideoPacket{};
    if (!data || len < 2) return false;
    uint8_t type = data[0];
    if (type == 0x04) {
        if (len <= 12) return false;
        out.kind = SelkiesVideoKind::H264Frame;
        out.flags = data[1];
        out.frameId = readBe16(data + 2);
        out.width = readBe16(data + 6);
        out.height = readBe16(data + 8);
        out.reference = readBe16(data + 10);
        out.payload = data + 12;
        out.payloadSize = len - 12;
        return true;
    }
    if (type == 0x03) {
        if (len <= 6) return false;
        out.kind = SelkiesVideoKind::JpegStripe;
        out.frameId = readBe16(data + 2);
        out.stripeId = readBe16(data + 4);
        out.payload = data + 6;
        out.payloadSize = len - 6;
        return true;
    }
    return false;
}

bool unpackOpusPacket(const uint8_t* data, size_t len, const uint8_t*& outPtr, size_t& outLen) {
    outPtr = nullptr;
    outLen = 0;
    if (!data || len <= 2 || data[0] != 0x01) return false;

    uint8_t header = data[1];
    size_t redundantCount = static_cast<size_t>(header & 0x7F);
    if (redundantCount == 0) {
        outPtr = data + 2;
        outLen = len - 2;
        return outLen > 0;
    }

    size_t headerEnd = 6 + redundantCount * 4 + 1;
    if (len <= headerEnd) return false;

    size_t skipBytes = 0;
    for (size_t i = 0; i < redundantCount; ++i) {
        size_t idx = 6 + i * 4;
        uint32_t word = (static_cast<uint32_t>(data[idx + 1]) << 16) |
                        (static_cast<uint32_t>(data[idx + 2]) << 8) |
                        static_cast<uint32_t>(data[idx + 3]);
        skipBytes += static_cast<size_t>(word & 1023U);
    }

    size_t primaryOffset = headerEnd + skipBytes;
    if (primaryOffset >= len) return false;
    outPtr = data + primaryOffset;
    outLen = len - primaryOffset;
    return outLen > 0;
}

std::vector<std::vector<uint8_t>> splitAnnexBNalUnitsForMvd(const uint8_t* data, size_t len) {
    std::vector<std::vector<uint8_t>> nalus;
    if (!data || len < 4) return nalus;

    struct StartMark { size_t startCodePos; size_t payloadPos; };
    std::vector<StartMark> marks;

    for (size_t i = 0; i + 2 < len; ) {
        if (data[i] == 0x00 && data[i + 1] == 0x00) {
            if (data[i + 2] == 0x01) {
                marks.push_back({i, i + 3});
                i += 3;
                continue;
            }
            if (i + 3 < len && data[i + 2] == 0x00 && data[i + 3] == 0x01) {
                marks.push_back({i, i + 4});
                i += 4;
                continue;
            }
        }
        ++i;
    }

    if (marks.empty()) {
        // Fallback: wrap raw NAL body with 3-byte 00 00 01 prefix
        std::vector<uint8_t> unit;
        unit.reserve(3 + len);
        unit.push_back(0x00);
        unit.push_back(0x00);
        unit.push_back(0x01);
        unit.insert(unit.end(), data, data + len);
        nalus.push_back(std::move(unit));
        return nalus;
    }

    nalus.reserve(marks.size());
    for (size_t m = 0; m < marks.size(); ++m) {
        size_t payloadStart = marks[m].payloadPos;
        size_t payloadEnd = (m + 1 < marks.size()) ? marks[m + 1].startCodePos : len;
        if (payloadEnd <= payloadStart) continue;

        // Always normalize to 3-byte `00 00 01` prefix as required by 3DS mvdstdProcessVideoFrame()
        std::vector<uint8_t> unit;
        unit.reserve(3 + (payloadEnd - payloadStart));
        unit.push_back(0x00);
        unit.push_back(0x00);
        unit.push_back(0x01);
        unit.insert(unit.end(), data + payloadStart, data + payloadEnd);
        nalus.push_back(std::move(unit));
    }
    return nalus;
}

std::string buildSettingsCommand(int width, int height, bool manualResolution, const std::string& encoder, int jpegQuality) {
    const std::string enc = encoder.empty() ? "jpeg" : encoder;
    const bool isJpeg = (enc == "jpeg");
    json dict = {
        {"encoder", enc},
        {"video_fullcolor", false},
        {"video_10bit", false},
        {"manual_resolution", manualResolution},
        {"framerate", kStreamFps},
        {"displayId", "primary"},
        {"displayScale", 1},
        {"useCssScaling", false},
        {"audioRedundancy", false},
        {"color_scheme", "dark"}
    };
    if (isJpeg) {
        dict["video_streaming_mode"] = "websockets";
        dict["jpeg_quality"] = jpegQuality;
        dict["use_paint_over_quality"] = false;
        dict["video_lossless_still"] = false;
    } else {
        // Pixelflux software H.264 emits Baseline/CAVLC rather than NVENC High.
        dict["use_cpu"] = true;
        dict["cpu_encode_threading"] = false;
        dict["rate_control_mode"] = "cbr";
        dict["video_crf"] = 18;
        dict["video_bitrate"] = kVideoBitrateKbps;
    }
    if (manualResolution) {
        dict["manual_width"] = width;
        dict["manual_height"] = height;
    } else {
        dict["initialClientWidth"] = width;
        dict["initialClientHeight"] = height;
    }
    return "SETTINGS," + dict.dump();
}

std::string buildResizeCommand(int width, int height) {
    return "r," + std::to_string(width) + "x" + std::to_string(height) + ",primary";
}

std::string buildGamepadConnectCommand(int slot, const std::string& name, int axes, int buttons) {
    return "js,c," + std::to_string(slot) + "," + base64Encode(name) + "," +
           std::to_string(axes) + "," + std::to_string(buttons);
}

std::string buildGamepadDisconnectCommand(int slot) {
    return "js,d," + std::to_string(slot);
}

std::string buildGamepadButtonCommand(int slot, int buttonIndex, float value) {
    char buf[48];
    std::snprintf(buf, sizeof(buf), "js,b,%d,%d,%.3f", slot, buttonIndex, value);
    return std::string(buf);
}

std::string buildGamepadAxisCommand(int slot, int axisIndex, float value) {
    char buf[48];
    std::snprintf(buf, sizeof(buf), "js,a,%d,%d,%.4f", slot, axisIndex, value);
    return std::string(buf);
}

std::string buildGamepadHeartbeatCommand(int slot) {
    return "js,h," + std::to_string(slot);
}

std::string buildFrameAckCommand(uint16_t frameId, int decodeMs, double nowMs) {
    char buf[64];
    std::snprintf(buf, sizeof(buf), "CLIENT_FRAME_ACK %u %d %.1f",
                  static_cast<unsigned>(frameId), decodeMs < 0 ? 0 : decodeMs, nowMs);
    return std::string(buf);
}

} // namespace streaming
} // namespace rommpsp

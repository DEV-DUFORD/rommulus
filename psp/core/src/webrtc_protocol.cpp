#include "rommpsp/webrtc_protocol.hpp"
#include "rommpsp/crypto_utils.hpp"
#include <algorithm>
#include <cctype>
#include <cstdio>
#include <cstring>
#include <sstream>

namespace rommpsp {
namespace webrtc {

namespace {

constexpr char kVideoTimingUri[] = "http://www.webrtc.org/experiments/rtp-hdrext/video-timing";

inline uint16_t readBe16(const uint8_t* p) {
    return static_cast<uint16_t>((static_cast<uint16_t>(p[0]) << 8) | p[1]);
}
inline uint32_t readBe32(const uint8_t* p) {
    return (static_cast<uint32_t>(p[0]) << 24) |
           (static_cast<uint32_t>(p[1]) << 16) |
           (static_cast<uint32_t>(p[2]) << 8)  |
           static_cast<uint32_t>(p[3]);
}
inline void writeBe16(uint8_t* p, uint16_t v) {
    p[0] = static_cast<uint8_t>((v >> 8) & 0xFF);
    p[1] = static_cast<uint8_t>(v & 0xFF);
}
inline void writeBe32(uint8_t* p, uint32_t v) {
    p[0] = static_cast<uint8_t>((v >> 24) & 0xFF);
    p[1] = static_cast<uint8_t>((v >> 16) & 0xFF);
    p[2] = static_cast<uint8_t>((v >> 8) & 0xFF);
    p[3] = static_cast<uint8_t>(v & 0xFF);
}
inline void writeBe64(uint8_t* p, uint64_t v) {
    writeBe32(p, static_cast<uint32_t>(v >> 32));
    writeBe32(p + 4, static_cast<uint32_t>(v & 0xFFFFFFFFu));
}
inline void appendBe16(std::vector<uint8_t>& b, uint16_t v) {
    b.push_back(static_cast<uint8_t>((v >> 8) & 0xFF));
    b.push_back(static_cast<uint8_t>(v & 0xFF));
}
inline void appendBe32(std::vector<uint8_t>& b, uint32_t v) {
    b.push_back(static_cast<uint8_t>((v >> 24) & 0xFF));
    b.push_back(static_cast<uint8_t>((v >> 16) & 0xFF));
    b.push_back(static_cast<uint8_t>((v >> 8) & 0xFF));
    b.push_back(static_cast<uint8_t>(v & 0xFF));
}

std::string trimCrLf(const std::string& s) {
    size_t a = 0;
    while (a < s.size() && (s[a] == ' ' || s[a] == '\t' || s[a] == '\r' || s[a] == '\n')) ++a;
    size_t b = s.size();
    while (b > a && (s[b - 1] == ' ' || s[b - 1] == '\t' || s[b - 1] == '\r' || s[b - 1] == '\n')) --b;
    return s.substr(a, b - a);
}

std::string toLowerStr(std::string s) {
    for (char& c : s) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    return s;
}

// ---- Self-contained SHA-1 (FIPS 180-4) for STUN MESSAGE-INTEGRITY & SRTP HMAC-SHA1-80 ----

struct Sha1Ctx {
    uint32_t h[5] = {0x67452301u, 0xEFCDAB89u, 0x98BADCFEu, 0x10325476u, 0xC3D2E1F0u};
    uint8_t buf[64]{};
    size_t bufLen = 0;
    uint64_t totalBytes = 0;

    static inline uint32_t rol(uint32_t v, unsigned bits) {
        return (v << bits) | (v >> (32 - bits));
    }

    void processBlock(const uint8_t block[64]) {
        uint32_t w[80];
        for (int i = 0; i < 16; ++i) w[i] = readBe32(block + i * 4);
        for (int i = 16; i < 80; ++i) w[i] = rol(w[i - 3] ^ w[i - 8] ^ w[i - 14] ^ w[i - 16], 1);

        uint32_t a = h[0], b = h[1], c = h[2], d = h[3], e = h[4];
        for (int i = 0; i < 80; ++i) {
            uint32_t f = 0, k = 0;
            if (i < 20)      { f = (b & c) | ((~b) & d); k = 0x5A827999u; }
            else if (i < 40) { f = b ^ c ^ d;            k = 0x6ED9EBA1u; }
            else if (i < 60) { f = (b & c) | (b & d) | (c & d); k = 0x8F1BBCDCu; }
            else             { f = b ^ c ^ d;            k = 0xCA62C1D6u; }
            uint32_t tmp = rol(a, 5) + f + e + k + w[i];
            e = d; d = c; c = rol(b, 30); b = a; a = tmp;
        }
        h[0] += a; h[1] += b; h[2] += c; h[3] += d; h[4] += e;
    }

    void update(const uint8_t* data, size_t len) {
        totalBytes += len;
        size_t pos = 0;
        if (bufLen > 0) {
            size_t take = std::min(64 - bufLen, len);
            std::memcpy(buf + bufLen, data, take);
            bufLen += take;
            pos += take;
            if (bufLen == 64) {
                processBlock(buf);
                bufLen = 0;
            }
        }
        while (pos + 64 <= len) {
            processBlock(data + pos);
            pos += 64;
        }
        if (pos < len) {
            bufLen = len - pos;
            std::memcpy(buf, data + pos, bufLen);
        }
    }

    std::array<uint8_t, 20> finish() {
        uint64_t totalBits = totalBytes * 8ULL;
        uint8_t pad = 0x80;
        update(&pad, 1);
        uint8_t zero = 0;
        while (bufLen != 56) update(&zero, 1);
        uint8_t lenBe[8];
        writeBe64(lenBe, totalBits);
        update(lenBe, 8);
        std::array<uint8_t, 20> out{};
        for (int i = 0; i < 5; ++i) writeBe32(out.data() + i * 4, h[i]);
        return out;
    }
};

// ---- Self-contained FIPS-197 AES-128 block encryption for RFC 3711 SRTP AES-128-CM ----

static const uint8_t kAesSbox[256] = {
    0x63,0x7c,0x77,0x7b,0xf2,0x6b,0x6f,0xc5,0x30,0x01,0x67,0x2b,0xfe,0xd7,0xab,0x76,
    0xca,0x82,0xc9,0x7d,0xfa,0x59,0x47,0xf0,0xad,0xd4,0xa2,0xaf,0x9c,0xa4,0x72,0xc0,
    0xb7,0xfd,0x93,0x26,0x36,0x3f,0xf7,0xcc,0x34,0xa5,0xe5,0xf1,0x71,0xd8,0x31,0x15,
    0x04,0xc7,0x23,0xc3,0x18,0x96,0x05,0x9a,0x07,0x12,0x80,0xe2,0xeb,0x27,0xb2,0x75,
    0x09,0x83,0x2c,0x1a,0x1b,0x6e,0x5a,0xa0,0x52,0x3b,0xd6,0xb3,0x29,0xe3,0x2f,0x84,
    0x53,0xd1,0x00,0xed,0x20,0xfc,0xb1,0x5b,0x6a,0xcb,0xbe,0x39,0x4a,0x4c,0x58,0xcf,
    0xd0,0xef,0xaa,0xfb,0x43,0x4d,0x33,0x85,0x45,0xf9,0x02,0x7f,0x50,0x3c,0x9f,0xa8,
    0x51,0xa3,0x40,0x8f,0x92,0x9d,0x38,0xf5,0xbc,0xb6,0xda,0x21,0x10,0xff,0xf3,0xd2,
    0xcd,0x0c,0x13,0xec,0x5f,0x97,0x44,0x17,0xc4,0xa7,0x7e,0x3d,0x64,0x5d,0x19,0x73,
    0x60,0x81,0x4f,0xdc,0x22,0x2a,0x90,0x88,0x46,0xee,0xb8,0x14,0xde,0x5e,0x0b,0xdb,
    0xe0,0x32,0x3a,0x0a,0x49,0x06,0x24,0x5c,0xc2,0xd3,0xac,0x62,0x91,0x95,0xe4,0x79,
    0xe7,0xc8,0x37,0x6d,0x8d,0xd5,0x4e,0xa9,0x6c,0x56,0xf4,0xea,0x65,0x7a,0xae,0x08,
    0xba,0x78,0x25,0x2e,0x1c,0xa6,0xb4,0xc6,0xe8,0xdd,0x74,0x1f,0x4b,0xbd,0x8b,0x8a,
    0x70,0x3e,0xb5,0x66,0x48,0x03,0xf6,0x0e,0x61,0x35,0x57,0xb9,0x86,0xc1,0x1d,0x9e,
    0xe1,0xf8,0x98,0x11,0x69,0xd9,0x8e,0x94,0x9b,0x1e,0x87,0xe9,0xce,0x55,0x28,0xdf,
    0x8c,0xa1,0x89,0x0d,0xbf,0xe6,0x42,0x68,0x41,0x99,0x2d,0x0f,0xb0,0x54,0xbb,0x16
};

static const uint8_t kAesRcon[10] = {0x01,0x02,0x04,0x08,0x10,0x20,0x40,0x80,0x1b,0x36};

inline uint8_t xtime(uint8_t x) {
    return static_cast<uint8_t>((x << 1) ^ ((x & 0x80) ? 0x1b : 0x00));
}

void aes128KeyExpand(const uint8_t key[16], uint8_t rk[176]) {
    std::memcpy(rk, key, 16);
    for (int i = 4; i < 44; ++i) {
        uint8_t t[4];
        std::memcpy(t, rk + (i - 1) * 4, 4);
        if ((i % 4) == 0) {
            uint8_t tmp = t[0];
            t[0] = kAesSbox[t[1]] ^ kAesRcon[i / 4 - 1];
            t[1] = kAesSbox[t[2]];
            t[2] = kAesSbox[t[3]];
            t[3] = kAesSbox[tmp];
        }
        for (int j = 0; j < 4; ++j) {
            rk[i * 4 + j] = rk[(i - 4) * 4 + j] ^ t[j];
        }
    }
}

void aes128EncryptBlock(const uint8_t rk[176], const uint8_t in[16], uint8_t out[16]) {
    uint8_t s[16];
    for (int i = 0; i < 16; ++i) s[i] = in[i] ^ rk[i];

    for (int round = 1; round <= 10; ++round) {
        for (int i = 0; i < 16; ++i) s[i] = kAesSbox[s[i]];

        // ShiftRows (column-major state)
        uint8_t t;
        t = s[1]; s[1] = s[5]; s[5] = s[9]; s[9] = s[13]; s[13] = t;
        std::swap(s[2], s[10]); std::swap(s[6], s[14]);
        t = s[15]; s[15] = s[11]; s[11] = s[7]; s[7] = s[3]; s[3] = t;

        if (round < 10) {
            for (int c = 0; c < 4; ++c) {
                uint8_t* col = s + c * 4;
                uint8_t a0 = col[0], a1 = col[1], a2 = col[2], a3 = col[3];
                uint8_t xr = a0 ^ a1 ^ a2 ^ a3;
                col[0] ^= xr ^ xtime(a0 ^ a1);
                col[1] ^= xr ^ xtime(a1 ^ a2);
                col[2] ^= xr ^ xtime(a2 ^ a3);
                col[3] ^= xr ^ xtime(a3 ^ a0);
            }
        }
        const uint8_t* rkp = rk + round * 16;
        for (int i = 0; i < 16; ++i) s[i] ^= rkp[i];
    }
    std::memcpy(out, s, 16);
}

std::string stripQueryFrag(const std::string& url) {
    size_t cut = url.find_first_of("?#");
    return (cut == std::string::npos) ? url : url.substr(0, cut);
}

std::string ensureSlash(std::string s) {
    if (!s.empty() && s.back() != '/') s.push_back('/');
    return s;
}

} // namespace

// ---- Checksums & HMAC ----

uint32_t crc32Ieee(const uint8_t* data, size_t len) {
    uint32_t crc = 0xFFFFFFFFu;
    for (size_t i = 0; i < len; ++i) {
        crc ^= data[i];
        for (int b = 0; b < 8; ++b) {
            crc = (crc >> 1) ^ (0xEDB88320u & (-(crc & 1u)));
        }
    }
    return ~crc;
}

uint32_t crc32cCastagnoli(const uint8_t* data, size_t len) {
    uint32_t crc = 0xFFFFFFFFu;
    for (size_t i = 0; i < len; ++i) {
        crc ^= data[i];
        for (int b = 0; b < 8; ++b) {
            crc = (crc >> 1) ^ (0x82F63B78u & (-(crc & 1u)));
        }
    }
    return ~crc;
}

std::array<uint8_t, 20> hmacSha1(const uint8_t* key, size_t keyLen, const uint8_t* data, size_t dataLen) {
    uint8_t kBlock[64]{};
    if (keyLen > 64) {
        Sha1Ctx c;
        c.update(key, keyLen);
        auto d = c.finish();
        std::memcpy(kBlock, d.data(), 20);
    } else if (keyLen > 0) {
        std::memcpy(kBlock, key, keyLen);
    }
    uint8_t ipad[64], opad[64];
    for (int i = 0; i < 64; ++i) {
        ipad[i] = kBlock[i] ^ 0x36;
        opad[i] = kBlock[i] ^ 0x5C;
    }
    Sha1Ctx inner;
    inner.update(ipad, 64);
    inner.update(data, dataLen);
    auto innerHash = inner.finish();

    Sha1Ctx outer;
    outer.update(opad, 64);
    outer.update(innerHash.data(), 20);
    return outer.finish();
}

// ---- URLs ----

std::string buildSignalingWsUrl(const std::string& roomUrl, const std::string& iframeSrc) {
    std::string base = ensureSlash(stripQueryFrag(roomUrl));
    if (base.rfind("https://", 0) == 0) base.replace(0, 8, "wss://");
    else if (base.rfind("http://", 0) == 0) base.replace(0, 7, "ws://");

    std::string cleanIframe = stripQueryFrag(iframeSrc);
    while (!cleanIframe.empty() && cleanIframe.front() == '/') cleanIframe.erase(cleanIframe.begin());
    if (cleanIframe.empty()) cleanIframe = "stream/";
    cleanIframe = ensureSlash(cleanIframe);

    return base + cleanIframe + "api/webrtc/signaling/";
}

std::string buildTurnUrl(const std::string& roomUrl, const std::string& iframeSrc) {
    std::string base = ensureSlash(stripQueryFrag(roomUrl));
    std::string cleanIframe = stripQueryFrag(iframeSrc);
    while (!cleanIframe.empty() && cleanIframe.front() == '/') cleanIframe.erase(cleanIframe.begin());
    if (cleanIframe.empty()) cleanIframe = "stream/";
    cleanIframe = ensureSlash(cleanIframe);
    return base + cleanIframe + "api/turn";
}

// ---- SDP & ICE Parsing ----

bool parseIceCandidateLine(const std::string& rawLine, IceCandidate& out) {
    std::string s = trimCrLf(rawLine);
    if (s.rfind("a=", 0) == 0) s = s.substr(2);
    if (s.rfind("candidate:", 0) == 0) s = s.substr(10);
    else return false;

    std::istringstream iss(s);
    std::string compStr, prioStr, portStr, typKw;
    if (!(iss >> out.foundation >> compStr >> out.transport >> prioStr >> out.ip >> portStr >> typKw >> out.type)) {
        return false;
    }
    out.transport = toLowerStr(out.transport);
    out.type = toLowerStr(out.type);
    {
        char* e1 = nullptr;
        char* e2 = nullptr;
        char* e3 = nullptr;
        long comp = std::strtol(compStr.c_str(), &e1, 10);
        unsigned long prio = std::strtoul(prioStr.c_str(), &e2, 10);
        long p = std::strtol(portStr.c_str(), &e3, 10);
        if (!e1 || *e1 != '\0' || !e2 || *e2 != '\0' || !e3 || *e3 != '\0') return false;
        if (p <= 0 || p > 65535) return false;
        out.component = static_cast<int>(comp);
        out.priority = static_cast<uint32_t>(prio);
        out.port = static_cast<uint16_t>(p);
    }
    // Keep only IPv4 candidates (3DS soc:U is IPv4-only)
    if (out.ip.find(':') != std::string::npos || out.ip.find(".local") != std::string::npos) {
        return false;
    }
    return out.component == 1 && out.transport == "udp";
}

bool parseSdpOffer(const std::string& sdp, ParsedSdpOffer& out) {
    out = ParsedSdpOffer{};
    std::istringstream iss(sdp);
    std::string rawLine;

    SdpMediaSection* curMedia = nullptr;
    std::vector<std::pair<int, std::string>> curFmtps;
    std::vector<int> curH264Pts;
    std::vector<std::string> nackPts;

    auto finalizeCurMedia = [&]() {
        if (!curMedia) return;
        if (curMedia->type == "video" && !curH264Pts.empty()) {
            // Prefer Constrained Baseline (profile-level-id=42) + packetization-mode=1 for New 3DS MVD hardware!
            int chosen = curH264Pts.front();
            int bestScore = -1;
            std::string chosenFmtp;
            for (int pt : curH264Pts) {
                std::string fmtp;
                for (const auto& f : curFmtps) {
                    if (f.first == pt) { fmtp = f.second; break; }
                }
                int score = 0;
                if (fmtp.find("packetization-mode=1") != std::string::npos) score += 10;
                if (fmtp.find("profile-level-id=42") != std::string::npos ||
                    fmtp.find("profile-level-id=42e0") != std::string::npos) score += 50;
                else if (fmtp.find("profile-level-id=4d") != std::string::npos ||
                         fmtp.find("profile-level-id=4D") != std::string::npos) score += 20;
                else if (fmtp.find("profile-level-id=64") != std::string::npos) score -= 50;
                if (score > bestScore) {
                    bestScore = score;
                    chosen = pt;
                    chosenFmtp = fmtp;
                }
            }
            curMedia->preferredPt = chosen;
            curMedia->fmtpLine = chosenFmtp;
            curMedia->nack = std::any_of(nackPts.begin(), nackPts.end(), [&](const std::string& pt) {
                return pt == "*" || pt == std::to_string(chosen);
            });
            if (out.videoH264Pt < 0) {
                out.videoH264Pt = chosen;
                out.videoNack = curMedia->nack;
                out.videoTimingId = curMedia->videoTimingId;
                out.videoSsrc = curMedia->ssrc;
            }
        } else if (curMedia->type == "audio" && curMedia->preferredPt >= 0) {
            for (const auto& f : curFmtps) {
                if (f.first == curMedia->preferredPt) { curMedia->fmtpLine = f.second; break; }
            }
            if (out.audioOpusPt < 0) {
                out.audioOpusPt = curMedia->preferredPt;
                out.audioSsrc = curMedia->ssrc;
            }
        } else if (curMedia->type == "application") {
            out.sctpPort = curMedia->sctpPort;
        }
        curFmtps.clear();
        curH264Pts.clear();
        nackPts.clear();
    };

    while (std::getline(iss, rawLine)) {
        std::string line = trimCrLf(rawLine);
        if (line.size() < 2) continue;

        if (line.rfind("m=", 0) == 0) {
            finalizeCurMedia();
            std::istringstream ms(line.substr(2));
            SdpMediaSection sec;
            std::string portTok;
            ms >> sec.type >> portTok >> sec.proto;
            out.media.push_back(std::move(sec));
            curMedia = &out.media.back();
            continue;
        }

        if (line.rfind("a=group:BUNDLE ", 0) == 0) {
            std::istringstream bs(line.substr(15));
            std::string mid;
            while (bs >> mid) out.bundleMids.push_back(mid);
            continue;
        }
        if (line.rfind("a=ice-ufrag:", 0) == 0 && out.remoteUfrag.empty()) {
            out.remoteUfrag = line.substr(12);
            continue;
        }
        if (line.rfind("a=ice-pwd:", 0) == 0 && out.remotePwd.empty()) {
            out.remotePwd = line.substr(10);
            continue;
        }
        if (line.rfind("a=fingerprint:sha-256 ", 0) == 0 && out.remoteFingerprint.empty()) {
            out.remoteFingerprint = line.substr(22);
            continue;
        }
        if (line.rfind("a=setup:", 0) == 0 && out.remoteSetup.empty()) {
            out.remoteSetup = line.substr(8);
            continue;
        }

        if (!curMedia) continue;

        if (line.rfind("a=mid:", 0) == 0) {
            curMedia->mid = line.substr(6);
            if (out.firstMid.empty()) out.firstMid = curMedia->mid;
        } else if (line.rfind("a=sctp-port:", 0) == 0) {
            char* ep = nullptr;
            long v = std::strtol(line.c_str() + 12, &ep, 10);
            if (ep && ep != line.c_str() + 12) curMedia->sctpPort = static_cast<int>(v);
        } else if (curMedia->type == "video" && line.rfind("a=extmap:", 0) == 0) {
            std::istringstream ext(line.substr(9));
            int id;
            std::string uri;
            if (!(ext >> id) || id < 1 || id > 14) continue;
            if (ext.peek() == '/') {
                std::string direction;
                ext >> direction;
                if (direction != "/sendonly" && direction != "/sendrecv") continue;
            }
            if (ext >> uri && uri == kVideoTimingUri) curMedia->videoTimingId = static_cast<uint8_t>(id);
        } else if (line.rfind("a=rtcp-fb:", 0) == 0) {
            std::istringstream feedback(line.substr(10));
            std::string pt, type, parameter;
            if (feedback >> pt >> type && type == "nack" && !(feedback >> parameter)) {
                nackPts.push_back(pt);
            }
        } else if (line.rfind("a=rtpmap:", 0) == 0) {
            std::string rest = line.substr(9);
            size_t sp = rest.find(' ');
            if (sp != std::string::npos) {
                char* ep = nullptr;
                long v = std::strtol(rest.c_str(), &ep, 10);
                int pt = (sp && ep == rest.c_str() + sp) ? static_cast<int>(v) : -1;
                std::string codec = toLowerStr(rest.substr(sp + 1));
                if (pt >= 0) {
                    if (curMedia->type == "video" && codec.rfind("h264/", 0) == 0) {
                        curH264Pts.push_back(pt);
                    } else if (curMedia->type == "audio" && codec.rfind("opus/", 0) == 0 && curMedia->preferredPt < 0) {
                        curMedia->preferredPt = pt;
                    }
                }
            }
        } else if (line.rfind("a=fmtp:", 0) == 0) {
            std::string rest = line.substr(7);
            size_t sp = rest.find(' ');
            if (sp != std::string::npos) {
                char* ep = nullptr;
                long pt = std::strtol(rest.c_str(), &ep, 10);
                if (sp && ep == rest.c_str() + sp) {
                    curFmtps.emplace_back(static_cast<int>(pt), rest.substr(sp + 1));
                }
            }
        } else if (line.rfind("a=ssrc:", 0) == 0 && curMedia->ssrc == 0) {
            std::string rest = line.substr(7);
            size_t sp = rest.find(' ');
            std::string tok = (sp == std::string::npos) ? rest : rest.substr(0, sp);
            char* ep = nullptr;
            unsigned long ssrc = std::strtoul(tok.c_str(), &ep, 10);
            if (ep && *ep == '\0') curMedia->ssrc = static_cast<uint32_t>(ssrc);
        } else if (line.rfind("a=candidate:", 0) == 0) {
            IceCandidate cand;
            if (parseIceCandidateLine(line, cand)) {
                cand.sdpMid = curMedia->mid;
                cand.sdpMLineIndex = static_cast<int>(out.media.size()) - 1;
                out.candidates.push_back(std::move(cand));
            }
        }
    }
    finalizeCurMedia();

    out.valid = !out.remoteUfrag.empty() && !out.remotePwd.empty() && !out.media.empty();
    return out.valid;
}

std::string buildSdpAnswer(
    const ParsedSdpOffer& offer,
    const std::string& localUfrag,
    const std::string& localPwd,
    const std::string& localFingerprintColonHex,
    const std::string& localIp,
    uint16_t localUdpPort
) {
    std::ostringstream oss;
    oss << "v=0\r\n"
        << "o=- 5248334401 2 IN IP4 " << localIp << "\r\n"
        << "s=-\r\n"
        << "t=0 0\r\n";

    std::vector<std::string> acceptedMids;
    for (const auto& m : offer.media) {
        bool accept = (m.type == "video" && m.preferredPt >= 0) ||
                      (m.type == "audio" && m.preferredPt >= 0) ||
                      (m.type == "application");
        if (accept && !m.mid.empty()) acceptedMids.push_back(m.mid);
    }
    if (!acceptedMids.empty()) {
        oss << "a=group:BUNDLE";
        for (const auto& mid : acceptedMids) oss << " " << mid;
        oss << "\r\n";
    }
    oss << "a=msid-semantic: WMS\r\n";

    // Always act as DTLS client (`active`) unless remote explicitly insisted on `active`
    std::string localSetup = (offer.remoteSetup == "active") ? "passive" : "active";
    bool emittedCandidate = false;

    for (const auto& m : offer.media) {
        if (m.type == "video") {
            if (m.preferredPt < 0) {
                oss << "m=video 0 UDP/TLS/RTP/SAVPF 96\r\n"
                    << "c=IN IP4 0.0.0.0\r\n";
                if (!m.mid.empty()) oss << "a=mid:" << m.mid << "\r\n";
                continue;
            }
            oss << "m=video " << localUdpPort << " UDP/TLS/RTP/SAVPF " << m.preferredPt << "\r\n"
                << "c=IN IP4 " << localIp << "\r\n"
                << "a=rtcp:9 IN IP4 0.0.0.0\r\n"
                << "a=ice-ufrag:" << localUfrag << "\r\n"
                << "a=ice-pwd:" << localPwd << "\r\n"
                << "a=ice-options:trickle\r\n"
                << "a=fingerprint:sha-256 " << localFingerprintColonHex << "\r\n"
                << "a=setup:" << localSetup << "\r\n";
            if (!m.mid.empty()) oss << "a=mid:" << m.mid << "\r\n";
            oss << "a=recvonly\r\n"
                << "a=rtcp-mux\r\n"
                << "a=rtcp-rsize\r\n"
                << "a=rtpmap:" << m.preferredPt << " H264/90000\r\n";
            if (m.videoTimingId) {
                oss << "a=extmap:" << static_cast<unsigned>(m.videoTimingId) << "/recvonly " << kVideoTimingUri << "\r\n";
            }
            if (m.nack) oss << "a=rtcp-fb:" << m.preferredPt << " nack\r\n";
            oss << "a=rtcp-fb:" << m.preferredPt << " nack pli\r\n";
            if (!m.fmtpLine.empty()) {
                // Force Constrained Baseline Level 3.0 (42e01e) in SDP answer for PSP Media Engine HW compatibility!
                std::string ansFmtp = m.fmtpLine;
                size_t pPos = ansFmtp.find("profile-level-id=");
                if (pPos != std::string::npos && pPos + 17 + 6 <= ansFmtp.size()) {
                    ansFmtp.replace(pPos + 17, 6, "42e01e");
                }
                oss << "a=fmtp:" << m.preferredPt << " " << ansFmtp << "\r\n";
            } else {
                oss << "a=fmtp:" << m.preferredPt << " level-asymmetry-allowed=1;packetization-mode=1;profile-level-id=42e01e\r\n";
            }
            if (!emittedCandidate) {
                oss << "a=candidate:1 1 udp 2130706431 " << localIp << " " << localUdpPort << " typ host\r\n";
                emittedCandidate = true;
            }
        } else if (m.type == "audio") {
            if (m.preferredPt < 0) {
                oss << "m=audio 0 UDP/TLS/RTP/SAVPF 111\r\n"
                    << "c=IN IP4 0.0.0.0\r\n";
                if (!m.mid.empty()) oss << "a=mid:" << m.mid << "\r\n";
                continue;
            }
            oss << "m=audio " << localUdpPort << " UDP/TLS/RTP/SAVPF " << m.preferredPt << "\r\n"
                << "c=IN IP4 " << localIp << "\r\n"
                << "a=rtcp:9 IN IP4 0.0.0.0\r\n"
                << "a=ice-ufrag:" << localUfrag << "\r\n"
                << "a=ice-pwd:" << localPwd << "\r\n"
                << "a=ice-options:trickle\r\n"
                << "a=fingerprint:sha-256 " << localFingerprintColonHex << "\r\n"
                << "a=setup:" << localSetup << "\r\n";
            if (!m.mid.empty()) oss << "a=mid:" << m.mid << "\r\n";
            oss << "a=recvonly\r\n"
                << "a=rtcp-mux\r\n"
                << "a=rtpmap:" << m.preferredPt << " opus/48000/2\r\n";
            if (!m.fmtpLine.empty()) {
                oss << "a=fmtp:" << m.preferredPt << " " << m.fmtpLine << "\r\n";
            }
            if (!emittedCandidate) {
                oss << "a=candidate:1 1 udp 2130706431 " << localIp << " " << localUdpPort << " typ host\r\n";
                emittedCandidate = true;
            }
        } else if (m.type == "application") {
            oss << "m=application " << localUdpPort << " UDP/DTLS/SCTP webrtc-datachannel\r\n"
                << "c=IN IP4 " << localIp << "\r\n"
                << "a=ice-ufrag:" << localUfrag << "\r\n"
                << "a=ice-pwd:" << localPwd << "\r\n"
                << "a=ice-options:trickle\r\n"
                << "a=fingerprint:sha-256 " << localFingerprintColonHex << "\r\n"
                << "a=setup:" << localSetup << "\r\n";
            if (!m.mid.empty()) oss << "a=mid:" << m.mid << "\r\n";
            oss << "a=sctp-port:" << m.sctpPort << "\r\n"
                << "a=max-message-size:262144\r\n";
            if (!emittedCandidate) {
                oss << "a=candidate:1 1 udp 2130706431 " << localIp << " " << localUdpPort << " typ host\r\n";
                emittedCandidate = true;
            }
        }
    }
    return oss.str();
}

// ---- RFC 5389 / RFC 8445 STUN / ICE ----

static void appendStunAttr(std::vector<uint8_t>& pkt, uint16_t type, const uint8_t* val, size_t valLen) {
    appendBe16(pkt, type);
    appendBe16(pkt, static_cast<uint16_t>(valLen));
    pkt.insert(pkt.end(), val, val + valLen);
    while ((pkt.size() & 3u) != 0) pkt.push_back(0);
}

static void finalizeStunIntegrityAndFingerprint(std::vector<uint8_t>& pkt, const std::string& pwd) {
    // 1. MESSAGE-INTEGRITY (0x0008, 20 bytes) — header length MUST include MI attribute (24 bytes) before HMAC
    uint16_t lenWithMi = static_cast<uint16_t>((pkt.size() - 20) + 24);
    writeBe16(pkt.data() + 2, lenWithMi);
    auto mac = hmacSha1(
        reinterpret_cast<const uint8_t*>(pwd.data()), pwd.size(),
        pkt.data(), pkt.size()
    );
    appendStunAttr(pkt, 0x0008u, mac.data(), 20);

    // 2. FINGERPRINT (0x8028, 4 bytes) — header length MUST include FINGERPRINT (8 bytes) before CRC32
    uint16_t lenWithFp = static_cast<uint16_t>((pkt.size() - 20) + 8);
    writeBe16(pkt.data() + 2, lenWithFp);
    uint32_t fp = crc32Ieee(pkt.data(), pkt.size()) ^ 0x5354554Eu;
    uint8_t fpBe[4];
    writeBe32(fpBe, fp);
    appendStunAttr(pkt, 0x8028u, fpBe, 4);
}

std::vector<uint8_t> buildStunBindingRequest(
    const std::array<uint8_t, 12>& txId,
    const std::string& remoteUfrag,
    const std::string& localUfrag,
    const std::string& remotePwd,
    uint64_t tieBreaker,
    bool controlling,
    bool useCandidate
) {
    std::vector<uint8_t> pkt;
    pkt.reserve(128);
    appendBe16(pkt, 0x0001u); // Binding Request
    appendBe16(pkt, 0);       // Length placeholder
    appendBe32(pkt, 0x2112A442u);
    pkt.insert(pkt.end(), txId.begin(), txId.end());

    std::string uname = remoteUfrag + ":" + localUfrag;
    appendStunAttr(pkt, 0x0006u, reinterpret_cast<const uint8_t*>(uname.data()), uname.size());

    uint8_t prioBe[4];
    writeBe32(prioBe, 1853824767u);
    appendStunAttr(pkt, 0x0024u, prioBe, 4);

    uint8_t tieBe[8];
    writeBe64(tieBe, tieBreaker);
    appendStunAttr(pkt, controlling ? 0x802Au : 0x8029u, tieBe, 8);

    if (useCandidate && controlling) {
        appendStunAttr(pkt, 0x0025u, nullptr, 0);
    }

    finalizeStunIntegrityAndFingerprint(pkt, remotePwd);
    return pkt;
}

std::vector<uint8_t> buildStunBindingResponse(
    const std::array<uint8_t, 12>& txId,
    uint32_t peerIpv4HostOrder,
    uint16_t peerPortHostOrder,
    const std::string& localPwd
) {
    std::vector<uint8_t> pkt;
    pkt.reserve(96);
    appendBe16(pkt, 0x0101u); // Binding Success Response
    appendBe16(pkt, 0);
    appendBe32(pkt, 0x2112A442u);
    pkt.insert(pkt.end(), txId.begin(), txId.end());

    uint8_t xaddr[8];
    xaddr[0] = 0x00;
    xaddr[1] = 0x01; // IPv4
    writeBe16(xaddr + 2, static_cast<uint16_t>(peerPortHostOrder ^ 0x2112u));
    writeBe32(xaddr + 4, peerIpv4HostOrder ^ 0x2112A442u);
    appendStunAttr(pkt, 0x0020u, xaddr, 8);

    finalizeStunIntegrityAndFingerprint(pkt, localPwd);
    return pkt;
}

ParsedStunPacket parseStunPacket(const uint8_t* data, size_t len) {
    ParsedStunPacket out;
    if (!data || len < 20) return out;
    if ((data[0] & 0xC0u) != 0) return out;
    if (readBe32(data + 4) != 0x2112A442u) return out;

    uint16_t msgType = readBe16(data);
    uint16_t msgLen = readBe16(data + 2);
    if (20u + msgLen > len) return out;

    std::memcpy(out.txId.data(), data + 8, 12);
    if (msgType == 0x0001u) out.type = StunPacketType::BindingRequest;
    else if (msgType == 0x0101u) out.type = StunPacketType::BindingSuccessResponse;
    else if (msgType == 0x0111u) out.type = StunPacketType::BindingErrorResponse;
    else out.type = StunPacketType::Other;

    size_t pos = 20;
    size_t end = 20u + msgLen;
    while (pos + 4 <= end) {
        uint16_t attrType = readBe16(data + pos);
        uint16_t attrLen = readBe16(data + pos + 2);
        pos += 4;
        if (pos + attrLen > end) break;
        if (attrType == 0x0006u) {
            out.username.assign(reinterpret_cast<const char*>(data + pos), attrLen);
        } else if (attrType == 0x0009u && attrLen >= 4) {
            // RFC 5389 §15.6 ERROR-CODE: class (bits 0..2 of byte 2) * 100 + number (byte 3)
            int errClass = data[pos + 2] & 0x07u;
            int errNum = data[pos + 3];
            out.errorCode = errClass * 100 + errNum;
        } else if (attrType == 0x0020u && attrLen >= 8 && data[pos + 1] == 0x01) {
            out.hasXorMapped = true;
            out.mappedPort = static_cast<uint16_t>(readBe16(data + pos + 2) ^ 0x2112u);
            out.mappedIpv4Be = readBe32(data + pos + 4) ^ 0x2112A442u;
        }
        pos += (attrLen + 3u) & ~3u;
    }
    return out;
}

int videoPacketizationMs(const uint8_t* header, size_t headerLen, uint8_t extensionId) {
    if (!extensionId || headerLen < 16 || !(header[0] & 0x10)) return -1;
    size_t pos = 12 + (header[0] & 15u) * 4;
    // Only negotiate RFC 8285 one-byte IDs. Skip CSRCs and padding.
    if (pos + 4 > headerLen || readBe16(header + pos) != 0xbede) return -1;
    const size_t end = pos + 4 + readBe16(header + pos + 2) * 4u;
    if (end > headerLen) return -1;
    pos += 4;
    while (pos < end) {
        const uint8_t tag = header[pos++];
        if (!tag) continue;
        const size_t len = (tag & 15u) + 1;
        if ((tag >> 4) == 15 || len > end - pos) break;
        if ((tag >> 4) == extensionId) {
            // Flags followed by encode start, finish and packetization deltas.
            if (len != 13 || header[pos] == 0xff) return -1;
            return readBe16(header + pos + 5);
        }
        pos += len;
    }
    return -1;
}

// ---- RFC 3711 SRTP / SRTCP (AES_CM_128_HMAC_SHA1_80) ----

void SrtpContext::aes128CtrCrypt(const uint8_t key[16], const uint8_t iv[16], uint8_t* data, size_t len) {
    uint8_t rk[176];
    aes128KeyExpand(key, rk);
    uint8_t ctr[16];
    std::memcpy(ctr, iv, 16);
    uint8_t stream[16];

    size_t pos = 0;
    while (pos < len) {
        aes128EncryptBlock(rk, ctr, stream);
        size_t take = std::min<size_t>(16, len - pos);
        for (size_t i = 0; i < take; ++i) {
            data[pos + i] ^= stream[i];
        }
        pos += take;
        // Increment 128-bit big-endian counter
        for (int b = 15; b >= 0; --b) {
            if (++ctr[b] != 0) break;
        }
    }
}

void SrtpContext::deriveKey(const uint8_t masterKey[16], const uint8_t masterSalt[14], uint8_t label, uint8_t* out, size_t outLen) {
    // RFC 3711 §4.3.1: x = (label << 48) XOR master_salt (key_derivation_rate = 0 => r = 0)
    uint8_t iv[16]{};
    std::memcpy(iv, masterSalt, 14);
    iv[7] ^= label;
    std::memset(out, 0, outLen);
    aes128CtrCrypt(masterKey, iv, out, outLen);
}

void SrtpContext::aes128CtrCryptPreExpanded(bool forRtcp, const uint8_t iv[16], uint8_t* data, size_t len) {
    uint8_t ctr[16];
    std::memcpy(ctr, iv, 16);
    uint8_t stream[16];

#ifdef __PSP__
    mbedtls_aes_context* ctx = forRtcp ? &rtcpAesCtx_ : &rtpAesCtx_;
    size_t ncOff = 0;
    mbedtls_aes_crypt_ctr(ctx, len, &ncOff, ctr, stream, data, data);
#else
    size_t pos = 0;
    const uint8_t* rk = forRtcp ? rtcpRoundKeys_ : rtpRoundKeys_;
    while (pos < len) {
        aes128EncryptBlock(rk, ctr, stream);
        size_t take = std::min<size_t>(16, len - pos);
        for (size_t i = 0; i < take; ++i) data[pos + i] ^= stream[i];
        pos += take;
        if (++ctr[15] == 0) {
            for (int b = 14; b >= 0; --b) {
                if (++ctr[b] != 0) break;
            }
        }
    }
#endif
}

bool SrtpContext::init(const uint8_t masterKey[16], const uint8_t masterSalt[14]) {
    deriveKey(masterKey, masterSalt, 0x00, rtpEncKey_, 16);
    deriveKey(masterKey, masterSalt, 0x01, rtpAuthKey_, 20);
    deriveKey(masterKey, masterSalt, 0x02, rtpSalt_, 14);
    deriveKey(masterKey, masterSalt, 0x03, rtcpEncKey_, 16);
    deriveKey(masterKey, masterSalt, 0x04, rtcpAuthKey_, 20);
    deriveKey(masterKey, masterSalt, 0x05, rtcpSalt_, 14);
#ifdef __PSP__
    mbedtls_aes_init(&rtpAesCtx_);
    mbedtls_aes_setkey_enc(&rtpAesCtx_, rtpEncKey_, 128);
    mbedtls_aes_init(&rtcpAesCtx_);
    mbedtls_aes_setkey_enc(&rtcpAesCtx_, rtcpEncKey_, 128);
#else
    aes128KeyExpand(rtpEncKey_, rtpRoundKeys_);
    aes128KeyExpand(rtcpEncKey_, rtcpRoundKeys_);
#endif
    srtcpIndex_ = 0;
    ssrcStates_.clear();
    ready_ = true;
    return true;
}

SrtpContext::SsrcState& SrtpContext::stateForSsrc(uint32_t ssrc) {
    for (auto& s : ssrcStates_) {
        if (s.ssrc == ssrc) return s;
    }
    ssrcStates_.push_back(SsrcState{ssrc, 0, 0, false});
    return ssrcStates_.back();
}

std::vector<uint8_t> SrtpContext::protectRtp(const uint8_t* rtpPlain, size_t len) {
    if (!ready_ || !rtpPlain || len < 12) return {};
    if ((rtpPlain[0] >> 6) != 2) return {};

    bool hasExt = (rtpPlain[0] & 0x10u) != 0;
    uint8_t cc = rtpPlain[0] & 0x0Fu;
    size_t hdrLen = 12u + static_cast<size_t>(cc) * 4u;
    if (hdrLen > len) return {};
    if (hasExt) {
        if (hdrLen + 4 > len) return {};
        uint16_t extWords = readBe16(rtpPlain + hdrLen + 2);
        hdrLen += 4u + static_cast<size_t>(extWords) * 4u;
        if (hdrLen > len) return {};
    }

    uint16_t seq = readBe16(rtpPlain + 2);
    uint32_t ssrc = readBe32(rtpPlain + 8);
    SsrcState& st = stateForSsrc(ssrc);
    uint32_t v = st.roc;
    if (!st.initialized) {
        st.maxSeq = seq;
        st.roc = 0;
        st.initialized = true;
        v = 0;
    } else {
        int32_t diff = static_cast<int32_t>(seq) - static_cast<int32_t>(st.maxSeq);
        if (diff > 32768) {
            v = (st.roc > 0) ? (st.roc - 1) : 0;
        } else if (diff < -32768) {
            v = st.roc + 1;
            st.roc = v;
            st.maxSeq = seq;
        } else if (seq > st.maxSeq) {
            st.maxSeq = seq;
        }
    }

    std::vector<uint8_t> out(rtpPlain, rtpPlain + len);
    uint64_t pktIndex = (static_cast<uint64_t>(v) << 16) | seq;
    uint8_t iv[16]{};
    std::memcpy(iv, rtpSalt_, 14);
    iv[4]  ^= static_cast<uint8_t>((ssrc >> 24) & 0xFF);
    iv[5]  ^= static_cast<uint8_t>((ssrc >> 16) & 0xFF);
    iv[6]  ^= static_cast<uint8_t>((ssrc >> 8) & 0xFF);
    iv[7]  ^= static_cast<uint8_t>(ssrc & 0xFF);
    iv[8]  ^= static_cast<uint8_t>((pktIndex >> 40) & 0xFF);
    iv[9]  ^= static_cast<uint8_t>((pktIndex >> 32) & 0xFF);
    iv[10] ^= static_cast<uint8_t>((pktIndex >> 24) & 0xFF);
    iv[11] ^= static_cast<uint8_t>((pktIndex >> 16) & 0xFF);
    iv[12] ^= static_cast<uint8_t>((pktIndex >> 8) & 0xFF);
    iv[13] ^= static_cast<uint8_t>(pktIndex & 0xFF);

    if (len > hdrLen) {
        aes128CtrCryptPreExpanded(false, iv, out.data() + hdrLen, len - hdrLen);
    }

    uint8_t kPad[64]{};
    std::memcpy(kPad, rtpAuthKey_, 20);
    uint8_t ipad[64], opad[64];
    for (int i = 0; i < 64; ++i) {
        ipad[i] = kPad[i] ^ 0x36u;
        opad[i] = kPad[i] ^ 0x5Cu;
    }
    uint8_t rocBe[4] = {
        static_cast<uint8_t>((v >> 24) & 0xFF),
        static_cast<uint8_t>((v >> 16) & 0xFF),
        static_cast<uint8_t>((v >> 8) & 0xFF),
        static_cast<uint8_t>(v & 0xFF)
    };
    Sha1Ctx inner;
    inner.update(ipad, 64);
    inner.update(out.data(), out.size());
    inner.update(rocBe, 4);
    auto innerHash = inner.finish();

    Sha1Ctx outer;
    outer.update(opad, 64);
    outer.update(innerHash.data(), 20);
    auto tag = outer.finish();
    out.insert(out.end(), tag.begin(), tag.begin() + 10);
    return out;
}

bool SrtpContext::unprotectRtp(uint8_t* packet, size_t len, RtpHeaderInfo& outInfo) {
    outInfo = RtpHeaderInfo{};
    if (!ready_ || !packet || len < 12 + 10) return false;
    if ((packet[0] >> 6) != 2) return false; // RTP version 2

    const size_t authLen = 10; // HMAC-SHA1-80
    size_t rtpLen = len - authLen;

    bool hasPadding = (packet[0] & 0x20u) != 0;
    bool hasExt = (packet[0] & 0x10u) != 0;
    uint8_t cc = packet[0] & 0x0Fu;

    size_t hdrLen = 12u + static_cast<size_t>(cc) * 4u;
    if (hdrLen > rtpLen) return false;
    if (hasExt) {
        if (hdrLen + 4 > rtpLen) return false;
        uint16_t extWords = readBe16(packet + hdrLen + 2);
        hdrLen += 4u + static_cast<size_t>(extWords) * 4u;
        if (hdrLen > rtpLen) return false;
    }

    uint16_t seq = readBe16(packet + 2);
    uint32_t ts = readBe32(packet + 4);
    uint32_t ssrc = readBe32(packet + 8);

    // Look up SSRC state READ-ONLY before HMAC verification so spoofed/unauthenticated UDP packets
    // can never grow ssrcStates_ or corrupt ROC!
    SsrcState* existingSt = nullptr;
    for (auto& s : ssrcStates_) {
        if (s.ssrc == ssrc) { existingSt = &s; break; }
    }
    SsrcState defaultSt{ssrc, 0, 0, false};
    const SsrcState& stRead = existingSt ? *existingSt : defaultSt;

    uint32_t v = stRead.roc;
    uint32_t nextRoc = stRead.roc;
    uint16_t nextMaxSeq = stRead.maxSeq;
    if (!stRead.initialized) {
        nextMaxSeq = seq;
        nextRoc = 0;
        v = 0;
    } else {
        int32_t diff = static_cast<int32_t>(seq) - static_cast<int32_t>(stRead.maxSeq);
        if (diff > 32768) {
            v = (stRead.roc > 0) ? (stRead.roc - 1) : 0;
        } else if (diff < -32768) {
            v = stRead.roc + 1;
            nextRoc = v;
            nextMaxSeq = seq;
        } else if (seq > stRead.maxSeq) {
            nextMaxSeq = seq;
        }
    }

    // RFC 3711 §4.2: Verify HMAC-SHA1-80 over (RTP packet || be32(ROC)) BEFORE inserting/committing state!
    {
        uint8_t kPad[64]{};
        std::memcpy(kPad, rtpAuthKey_, 20);
        uint8_t ipad[64], opad[64];
        for (int i = 0; i < 64; ++i) {
            ipad[i] = kPad[i] ^ 0x36u;
            opad[i] = kPad[i] ^ 0x5Cu;
        }
        uint8_t rocBe[4] = {
            static_cast<uint8_t>((v >> 24) & 0xFF),
            static_cast<uint8_t>((v >> 16) & 0xFF),
            static_cast<uint8_t>((v >> 8) & 0xFF),
            static_cast<uint8_t>(v & 0xFF)
        };
        Sha1Ctx inner;
        inner.update(ipad, 64);
        inner.update(packet, rtpLen);
        inner.update(rocBe, 4);
        auto innerHash = inner.finish();

        Sha1Ctx outer;
        outer.update(opad, 64);
        outer.update(innerHash.data(), 20);
        auto expectedTag = outer.finish();

        uint8_t diffBits = 0;
        const uint8_t* pktTag = packet + rtpLen;
        for (size_t i = 0; i < authLen; ++i) {
            diffBits |= static_cast<uint8_t>(expectedTag[i] ^ pktTag[i]);
        }
        if (diffBits != 0) {
            return false;
        }
    }

    if (existingSt) {
        existingSt->roc = nextRoc;
        existingSt->maxSeq = nextMaxSeq;
        existingSt->initialized = true;
    } else {
        if (ssrcStates_.size() >= 16) {
            ssrcStates_.erase(ssrcStates_.begin());
        }
        ssrcStates_.push_back(SsrcState{ssrc, nextRoc, nextMaxSeq, true});
    }

    // Build RFC 3711 §4.1.1 AES-CM IV: (salting_key << 16) XOR (SSRC << 64) XOR (i << 16)
    uint64_t pktIndex = (static_cast<uint64_t>(v) << 16) | seq;
    uint8_t iv[16]{};
    std::memcpy(iv, rtpSalt_, 14);
    iv[4]  ^= static_cast<uint8_t>((ssrc >> 24) & 0xFF);
    iv[5]  ^= static_cast<uint8_t>((ssrc >> 16) & 0xFF);
    iv[6]  ^= static_cast<uint8_t>((ssrc >> 8) & 0xFF);
    iv[7]  ^= static_cast<uint8_t>(ssrc & 0xFF);
    iv[8]  ^= static_cast<uint8_t>((pktIndex >> 40) & 0xFF);
    iv[9]  ^= static_cast<uint8_t>((pktIndex >> 32) & 0xFF);
    iv[10] ^= static_cast<uint8_t>((pktIndex >> 24) & 0xFF);
    iv[11] ^= static_cast<uint8_t>((pktIndex >> 16) & 0xFF);
    iv[12] ^= static_cast<uint8_t>((pktIndex >> 8) & 0xFF);
    iv[13] ^= static_cast<uint8_t>(pktIndex & 0xFF);

    size_t payLen = rtpLen - hdrLen;
    if (payLen > 0) {
        aes128CtrCryptPreExpanded(false, iv, packet + hdrLen, payLen);
    }

    if (hasPadding && payLen > 0) {
        uint8_t padBytes = packet[hdrLen + payLen - 1];
        if (padBytes > payLen) return false;
        payLen -= padBytes;
    }

    outInfo.valid = true;
    outInfo.marker = (packet[1] & 0x80u) != 0;
    outInfo.payloadType = packet[1] & 0x7Fu;
    outInfo.seq = seq;
    outInfo.timestamp = ts;
    outInfo.ssrc = ssrc;
    outInfo.headerLen = hdrLen;
    outInfo.payloadLen = payLen;
    return true;
}

std::vector<uint8_t> SrtpContext::protectRtcp(const uint8_t* rtcpPlain, size_t len) {
    if (!ready_ || !rtcpPlain || len < 8) return {};
    std::vector<uint8_t> out(rtcpPlain, rtcpPlain + len);
    uint32_t ssrc = readBe32(out.data() + 4);
    uint32_t idx = (++srtcpIndex_) & 0x7FFFFFFFu;

    // RFC 3711 §3.4 SRTCP IV: (rtcpSalt << 16) XOR (SSRC << 64) XOR (idx << 16)
    uint8_t iv[16]{};
    std::memcpy(iv, rtcpSalt_, 14);
    iv[4]  ^= static_cast<uint8_t>((ssrc >> 24) & 0xFF);
    iv[5]  ^= static_cast<uint8_t>((ssrc >> 16) & 0xFF);
    iv[6]  ^= static_cast<uint8_t>((ssrc >> 8) & 0xFF);
    iv[7]  ^= static_cast<uint8_t>(ssrc & 0xFF);
    iv[10] ^= static_cast<uint8_t>((idx >> 24) & 0xFF);
    iv[11] ^= static_cast<uint8_t>((idx >> 16) & 0xFF);
    iv[12] ^= static_cast<uint8_t>((idx >> 8) & 0xFF);
    iv[13] ^= static_cast<uint8_t>(idx & 0xFF);

    if (out.size() > 8) {
        aes128CtrCryptPreExpanded(true, iv, out.data() + 8, out.size() - 8);
    }
    appendBe32(out, 0x80000000u | idx); // E-flag=1 + 31-bit SRTCP index
    auto tag = hmacSha1(rtcpAuthKey_, 20, out.data(), out.size());
    out.insert(out.end(), tag.begin(), tag.begin() + 10);
    return out;
}

std::vector<uint8_t> buildRtcpPli(uint32_t senderSsrc, uint32_t mediaSsrc) {
    // RFC 4585 §6.3.1: V=2, P=0, FMT=1, PT=206, length=2 (12 bytes total)
    std::vector<uint8_t> pkt(12, 0);
    pkt[0] = 0x81u;
    pkt[1] = 206u;
    writeBe16(pkt.data() + 2, 2);
    writeBe32(pkt.data() + 4, senderSsrc);
    writeBe32(pkt.data() + 8, mediaSsrc);
    return pkt;
}

std::vector<uint8_t> buildRtcpNack(uint32_t senderSsrc, uint32_t mediaSsrc, uint16_t pid, uint16_t mask) {
    // RFC 4585: PID names the first missing packet; BLP covers the following 16.
    std::vector<uint8_t> pkt(16);
    pkt[0] = 0x81;
    pkt[1] = 205;
    writeBe16(pkt.data() + 2, 3);
    writeBe32(pkt.data() + 4, senderSsrc);
    writeBe32(pkt.data() + 8, mediaSsrc);
    writeBe16(pkt.data() + 12, pid);
    writeBe16(pkt.data() + 14, mask);
    return pkt;
}

std::vector<uint8_t> buildRtcpReceiverReport(uint32_t senderSsrc, uint32_t mediaSsrc, uint32_t extHighestSeq) {
    // RFC 3550 §6.4.2: V=2, RC=1, PT=201, length=7 (32 bytes total)
    std::vector<uint8_t> pkt(32, 0);
    pkt[0] = 0x81u;
    pkt[1] = 201u;
    writeBe16(pkt.data() + 2, 7);
    writeBe32(pkt.data() + 4, senderSsrc);
    writeBe32(pkt.data() + 8, mediaSsrc);
    writeBe32(pkt.data() + 16, extHighestSeq);
    return pkt;
}

// ---- H.264 SPS Exp-Golomb Dimension Parser (ITU-T H.264 §7.3.2.1.1) ----

namespace {

struct BitReader {
    const uint8_t* data;
    size_t len;
    size_t bitPos = 0;
    bool overflow = false;

    bool ok(size_t n = 1) const { return !overflow && bitPos + n <= len * 8; }
    uint32_t readBit() {
        if (bitPos >= len * 8) {
            overflow = true;
            return 0;
        }
        uint32_t b = (data[bitPos >> 3] >> (7 - (bitPos & 7))) & 1u;
        ++bitPos;
        return b;
    }
    uint32_t readBits(size_t n) {
        uint32_t v = 0;
        for (size_t i = 0; i < n; ++i) v = (v << 1) | readBit();
        return v;
    }
    uint32_t readUe() {
        size_t zeros = 0;
        while (readBit() == 0) {
            if (overflow) return 0;
            if (++zeros >= 31) {
                overflow = true;
                return 0;
            }
        }
        uint32_t suffix = zeros > 0 ? readBits(zeros) : 0;
        if (overflow) return 0;
        return ((1u << zeros) - 1u) + suffix;
    }
    int32_t readSe() {
        uint32_t v = readUe();
        if (overflow) return 0;
        return (v & 1u) ? static_cast<int32_t>((v + 1u) >> 1) : -static_cast<int32_t>(v >> 1);
    }
};

} // namespace

bool parseH264SpsDimensions(const uint8_t* nalu, size_t len, int& outWidth, int& outHeight, uint32_t* refs) {
    if (!nalu || len < 5) return false;
    size_t off = 0;
    if (len >= 4 && nalu[0] == 0 && nalu[1] == 0 && nalu[2] == 0 && nalu[3] == 1) off = 4;
    else if (len >= 3 && nalu[0] == 0 && nalu[1] == 0 && nalu[2] == 1) off = 3;
    if (off >= len || (nalu[off] & 0x1Fu) != 7) return false;

    // Remove emulation prevention bytes (00 00 03 -> 00 00) into RBSP
    std::vector<uint8_t> rbsp;
    rbsp.reserve(len - off);
    int zeros = 0;
    for (size_t i = off + 1; i < len; ++i) {
        uint8_t b = nalu[i];
        if (zeros == 2 && b == 0x03) {
            zeros = 0;
            continue;
        }
        rbsp.push_back(b);
        zeros = (b == 0) ? (zeros + 1) : 0;
    }
    if (rbsp.size() < 4) return false;

    BitReader br{rbsp.data(), rbsp.size(), 0, false};
    uint32_t profileIdc = br.readBits(8);
    br.readBits(8); // constraint flags
    br.readBits(8); // level_idc
    br.readUe();    // seq_parameter_set_id

    uint32_t chromaFormatIdc = 1;
    if (profileIdc == 100 || profileIdc == 110 || profileIdc == 122 || profileIdc == 244 ||
        profileIdc == 44  || profileIdc == 83  || profileIdc == 86  || profileIdc == 118 ||
        profileIdc == 128 || profileIdc == 138 || profileIdc == 139 || profileIdc == 134) {
        chromaFormatIdc = br.readUe();
        if (chromaFormatIdc > 3) return false;
        if (chromaFormatIdc == 3) br.readBit(); // separate_colour_plane_flag
        br.readUe(); // bit_depth_luma_minus8
        br.readUe(); // bit_depth_chroma_minus8
        br.readBit(); // qpprime_y_zero_transform_bypass_flag
        if (br.readBit()) { // seq_scaling_matrix_present_flag
            int count = (chromaFormatIdc != 3) ? 8 : 12;
            for (int i = 0; i < count && !br.overflow; ++i) {
                if (br.readBit()) {
                    int sz = (i < 6) ? 16 : 64;
                    uint32_t lastScale = 8, nextScale = 8;
                    for (int j = 0; j < sz && !br.overflow; ++j) {
                        if (nextScale != 0) {
                            int32_t delta = br.readSe();
                            nextScale = (lastScale + static_cast<uint32_t>(delta)) & 0xFFu;
                        }
                        lastScale = (nextScale == 0) ? lastScale : nextScale;
                    }
                }
            }
        }
    }

    br.readUe(); // log2_max_frame_num_minus4
    uint32_t pocType = br.readUe();
    if (pocType == 0) {
        br.readUe();
    } else if (pocType == 1) {
        br.readBit();
        br.readSe();
        br.readSe();
        uint32_t nRef = br.readUe();
        if (nRef > 256) return false;
        for (uint32_t i = 0; i < nRef && !br.overflow; ++i) br.readSe();
    }
    uint32_t maxRefs = br.readUe();
    br.readBit(); // gaps_in_frame_num_value_allowed_flag

    uint32_t picWMinus1 = br.readUe();
    uint32_t picHMinus1 = br.readUe();
    uint32_t frameMbsOnly = br.readBit();
    if (!frameMbsOnly) br.readBit(); // mb_adaptive_frame_field_flag
    br.readBit(); // direct_8x8_inference_flag

    uint32_t cropL = 0, cropR = 0, cropT = 0, cropB = 0;
    if (br.readBit()) { // frame_cropping_flag
        cropL = br.readUe();
        cropR = br.readUe();
        cropT = br.readUe();
        cropB = br.readUe();
    }
    if (br.overflow) return false;
    if (picWMinus1 > 255u || picHMinus1 > 255u ||
        cropL > 4096u || cropR > 4096u || cropT > 4096u || cropB > 4096u) {
        return false;
    }

    uint32_t picWInMbs = picWMinus1 + 1u;
    uint32_t picHInMapUnits = picHMinus1 + 1u;
    int subW = (chromaFormatIdc == 1 || chromaFormatIdc == 2) ? 2 : 1;
    int subH = (chromaFormatIdc == 1) ? 2 : 1;
    int cropUnitX = (chromaFormatIdc == 0) ? 1 : subW;
    int cropUnitY = (chromaFormatIdc == 0) ? (2 - static_cast<int>(frameMbsOnly)) : (subH * (2 - static_cast<int>(frameMbsOnly)));

    int w = static_cast<int>(picWInMbs * 16u) - static_cast<int>(cropL + cropR) * cropUnitX;
    int h = static_cast<int>(picHInMapUnits * 16u * (2u - frameMbsOnly)) - static_cast<int>(cropT + cropB) * cropUnitY;
    if (w < 64 || h < 64 || w > 4096 || h > 4096) return false;
    outWidth = w;
    outHeight = h;
    if (refs) *refs = maxRefs;
    return true;
}

namespace {

struct BitWriter {
    std::vector<uint8_t> bytes;
    uint8_t cur = 0;
    int bitCount = 0;

    void writeBit(uint32_t b) {
        cur = static_cast<uint8_t>((cur << 1) | (b & 1u));
        if (++bitCount == 8) {
            bytes.push_back(cur);
            cur = 0;
            bitCount = 0;
        }
    }

    void writeBits(uint32_t val, int n) {
        for (int i = n - 1; i >= 0; --i) {
            writeBit((val >> i) & 1u);
        }
    }

    void writeUe(uint32_t v) {
        uint32_t x = v + 1u;
        int n = 0;
        for (uint32_t t = x; t > 1u; t >>= 1) ++n;
        for (int i = 0; i < n; ++i) writeBit(0u);
        for (int i = n; i >= 0; --i) writeBit((x >> i) & 1u);
    }

    void flushRbspTrailing() {
        writeBit(1u); // rbsp_stop_one_bit
        while (bitCount != 0) writeBit(0u);
    }
};

void unescapeNaluToRbsp(const uint8_t* payload, size_t len, std::vector<uint8_t>& rbsp) {
    rbsp.clear();
    rbsp.reserve(len);
    int zeros = 0;
    for (size_t i = 0; i < len; ++i) {
        uint8_t b = payload[i];
        if (zeros == 2 && b == 0x03) {
            zeros = 0;
            continue;
        }
        rbsp.push_back(b);
        zeros = (b == 0) ? (zeros + 1) : 0;
    }
}

void escapeRbspToAnnexB(uint8_t nalHeader, const std::vector<uint8_t>& rbsp, std::vector<uint8_t>& out) {
    out.clear();
    out.reserve(5 + rbsp.size() + 8);
    out.push_back(0x00);
    out.push_back(0x00);
    out.push_back(0x00);
    out.push_back(0x01);
    out.push_back(nalHeader);
    int zeros = 0;
    for (uint8_t b : rbsp) {
        if (zeros == 2 && b <= 0x03) {
            out.push_back(0x03);
            zeros = 0;
        }
        out.push_back(b);
        zeros = (b == 0) ? (zeros + 1) : 0;
    }
}

size_t findRbspStopBitPos(const std::vector<uint8_t>& rbsp) {
    if (rbsp.empty()) return 0;
    for (int i = static_cast<int>(rbsp.size()) - 1; i >= 0; --i) {
        if (rbsp[static_cast<size_t>(i)] != 0) {
            for (int b = 0; b < 8; ++b) {
                if ((rbsp[static_cast<size_t>(i)] >> b) & 1u) {
                    return static_cast<size_t>(i) * 8u + static_cast<size_t>(7 - b);
                }
            }
        }
    }
    return 0;
}

} // namespace

bool rewriteH264SpsForPsp(const uint8_t* nalu, size_t len, std::vector<uint8_t>& outAnnexBNalu) {
    if (!nalu || len < 5) return false;
    size_t off = 0;
    if (len >= 4 && nalu[0] == 0 && nalu[1] == 0 && nalu[2] == 0 && nalu[3] == 1) off = 4;
    else if (len >= 3 && nalu[0] == 0 && nalu[1] == 0 && nalu[2] == 1) off = 3;
    if (off >= len || (nalu[off] & 0x1Fu) != 7) return false;

    uint8_t nalHdr = nalu[off];
    std::vector<uint8_t> rbsp;
    unescapeNaluToRbsp(nalu + off + 1, len - (off + 1), rbsp);
    if (rbsp.size() < 4) return false;

    BitReader br{rbsp.data(), rbsp.size(), 0, false};
    uint32_t profileIdc = br.readBits(8);
    uint32_t constraints = br.readBits(8);
    uint32_t levelIdc = br.readBits(8);
    size_t spsIdStartBit = br.bitPos;
    br.readUe(); // seq_parameter_set_id
    size_t spsIdEndBit = br.bitPos;

    bool isHighProfile = (profileIdc == 100 || profileIdc == 110 || profileIdc == 122 || profileIdc == 244 ||
                          profileIdc == 44  || profileIdc == 83  || profileIdc == 86  || profileIdc == 118 ||
                          profileIdc == 128 || profileIdc == 138 || profileIdc == 139 || profileIdc == 134);

    if (isHighProfile) {
        uint32_t chromaFmt = br.readUe();
        if (chromaFmt != 1) return false; // PSP Media Engine is 4:2:0 only
        uint32_t bdLuma = br.readUe();
        uint32_t bdChroma = br.readUe();
        uint32_t qpBypass = br.readBit();
        uint32_t scalingPresent = br.readBit();
        if (br.overflow || bdLuma != 0 || bdChroma != 0 || qpBypass != 0) return false;
        if (scalingPresent) {
            for (int i = 0; i < 8 && !br.overflow; ++i) {
                if (br.readBit()) {
                    int sz = (i < 6) ? 16 : 64;
                    uint32_t lastScale = 8, nextScale = 8;
                    for (int j = 0; j < sz && !br.overflow; ++j) {
                        if (nextScale != 0) {
                            int32_t d = br.readSe();
                            nextScale = (lastScale + static_cast<uint32_t>(d)) & 0xFFu;
                        }
                        lastScale = (nextScale == 0) ? lastScale : nextScale;
                    }
                }
            }
        }
    }
    if (br.overflow) return false;
    size_t afterHighExtBit = br.bitPos;

    // Keep frame_num and POC widths unchanged: the slices still use them.
    br.readUe(); // log2_max_frame_num_minus4
    uint32_t pocType = br.readUe();
    if (pocType == 0) {
        br.readUe(); // log2_max_pic_order_cnt_lsb_minus4
    } else if (pocType == 1) {
        br.readBit();
        br.readSe();
        br.readSe();
        uint32_t nRef = br.readUe();
        if (nRef > 256) return false;
        for (uint32_t i = 0; i < nRef && !br.overflow; ++i) br.readSe();
    }
    size_t beforeMaxRefBit = br.bitPos;
    uint32_t maxNumRefFrames = br.readUe();
    size_t afterMaxRefBit = br.bitPos;

    // Parse through geometry/cropping to locate vui_parameters_present_flag so we can drop max_dec_frame_buffering > 3
    br.readBit(); // gaps_in_frame_num_value_allowed_flag
    br.readUe();  // pic_width_in_mbs_minus1
    br.readUe();  // pic_height_in_map_units_minus1
    uint32_t frameMbsOnly = br.readBit();
    if (!frameMbsOnly) br.readBit();
    br.readBit(); // direct_8x8_inference_flag
    if (br.readBit()) { // frame_cropping_flag
        br.readUe(); br.readUe(); br.readUe(); br.readUe();
    }
    size_t vuiFlagBit = br.bitPos;
    if (br.overflow || vuiFlagBit > rbsp.size() * 8u) return false;

    // Pixelflux x264 reserves extra DPB slots for loss recovery but searches one
    // reference. This does not convert multi-reference slices or change entropy coding.
    uint32_t outProfile = isHighProfile ? 77u : profileIdc;
    uint32_t outConstraint = isHighProfile ? 0x40u : constraints;
    uint32_t outLevel = (levelIdc > 30u) ? 30u : levelIdc;
    uint32_t outMaxRef = (profileIdc == 66 && maxNumRefFrames > 3u) ? 1u : maxNumRefFrames;

    auto copyBits = [&](BitWriter& dst, size_t fromBit, size_t toBit) {
        for (size_t bit = fromBit; bit < toBit; ++bit) {
            dst.writeBit((rbsp[bit >> 3] >> (7 - (bit & 7))) & 1u);
        }
    };

    BitWriter bw;
    bw.writeBits(outProfile, 8);
    bw.writeBits(outConstraint, 8);
    bw.writeBits(outLevel, 8);
    copyBits(bw, spsIdStartBit, spsIdEndBit);
    copyBits(bw, afterHighExtBit, beforeMaxRefBit);
    bw.writeUe(outMaxRef);
    copyBits(bw, afterMaxRefBit, vuiFlagBit);
    bw.writeBit(0u); // vui_parameters_present_flag = 0 (strips max_dec_frame_buffering = 8!)
    bw.flushRbspTrailing();

    escapeRbspToAnnexB(nalHdr, bw.bytes, outAnnexBNalu);
    return true;
}

bool parseH264Pps(const uint8_t* nalu, size_t len, bool& cabac, bool& transform8x8) {
    if (!nalu || len < 3) return false;
    size_t off = 0;
    if (len >= 4 && nalu[0] == 0 && nalu[1] == 0 && nalu[2] == 0 && nalu[3] == 1) off = 4;
    else if (len >= 3 && nalu[0] == 0 && nalu[1] == 0 && nalu[2] == 1) off = 3;
    if (off >= len || (nalu[off] & 0x1Fu) != 8) return false;

    std::vector<uint8_t> rbsp;
    unescapeNaluToRbsp(nalu + off + 1, len - (off + 1), rbsp);
    if (rbsp.empty()) return false;

    size_t stopBit = findRbspStopBitPos(rbsp);
    BitReader br{rbsp.data(), rbsp.size(), 0, false};
    br.readUe(); // pic_parameter_set_id
    br.readUe(); // seq_parameter_set_id
    cabac = br.readBit() != 0;
    br.readBit(); // bottom_field_pic_order_in_frame_present_flag
    uint32_t numSliceGroupsMinus1 = br.readUe();
    if (numSliceGroupsMinus1 != 0 || br.overflow) return false;
    br.readUe(); // num_ref_idx_l0_default_active_minus1
    br.readUe(); // num_ref_idx_l1_default_active_minus1
    br.readBit(); // weighted_pred_flag
    br.readBits(2); // weighted_bipred_idc
    br.readSe(); // pic_init_qp_minus26
    br.readSe(); // pic_init_qs_minus26
    br.readSe(); // chroma_qp_index_offset
    br.readBit(); // deblocking_filter_control_present_flag
    br.readBit(); // constrained_intra_pred_flag
    br.readBit(); // redundant_pic_cnt_present_flag
    if (br.overflow || br.bitPos > stopBit) return false;
    transform8x8 = br.bitPos < stopBit && br.readBit() != 0;
    return !br.overflow;
}

// ---- RFC 6184 H.264 RTP Depacketizer ----

void H264RtpDepacketizer::reset() {
    haveSeq_ = false;
    dropping_ = false;
    bytes_ = 0;
    nalus_.clear();
    inFuA_ = false;
    fuBuf_.clear();
}

void H264RtpDepacketizer::pushPacket(const uint8_t* payload, size_t len, uint16_t seq,
                                    uint32_t timestamp, bool marker, const H264AccessUnitFn& emit) {
    const bool gap = haveSeq_ && seq != nextSeq_;
    // Padding-only packets consume a sequence number but are not media.
    if (len == 0 && !gap) {
        haveSeq_ = true;
        nextSeq_ = static_cast<uint16_t>(seq + 1);
        return;
    }
    const bool missingMarker = bytes_ != 0 && timestamp != timestamp_;
    if (timestamp != timestamp_) dropping_ = false;
    if (gap || missingMarker) {
        reset();
        if (emit) emit(nalus_, true);
        // A gap may have removed the first slices of the incoming picture.
        dropping_ = gap;
    }
    haveSeq_ = true;
    nextSeq_ = static_cast<uint16_t>(seq + 1);
    timestamp_ = timestamp;
    if (!dropping_) {
        if (len > 0x18000u - bytes_ || !appendPayload(payload, len) || (marker && inFuA_)) {
            nalus_.clear();
            fuBuf_.clear();
            bytes_ = 0;
            inFuA_ = false;
            dropping_ = true;
            if (emit) emit(nalus_, true);
        } else {
            bytes_ += len;
        }
    }
    if (marker) {
        if (!dropping_ && emit) emit(nalus_, false);
        nalus_.clear();
        bytes_ = 0;
        dropping_ = false;
    }
}

bool H264RtpDepacketizer::appendPayload(const uint8_t* payload, size_t len) {
    if (!payload || len < 1) return false;
    uint8_t nalHdr = payload[0];
    uint8_t nalType = nalHdr & 0x1Fu;
    if (inFuA_ && nalType != 28) return false;

    if (nalType >= 1 && nalType <= 23) {
        // Single NAL Unit
        std::vector<uint8_t> nalu;
        nalu.reserve(3 + len);
        nalu.push_back(0x00); nalu.push_back(0x00); nalu.push_back(0x01);
        nalu.insert(nalu.end(), payload, payload + len);
        nalus_.push_back(std::move(nalu));
        return true;
    }

    if (nalType == 24) {
        // STAP-A: multiple length-prefixed NAL units (e.g. SPS + PPS)
        size_t pos = 1;
        while (pos + 2 <= len) {
            uint16_t naluLen = readBe16(payload + pos);
            pos += 2;
            if (naluLen == 0 || pos + naluLen > len) return false;
            std::vector<uint8_t> nalu;
            nalu.reserve(3 + naluLen);
            nalu.push_back(0x00); nalu.push_back(0x00); nalu.push_back(0x01);
            nalu.insert(nalu.end(), payload + pos, payload + pos + naluLen);
            nalus_.push_back(std::move(nalu));
            pos += naluLen;
        }
        return pos > 1 && pos == len;
    }

    if (nalType == 28 && len > 2) {
        // FU-A fragmented NAL unit
        uint8_t fuHdr = payload[1];
        bool startBit = (fuHdr & 0x80u) != 0;
        bool endBit = (fuHdr & 0x40u) != 0;
        uint8_t origType = fuHdr & 0x1Fu;

        if (startBit) {
            if (inFuA_ || endBit) return false;
            fuBuf_.clear();
            fuBuf_.push_back(0x00); fuBuf_.push_back(0x00); fuBuf_.push_back(0x01);
            fuBuf_.push_back(static_cast<uint8_t>((nalHdr & 0xE0u) | origType));
            fuBuf_.insert(fuBuf_.end(), payload + 2, payload + len);
            inFuA_ = true;
        } else if (inFuA_) {
            if (fuBuf_[3] != ((nalHdr & 0xE0u) | origType)) return false;
            fuBuf_.insert(fuBuf_.end(), payload + 2, payload + len);
            if (endBit) {
                nalus_.push_back(std::move(fuBuf_));
                fuBuf_.clear();
                inFuA_ = false;
            }
        } else {
            return false;
        }
        return true;
    }
    return false;
}

void H264RtpReceiver::reset() {
    for (auto& slot : slots_) slot.occupied = false;
    buffered_ = 0;
    started_ = false;
    nackSpan_ = 0;
    dep_.reset();
}

void H264RtpReceiver::advance(int count) {
    next_ = static_cast<uint16_t>(next_ + count);
    nackSpan_ = std::max(0, nackSpan_ - count);
}

void H264RtpReceiver::enqueue(const RtpHeaderInfo& info, const uint8_t* payload, uint64_t nowMs) {
    if (!started_) {
        next_ = info.seq;
        started_ = true;
    }
    const int16_t delta = static_cast<int16_t>(info.seq - next_);
    if (delta < 0) return;
    if (delta >= kSlots) {
        for (auto& slot : slots_) slot.occupied = false;
        buffered_ = 0;
        advance(delta);
    }
    auto& slot = slots_[info.seq % kSlots];
    if (slot.occupied) return;
    slot.occupied = true;
    slot.seq = info.seq;
    slot.timestamp = info.timestamp;
    slot.marker = info.marker;
    slot.arrivedMs = nowMs;
    slot.payload.assign(payload, payload + info.payloadLen);
    ++buffered_;
}

unsigned H264RtpReceiver::queuedMs() const {
    // Compare consecutive complete pictures on the sender's 90 kHz clock.
    // A static scene or timestamp discontinuity isn't a queue of old video.
    uint32_t first = 0, last = 0;
    bool found = false;
    for (int i = 0; i < buffered_; ++i) {
        const auto& slot = slots_[(next_ + i) % kSlots];
        if (!slot.occupied) break;
        if (!slot.marker || slot.payload.empty()) continue;
        if (!found || slot.timestamp - last > 9000u) first = slot.timestamp;
        found = true;
        last = slot.timestamp;
    }
    return (last - first) / 90u;
}

void H264RtpReceiver::drainForDisplay(uint64_t nowMs, const H264AccessUnitFn& emit) {
    // Catch up without a second GU draw or discarding predictive references.
    // Bound synchronous decodes so audio and controls still get a turn.
    if (drain(nowMs, emit, true) && ready()) drain(nowMs, emit);
}

bool H264RtpReceiver::takeNack(uint64_t nowMs, uint16_t& pid, uint16_t& mask) {
    if (!buffered_) return false;
    int first = nackSpan_;
    while (first < kSlots && slots_[(next_ + first) % kSlots].occupied) ++first;
    int furthest = first;
    uint64_t oldest = nowMs;
    for (const auto& slot : slots_) {
        if (!slot.occupied) continue;
        const int offset = static_cast<uint16_t>(slot.seq - next_);
        if (offset <= first) continue;
        oldest = std::min(oldest, slot.arrivedMs);
        furthest = std::max(furthest, offset);
    }
    if (furthest == first || nowMs - oldest < 3 || nowMs - oldest >= 50) return false;
    pid = static_cast<uint16_t>(next_ + first);
    mask = 0;
    nackSpan_ = std::min(furthest, first + 17);
    for (int i = first + 1; i < nackSpan_; ++i) {
        if (!slots_[(next_ + i) % kSlots].occupied) mask |= 1u << (i - first - 1);
    }
    return true;
}

bool H264RtpReceiver::drain(uint64_t nowMs, const H264AccessUnitFn& emit, bool expireGap) {
    while (buffered_) {
        auto& slot = slots_[next_ % kSlots];
        if (!slot.occupied || slot.seq != next_) {
            if (!expireGap) break;
            uint64_t oldest = nowMs;
            int nearest = kSlots;
            for (const auto& queued : slots_) {
                if (!queued.occupied) continue;
                oldest = std::min(oldest, queued.arrivedMs);
                nearest = std::min(nearest, static_cast<int>(static_cast<uint16_t>(queued.seq - next_)));
            }
            if (nowMs - oldest < (nackSpan_ > 0 ? 50u : 18u) || nearest >= kSlots) break;
            // The depacketizer detects the sequence gap and discards the damaged AU.
            advance(nearest);
            expireGap = false;
            continue;
        }
        slot.occupied = false;
        --buffered_;
        advance(1);
        dep_.pushPacket(slot.payload.data(), slot.payload.size(), slot.seq, slot.timestamp, slot.marker, emit);
        if (slot.marker) return true;
    }
    return false;
}

// ---- Minimal RFC 4960 SCTP + RFC 8832 DCEP WebRTC DataChannel ----

void SctpDataChannel::reset(uint16_t localPort, uint16_t remotePort) {
    localPort_ = localPort;
    remotePort_ = remotePort;
    localTag_ = 0x524D3344u;
    peerTag_ = 0;
    localTsn_ = 1;
    peerCumTsn_ = 0;
    hasPeerTsn_ = false;
    associated_ = false;
    channelOpen_ = false;
    awaitingOpenAck_ = false;
    openStreamId_ = 0;
    std::memset(streamSeq_, 0, sizeof(streamSeq_));
    unacked_.clear();
    evictedOrdered_.clear();
    lastInputAckMs_ = 0;
}

std::vector<uint8_t> SctpDataChannel::wrapSctpPacket(uint32_t verifyTag, const std::vector<uint8_t>& chunks) const {
    std::vector<uint8_t> pkt;
    pkt.reserve(12 + chunks.size());
    appendBe16(pkt, localPort_);
    appendBe16(pkt, remotePort_);
    appendBe32(pkt, verifyTag);
    appendBe32(pkt, 0); // Checksum placeholder
    pkt.insert(pkt.end(), chunks.begin(), chunks.end());
    // RFC 4960 §6.8: CRC-32C stored in little-endian at bytes 8..11!
    uint32_t crc = crc32cCastagnoli(pkt.data(), pkt.size());
    pkt[8]  = static_cast<uint8_t>(crc & 0xFF);
    pkt[9]  = static_cast<uint8_t>((crc >> 8) & 0xFF);
    pkt[10] = static_cast<uint8_t>((crc >> 16) & 0xFF);
    pkt[11] = static_cast<uint8_t>((crc >> 24) & 0xFF);
    return pkt;
}

std::vector<uint8_t> SctpDataChannel::buildInit() {
    std::vector<uint8_t> chunk;
    chunk.push_back(1); // Type: INIT
    chunk.push_back(0); // Flags
    appendBe16(chunk, 24); // 20 header + 4-byte Forward-TSN-Supported param (RFC 3758)
    appendBe32(chunk, localTag_);
    appendBe32(chunk, 131072u); // a_rwnd
    appendBe16(chunk, 16);      // OS
    appendBe16(chunk, 16);      // MIS
    appendBe32(chunk, localTsn_);
    appendBe16(chunk, 0xC000u); // Forward-TSN-Supported parameter
    appendBe16(chunk, 4);
    return wrapSctpPacket(0, chunk);
}

std::vector<uint8_t> SctpDataChannel::buildSackChunk() const {
    std::vector<uint8_t> chunk;
    chunk.push_back(3); // Type: SACK
    chunk.push_back(0);
    appendBe16(chunk, 16);
    appendBe32(chunk, peerCumTsn_);
    appendBe32(chunk, 131072u);
    appendBe16(chunk, 0); // Gap ack blocks
    appendBe16(chunk, 0); // Duplicate TSNs
    return chunk;
}

std::vector<uint8_t> SctpDataChannel::buildDataPacket(uint16_t streamId, uint32_t ppid, const uint8_t* payload, size_t len,
                                                      bool unordered, bool immediateAck) {
    if (!associated_) return {};
    uint32_t tsn = localTsn_++;
    std::vector<uint8_t> chunk;
    uint16_t chunkLen = static_cast<uint16_t>(16 + len);
    chunk.push_back(0);                          // Type: DATA
    chunk.push_back(0x03u | (unordered ? 0x04u : 0u) | (immediateAck ? 0x08u : 0u));
    appendBe16(chunk, chunkLen);
    appendBe32(chunk, tsn);
    appendBe16(chunk, streamId);
    uint16_t seq = unordered ? 0u : streamSeq_[streamId & 15u]++;
    appendBe16(chunk, seq);
    appendBe32(chunk, ppid);
    if (payload && len > 0) chunk.insert(chunk.end(), payload, payload + len);
    while ((chunk.size() & 3u) != 0) chunk.push_back(0);
    auto pkt = wrapSctpPacket(peerTag_, chunk);
    if (unacked_.size() >= 64) {
        // Prefer evicting the oldest UNORDERED chunk so ordered DCEP control chunks are never lost!
        auto evictIt = unacked_.begin();
        for (auto it = unacked_.begin(); it != unacked_.end(); ++it) {
            if (it->unordered) { evictIt = it; break; }
        }
        if (!evictIt->unordered) {
            if (evictedOrdered_.size() >= 32) evictedOrdered_.pop_front();
            evictedOrdered_.push_back(EvictedOrdered{evictIt->tsn, evictIt->streamId, evictIt->streamSeq});
        }
        unacked_.erase(evictIt);
    }
    unacked_.push_back(SentChunk{tsn, streamId, seq, unordered, pkt});
    return pkt;
}

std::vector<uint8_t> SctpDataChannel::buildSendText(const std::string& text, uint64_t nowMs) {
    if (!associated_ || !channelOpen_) return {};
    // A retransmitted press must never overtake its release. Keep heartbeat
    // and video commands out of the ordered gamepad sequence.
    const bool input = text.rfind("js,", 0) == 0 && text.rfind("js,h,", 0) != 0;
    // RFC 7053: don't wait for a second packet to acknowledge an isolated
    // press or release. Leave high-rate analog motion on normal delayed ACKs.
    const bool button = text.rfind("js,b,", 0) == 0;
    auto pkt = buildDataPacket(openStreamId_, 51u, reinterpret_cast<const uint8_t*>(text.data()), text.size(), !input, button);
    if (input) {
        auto& sent = unacked_.back();
        sent.inputSentMs = nowMs;
        sent.retryAtMs = nowMs + sent.retryDelayMs;
    }
    return pkt;
}

unsigned SctpDataChannel::inputWaitMs(uint64_t nowMs) const {
    for (const auto& sent : unacked_) {
        if (sent.retryAtMs) return static_cast<unsigned>(nowMs - sent.inputSentMs);
    }
    return 0;
}

std::vector<uint8_t> SctpDataChannel::takeDueInputRetry(uint64_t nowMs) {
    // A lost final release generates no gap SACK until another packet arrives.
    // Reuse the original TSN and stream sequence so retries cannot create taps.
    for (auto& sent : unacked_) {
        if (!sent.retryAtMs || nowMs < sent.retryAtMs) continue;
        sent.retryDelayMs = std::min<uint32_t>(sent.retryDelayMs * 2, 480);
        sent.retryAtMs = nowMs + sent.retryDelayMs;
        return sent.packet;
    }
    return {};
}

std::vector<uint8_t> SctpDataChannel::buildOpenChannel(uint16_t streamId, const std::string& label) {
    if (!associated_) return {};
    openStreamId_ = streamId;
    awaitingOpenAck_ = true;
    // If DATA_CHANNEL_OPEN was already sent on this stream and is still unacked, retransmit the
    // EXACT original packet (same TSN & SSN=0) instead of minting a duplicate SSN (RFC 8832 §6)!
    for (const auto& sent : unacked_) {
        if (!sent.unordered && sent.streamId == streamId && sent.streamSeq == 0) {
            return sent.packet;
        }
    }
    std::vector<uint8_t> dcep;
    dcep.push_back(0x03); // DATA_CHANNEL_OPEN
    dcep.push_back(0x00); // DATA_CHANNEL_RELIABLE
    appendBe16(dcep, 0);  // Priority
    appendBe32(dcep, 0);  // Reliability parameter
    appendBe16(dcep, static_cast<uint16_t>(label.size()));
    appendBe16(dcep, 0);  // Protocol len
    dcep.insert(dcep.end(), label.begin(), label.end());
    // Wait for peer's DATA_CHANNEL_ACK (0x02) before marking channelOpen_ = true
    return buildDataPacket(streamId, 50u, dcep.data(), dcep.size());
}

void SctpDataChannel::onIncomingPacket(
    const uint8_t* data,
    size_t len,
    std::vector<std::vector<uint8_t>>& outReplies,
    std::vector<std::string>& outTexts,
    uint64_t nowMs
) {
    if (!data || len < 16) return;
    size_t pos = 12;
    bool needSack = false;

    while (pos + 4 <= len) {
        uint8_t cType = data[pos];
        uint16_t cLen = readBe16(data + pos + 2);
        if (cLen < 4 || pos + cLen > len) break;
        const uint8_t* cBody = data + pos + 4;
        size_t cBodyLen = cLen - 4;

        switch (cType) {
            case 1: { // INIT from peer -> reply with INIT-ACK
                if (cBodyLen >= 16) {
                    peerTag_ = readBe32(cBody);
                    uint32_t peerInitTsn = readBe32(cBody + 12);
                    peerCumTsn_ = peerInitTsn - 1;
                    hasPeerTsn_ = true;

                    std::vector<uint8_t> ack;
                    ack.push_back(2); // INIT-ACK
                    ack.push_back(0);
                    appendBe16(ack, 32); // 20 header + 8 cookie param + 4 Forward-TSN-Supported
                    appendBe32(ack, localTag_);
                    appendBe32(ack, 131072u);
                    appendBe16(ack, 16);
                    appendBe16(ack, 16);
                    appendBe32(ack, localTsn_);
                    // State Cookie parameter (type=7, len=8, 4-byte cookie)
                    appendBe16(ack, 7);
                    appendBe16(ack, 8);
                    appendBe32(ack, 0x33445301u);
                    // Forward-TSN-Supported parameter (RFC 3758)
                    appendBe16(ack, 0xC000u);
                    appendBe16(ack, 4);
                    outReplies.push_back(wrapSctpPacket(peerTag_, ack));
                }
                break;
            }
            case 2: { // INIT-ACK from peer -> extract State Cookie & reply with COOKIE-ECHO
                if (cBodyLen >= 16) {
                    peerTag_ = readBe32(cBody);
                    uint32_t peerInitTsn = readBe32(cBody + 12);
                    peerCumTsn_ = peerInitTsn - 1;
                    hasPeerTsn_ = true;

                    // Locate Parameter Type 7 (State Cookie)
                    size_t p = 16;
                    while (p + 4 <= cBodyLen) {
                        uint16_t pType = readBe16(cBody + p);
                        uint16_t pLen = readBe16(cBody + p + 2);
                        if (pLen < 4 || p + pLen > cBodyLen) break;
                        if (pType == 7) {
                            std::vector<uint8_t> ce;
                            ce.push_back(10); // COOKIE-ECHO
                            ce.push_back(0);
                            appendBe16(ce, static_cast<uint16_t>(4 + (pLen - 4)));
                            ce.insert(ce.end(), cBody + p + 4, cBody + p + pLen);
                            while ((ce.size() & 3u) != 0) ce.push_back(0);
                            outReplies.push_back(wrapSctpPacket(peerTag_, ce));
                            break;
                        }
                        p += (pLen + 3u) & ~3u;
                    }
                }
                break;
            }
            case 10: { // COOKIE-ECHO -> reply COOKIE-ACK, association established!
                associated_ = true;
                std::vector<uint8_t> ca = {11, 0, 0, 4}; // COOKIE-ACK
                outReplies.push_back(wrapSctpPacket(peerTag_, ca));
                break;
            }
            case 11: { // COOKIE-ACK -> association established!
                associated_ = true;
                break;
            }
            case 3: { // SACK from peer -> prune acked TSNs and retransmit any missing TSNs in gap blocks!
                if (cBodyLen >= 12 && associated_ && peerTag_ != 0) {
                    uint32_t cumTsnAck = readBe32(cBody);
                    uint16_t numGaps = readBe16(cBody + 8);
                    bool measured = false;
                    while (!unacked_.empty() && static_cast<int32_t>(unacked_.front().tsn - cumTsnAck) <= 0) {
                        const auto& sent = unacked_.front();
                        if (!measured && sent.retryAtMs) {
                            lastInputAckMs_ = static_cast<unsigned>(nowMs - sent.inputSentMs);
                            measured = true;
                        }
                        unacked_.pop_front();
                    }
                    while (!evictedOrdered_.empty() && static_cast<int32_t>(evictedOrdered_.front().tsn - cumTsnAck) <= 0) {
                        evictedOrdered_.pop_front();
                    }
                    if (numGaps > 0 && cBodyLen >= 12u + static_cast<size_t>(numGaps) * 4u) {
                        // Collect gap ack ranges (offsets relative to cumTsnAck)
                        struct GapRange { uint16_t start; uint16_t end; };
                        std::vector<GapRange> gaps;
                        gaps.reserve(numGaps);
                        uint16_t maxEnd = 0;
                        for (uint16_t g = 0; g < numGaps; ++g) {
                            uint16_t gs = readBe16(cBody + 12 + g * 4);
                            uint16_t ge = readBe16(cBody + 14 + g * 4);
                            if (gs > 0 && ge >= gs) {
                                gaps.push_back({gs, ge});
                                if (ge > maxEnd) maxEnd = ge;
                            }
                        }
                        auto isAckedByGap = [&](uint32_t tsn) -> bool {
                            int32_t off = static_cast<int32_t>(tsn - cumTsnAck);
                            if (off <= 0) return true;
                            for (const auto& gr : gaps) {
                                if (off >= static_cast<int32_t>(gr.start) && off <= static_cast<int32_t>(gr.end)) {
                                    return true;
                                }
                            }
                            return false;
                        };
                        // Stop timed retries for chunks the peer already buffered.
                        int retx = 0;
                        uint32_t highestAckedTsn = cumTsnAck + maxEnd;
                        for (auto& sent : unacked_) {
                            if (static_cast<int32_t>(sent.tsn - highestAckedTsn) > 0) break;
                            if (isAckedByGap(sent.tsn)) {
                                sent.retryAtMs = 0;
                            } else if (retx < 16) {
                                outReplies.push_back(sent.packet);
                                ++retx;
                            }
                        }
                        // Only emit targeted FORWARD-TSN if missing TSNs were already evicted from the 64-slot ring
                        if (retx == 0) {
                            uint32_t earliestBuffered = unacked_.empty() ? localTsn_ : unacked_.front().tsn;
                            uint32_t targetAdv = cumTsnAck;
                            if (static_cast<int32_t>(earliestBuffered - (cumTsnAck + 1)) > 0) {
                                uint32_t maxEvicted = earliestBuffered - 1;
                                if (static_cast<int32_t>(maxEvicted - highestAckedTsn) > 0) {
                                    maxEvicted = highestAckedTsn;
                                }
                                targetAdv = maxEvicted;
                            }
                            if (static_cast<int32_t>(targetAdv - cumTsnAck) > 0) {
                                // RFC 3758 §3.2: Encode highest skipped (Stream, SSN) per stream for any evicted ordered chunks
                                std::vector<std::pair<uint16_t, uint16_t>> streamPairs;
                                for (const auto& eo : evictedOrdered_) {
                                    if (static_cast<int32_t>(eo.tsn - targetAdv) > 0) continue;
                                    bool updated = false;
                                    for (auto& sp : streamPairs) {
                                        if (sp.first == eo.streamId) {
                                            if (static_cast<int16_t>(eo.streamSeq - sp.second) > 0) {
                                                sp.second = eo.streamSeq;
                                            }
                                            updated = true;
                                            break;
                                        }
                                    }
                                    if (!updated) streamPairs.emplace_back(eo.streamId, eo.streamSeq);
                                }
                                std::vector<uint8_t> ftsn;
                                ftsn.push_back(0xC0u); // RFC 3758 FORWARD-TSN
                                ftsn.push_back(0);
                                appendBe16(ftsn, static_cast<uint16_t>(8u + streamPairs.size() * 4u));
                                appendBe32(ftsn, targetAdv);
                                for (const auto& sp : streamPairs) {
                                    appendBe16(ftsn, sp.first);
                                    appendBe16(ftsn, sp.second);
                                }
                                outReplies.push_back(wrapSctpPacket(peerTag_, ftsn));
                            }
                        }
                    }
                }
                break;
            }
            case 4: { // HEARTBEAT -> reply HEARTBEAT-ACK echoing exact payload
                std::vector<uint8_t> hb;
                hb.push_back(5); // HEARTBEAT-ACK
                hb.push_back(0);
                appendBe16(hb, cLen);
                hb.insert(hb.end(), cBody, cBody + cBodyLen);
                while ((hb.size() & 3u) != 0) hb.push_back(0);
                outReplies.push_back(wrapSctpPacket(peerTag_, hb));
                break;
            }
            case 0: { // DATA chunk
                if (cBodyLen >= 12) {
                    uint32_t tsn = readBe32(cBody);
                    uint16_t streamId = readBe16(cBody + 4);
                    uint32_t ppid = readBe32(cBody + 8);
                    const uint8_t* user = cBody + 12;
                    size_t userLen = cBodyLen - 12;

                    if (!hasPeerTsn_ || static_cast<int32_t>(tsn - peerCumTsn_) > 0) {
                        peerCumTsn_ = tsn;
                        hasPeerTsn_ = true;
                    }
                    needSack = true;
                    associated_ = true;

                    if (ppid == 50u && userLen >= 1) {
                        // RFC 8832 DCEP control message
                        if (user[0] == 0x03 && userLen >= 12) {
                            const size_t labelLen = readBe16(user + 8);
                            const size_t protocolLen = readBe16(user + 10);
                            if (12 + labelLen + protocolLen != userLen) break;
                            // Selkies opens both "input" and "pointer". ACK both, but
                            // never route the controller to the last channel to open.
                            if (labelLen == 5 && std::memcmp(user + 12, "input", 5) == 0) {
                                openStreamId_ = streamId;
                                channelOpen_ = true;
                                awaitingOpenAck_ = false;
                            }
                            uint8_t ackByte = 0x02;
                            outReplies.push_back(buildDataPacket(streamId, 50u, &ackByte, 1));
                        } else if (user[0] == 0x02 && awaitingOpenAck_ && streamId == openStreamId_) {
                            channelOpen_ = true;
                            awaitingOpenAck_ = false;
                        }
                    } else if (ppid == 51u && userLen > 0 && channelOpen_ && streamId == openStreamId_) {
                        outTexts.emplace_back(reinterpret_cast<const char*>(user), userLen);
                    }
                }
                break;
            }
            default:
                break;
        }

        pos += (cLen + 3u) & ~3u;
    }

    if (needSack && peerTag_ != 0) {
        outReplies.push_back(wrapSctpPacket(peerTag_, buildSackChunk()));
    }
}

} // namespace webrtc
} // namespace rommpsp

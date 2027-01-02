#include "ws_client_psp.hpp"
#include "rommpsp/crypto_utils.hpp"
#include <mbedtls/sha1.h>
#include <algorithm>
#include <cctype>
#include <cstdio>
#include <cstring>

namespace rommpsp {

namespace {
bool hasCrLf(const std::string& s) {
    for (unsigned char c : s) {
        if (c == '\r' || c == '\n' || c == '\0') return true;
    }
    return false;
}
bool hasCrLfOrSpace(const std::string& s) {
    for (unsigned char c : s) {
        if (c <= 0x20 || c == 0x7F) return true;
    }
    return false;
}
} // namespace

WsClientPSP::WsClientPSP() {
    ioLock_.init("WsIoMtx");
    writeLock_.init("WsWrMtx");
}

WsClientPSP::~WsClientPSP() {
    close();
}

bool WsClientPSP::connect(
    const std::string& wsUrl,
    const std::string& subprotocols,
    const std::string& cookieHeader,
    const std::string& bearerToken,
    const std::string& caBundlePath,
    std::string& errorOut,
    bool allowInsecureTls
) {
    close();

    auto parsed = streaming::parseWebSocketUrl(wsUrl);
    if (!parsed.valid) {
        errorOut = "Invalid WebSocket URL";
        return false;
    }
    if (hasCrLfOrSpace(parsed.host) || hasCrLfOrSpace(parsed.pathAndQuery) ||
        hasCrLf(parsed.originHeader) || hasCrLf(subprotocols) ||
        hasCrLf(cookieHeader) || hasCrLf(bearerToken)) {
        errorOut = "Rejected invalid characters in WebSocket headers/URL";
        return false;
    }

    // Use https:// / http:// with CURLOPT_CONNECT_ONLY=1L so 3ds-curl performs the full
    // battle-tested TCP + TLS handshake without needing curl's optional wss:// scheme!
    std::string connectUrl = (parsed.useTls ? "https://" : "http://") + parsed.host;
    if ((parsed.useTls && parsed.port != 443) || (!parsed.useTls && parsed.port != 80)) {
        connectUrl += ":" + std::to_string(parsed.port);
    }
    connectUrl += "/";

    curl_ = curl_easy_init();
    if (!curl_) {
        errorOut = "curl_easy_init failed";
        return false;
    }

    curl_easy_setopt(curl_, CURLOPT_URL, connectUrl.c_str());
    curl_easy_setopt(curl_, CURLOPT_CONNECT_ONLY, 1L);
    curl_easy_setopt(curl_, CURLOPT_HTTP_VERSION, CURL_HTTP_VERSION_1_1);
    curl_easy_setopt(curl_, CURLOPT_NOSIGNAL, 1L);
    curl_easy_setopt(curl_, CURLOPT_IPRESOLVE, CURL_IPRESOLVE_V4);
    curl_easy_setopt(curl_, CURLOPT_TCP_NODELAY, 1L);
    curl_easy_setopt(curl_, CURLOPT_CONNECTTIMEOUT, 10L);
    if (allowInsecureTls) {
        curl_easy_setopt(curl_, CURLOPT_SSL_VERIFYPEER, 0L);
        curl_easy_setopt(curl_, CURLOPT_SSL_VERIFYHOST, 0L);
    } else {
        curl_easy_setopt(curl_, CURLOPT_SSL_VERIFYPEER, 1L);
        curl_easy_setopt(curl_, CURLOPT_SSL_VERIFYHOST, 2L);
        if (!caBundlePath.empty()) curl_easy_setopt(curl_, CURLOPT_CAINFO, caBundlePath.c_str());
        curl_easy_setopt(curl_, CURLOPT_CAPATH, nullptr);
    }
#ifndef ROMMPSP_APP_VERSION
#define ROMMPSP_APP_VERSION "0.5.2"
#endif
    curl_easy_setopt(curl_, CURLOPT_USERAGENT, "RomMulus-PSP/" ROMMPSP_APP_VERSION);

    CURLcode res = curl_easy_perform(curl_);
    if (res != CURLE_OK) {
        errorOut = std::string("TLS connect: ") + curl_easy_strerror(res);
        close();
        return false;
    }

    curl_socket_t sfd = CURL_SOCKET_BAD;
    if (curl_easy_getinfo(curl_, CURLINFO_ACTIVESOCKET, &sfd) == CURLE_OK) {
        sockFd_ = sfd;
    }

    // Send RFC 6455 HTTP/1.1 Upgrade over the established libcurl TLS tunnel
    uint8_t keyRaw[16];
    uint64_t tick = pspSystemTick();
    for (int i = 0; i < 16; ++i) {
        tick = tick * 6364136223846793005ULL + 1442695040888963407ULL;
        keyRaw[i] = static_cast<uint8_t>((tick >> 32) & 0xFF);
    }
    std::string wsKey = base64Encode(keyRaw, sizeof(keyRaw));

    std::string req;
    req += "GET " + parsed.pathAndQuery + " HTTP/1.1\r\n";
    req += "Host: " + parsed.host + ((parsed.port != 80 && parsed.port != 443) ? (":" + std::to_string(parsed.port)) : "") + "\r\n";
    req += "Upgrade: websocket\r\n";
    req += "Connection: Upgrade\r\n";
    req += "Sec-WebSocket-Version: 13\r\n";
    req += "Sec-WebSocket-Key: " + wsKey + "\r\n";
    if (!parsed.originHeader.empty()) {
        req += "Origin: " + parsed.originHeader + "\r\n";
    }
    if (!subprotocols.empty()) {
        req += "Sec-WebSocket-Protocol: " + subprotocols + "\r\n";
    }
    if (!cookieHeader.empty()) {
        req += "Cookie: " + cookieHeader + "\r\n";
    }
    if (!bearerToken.empty() && subprotocols.find("selkies.token.") == std::string::npos) {
        req += "Authorization: Bearer " + bearerToken + "\r\n";
    }
    req += "User-Agent: RomMulus-PSP/" ROMMPSP_APP_VERSION "\r\n\r\n";

    connected_ = true;
    if (!rawWriteAll(reinterpret_cast<const uint8_t*>(req.data()), req.size())) {
        close();
        errorOut = "WS upgrade write failed";
        return false;
    }

    std::string respHdr;
    respHdr.reserve(1024);
    uint8_t ch = 0;
    bool foundHeaderEnd = false;
    constexpr size_t kMaxUpgradeHdrBytes = 16384;
    while (respHdr.size() < kMaxUpgradeHdrBytes) {
        int r = rawReadExact(&ch, 1, 6000);
        if (r != 1) {
            close();
            errorOut = "WS upgrade read timed out";
            return false;
        }
        respHdr.push_back(static_cast<char>(ch));
        if (respHdr.size() >= 4 &&
            respHdr.compare(respHdr.size() - 4, 4, "\r\n\r\n") == 0) {
            foundHeaderEnd = true;
            break;
        }
    }
    if (!foundHeaderEnd) {
        close();
        errorOut = "WS upgrade response headers too large";
        return false;
    }

    size_t eol = respHdr.find("\r\n");
    std::string statusLine = (eol == std::string::npos) ? respHdr : respHdr.substr(0, eol);
    if (statusLine.size() < 12 ||
        statusLine.rfind("HTTP/1.1 ", 0) != 0 ||
        statusLine.compare(9, 3, "101") != 0 ||
        (statusLine.size() > 12 && statusLine[12] != ' ')) {
        close();
        errorOut = "WS rejected: " + statusLine;
        return false;
    }

    // Verify RFC 6455 Sec-WebSocket-Accept header
    std::string magic = wsKey + "258EAFA5-E914-47DA-95CA-C5AB0DC85B11";
    unsigned char sha1Out[20]{};
    mbedtls_sha1_ret(reinterpret_cast<const unsigned char*>(magic.data()), magic.size(), sha1Out);
    std::string expectedAccept = base64Encode(sha1Out, sizeof(sha1Out));
    bool acceptOk = false;
    size_t pos = (eol == std::string::npos) ? respHdr.size() : (eol + 2);
    while (pos < respHdr.size()) {
        size_t next = respHdr.find("\r\n", pos);
        if (next == std::string::npos || next == pos) break;
        std::string line = respHdr.substr(pos, next - pos);
        pos = next + 2;
        size_t colon = line.find(':');
        if (colon == std::string::npos) continue;
        std::string name = line.substr(0, colon);
        for (char& c : name) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
        if (name == "sec-websocket-accept") {
            std::string val = line.substr(colon + 1);
            size_t a = 0;
            while (a < val.size() && (val[a] == ' ' || val[a] == '\t')) ++a;
            size_t b = val.size();
            while (b > a && (val[b - 1] == ' ' || val[b - 1] == '\t')) --b;
            if (val.substr(a, b - a) == expectedAccept) {
                acceptOk = true;
            }
            break;
        }
    }
    if (!acceptOk) {
        close();
        errorOut = "WS invalid Sec-WebSocket-Accept";
        return false;
    }

    return true;
}

void WsClientPSP::close() {
    connected_ = false;
    ioLock_.lock();
    if (curl_) {
        curl_easy_cleanup(curl_);
        curl_ = nullptr;
    }
    sockFd_ = CURL_SOCKET_BAD;
    ioLock_.unlock();
}

bool WsClientPSP::rawWriteAll(const uint8_t* data, size_t len) {
    // Serialize complete WebSocket frames across Core 0 (inputs) and Core 2 (ACKs/Pongs)
    // so CURLE_AGAIN partial writes never interleave RFC 6455 frame headers/payloads!
    writeLock_.lock();
    size_t sentTotal = 0;
    uint64_t deadlineMs = pspNowMs() + 4000ULL;
    bool ok = true;
    while (sentTotal < len) {
        size_t n = 0;
        ioLock_.lock();
        if (!connected_ || !curl_) {
            ioLock_.unlock();
            ok = false;
            break;
        }
        CURLcode rc = curl_easy_send(curl_, data + sentTotal, len - sentTotal, &n);
        curl_socket_t sfd = sockFd_;
        ioLock_.unlock();

        if (rc == CURLE_OK) {
            if (n == 0) { ok = false; break; }
            sentTotal += n;
            continue;
        }
        if (rc == CURLE_AGAIN) {
            if (pspNowMs() >= deadlineMs) { ok = false; break; }
            if (sfd != CURL_SOCKET_BAD) {
                pspWaitSocket(static_cast<int>(sfd), true, 20);
            } else {
                pspSleepMs(2);
            }
            continue;
        }
        ok = false;
        break;
    }
    writeLock_.unlock();
    return ok;
}

int WsClientPSP::rawReadExact(uint8_t* data, size_t len, int timeoutMs) {
    size_t got = 0;
    const bool nonBlockingPoll = (timeoutMs <= 0);
    uint64_t deadlineMs = pspNowMs() + static_cast<uint64_t>(nonBlockingPoll ? 0 : timeoutMs);
    while (got < len) {
        size_t n = 0;
        ioLock_.lock();
        if (!connected_ || !curl_) {
            ioLock_.unlock();
            return -1;
        }
        CURLcode rc = curl_easy_recv(curl_, data + got, len - got, &n);
        curl_socket_t sfd = sockFd_;
        ioLock_.unlock();

        if (rc == CURLE_OK) {
            if (n == 0) return -1;
            got += n;
            // Once partial bytes of a header/frame arrive during a 0ms poll, give the remaining bytes a normal deadline!
            if (nonBlockingPoll && got == n && got < len) {
                deadlineMs = pspNowMs() + 2000ULL;
            }
            continue;
        }
        if (rc == CURLE_AGAIN) {
            if (nonBlockingPoll && got == 0) {
                return 0;
            }
            uint64_t nowMs = pspNowMs();
            if (nowMs >= deadlineMs) {
                return (got == 0) ? 0 : -1;
            }
            int waitMs = static_cast<int>(std::min<uint64_t>(20, deadlineMs - nowMs));
            if (sfd != CURL_SOCKET_BAD) {
                pspWaitSocket(static_cast<int>(sfd), false, std::max(1, waitMs));
            } else {
                pspSleepMs(static_cast<uint32_t>(std::max(1, waitMs)));
            }
            continue;
        }
        return -1;
    }
    return 1;
}

bool WsClientPSP::sendFrame(uint8_t opcode, const uint8_t* payload, size_t len) {
    if (!connected_) return false;

    uint8_t hdr[14];
    size_t hdrLen = 0;
    hdr[hdrLen++] = static_cast<uint8_t>(0x80 | (opcode & 0x0F));
    if (len < 126) {
        hdr[hdrLen++] = static_cast<uint8_t>(0x80 | len);
    } else if (len <= 0xFFFF) {
        hdr[hdrLen++] = static_cast<uint8_t>(0x80 | 126);
        hdr[hdrLen++] = static_cast<uint8_t>((len >> 8) & 0xFF);
        hdr[hdrLen++] = static_cast<uint8_t>(len & 0xFF);
    } else {
        hdr[hdrLen++] = static_cast<uint8_t>(0x80 | 127);
        uint64_t l64 = static_cast<uint64_t>(len);
        for (int i = 7; i >= 0; --i) {
            hdr[hdrLen++] = static_cast<uint8_t>((l64 >> (i * 8)) & 0xFF);
        }
    }

    uint64_t t = pspSystemTick();
    uint8_t mask[4] = {
        static_cast<uint8_t>(t & 0xFF),
        static_cast<uint8_t>((t >> 8) & 0xFF),
        static_cast<uint8_t>((t >> 16) & 0xFF),
        static_cast<uint8_t>((t >> 24) & 0xFF)
    };
    std::memcpy(hdr + hdrLen, mask, 4);
    hdrLen += 4;

    std::vector<uint8_t> out(hdrLen + len);
    std::memcpy(out.data(), hdr, hdrLen);
    for (size_t i = 0; i < len; ++i) {
        out[hdrLen + i] = payload[i] ^ mask[i & 3];
    }

    bool ok = rawWriteAll(out.data(), out.size());
    if (!ok) connected_ = false;
    return ok;
}

bool WsClientPSP::sendText(const std::string& text) {
    return sendFrame(0x1, reinterpret_cast<const uint8_t*>(text.data()), text.size());
}

bool WsClientPSP::sendBinary(const uint8_t* data, size_t len) {
    return sendFrame(0x2, data, len);
}

WsMessage WsClientPSP::recvMessage(int timeoutMs) {
    WsMessage msg;
    if (!connected_) {
        msg.type = WsMessageType::Closed;
        return msg;
    }

    constexpr uint64_t kMaxMsgBytes = 2ULL * 1024ULL * 1024ULL;
    uint8_t accumOpcode = 0;
    bool inFragment = false;
    while (connected_) {
        uint8_t hdr[2];
        int r = rawReadExact(hdr, 2, inFragment ? 2000 : timeoutMs);
        if (r == 0) {
            if (inFragment) {
                // Mid-fragment timeout leaves framing unsynchronized -> fail connection cleanly
                connected_ = false;
                msg.type = WsMessageType::Error;
                return msg;
            }
            msg.type = WsMessageType::None;
            return msg;
        }
        if (r < 0) {
            connected_ = false;
            msg.type = WsMessageType::Error;
            return msg;
        }

        bool fin = (hdr[0] & 0x80) != 0;
        uint8_t opcode = hdr[0] & 0x0F;
        bool masked = (hdr[1] & 0x80) != 0;
        uint64_t payLen = hdr[1] & 0x7F;

        if (payLen == 126) {
            uint8_t ext[2];
            if (rawReadExact(ext, 2, 2000) != 1) { connected_ = false; msg.type = WsMessageType::Error; return msg; }
            payLen = (static_cast<uint64_t>(ext[0]) << 8) | ext[1];
        } else if (payLen == 127) {
            uint8_t ext[8];
            if (rawReadExact(ext, 8, 2000) != 1) { connected_ = false; msg.type = WsMessageType::Error; return msg; }
            payLen = 0;
            for (int i = 0; i < 8; ++i) payLen = (payLen << 8) | ext[i];
        }

        uint8_t maskKey[4] = {0};
        if (masked && rawReadExact(maskKey, 4, 2000) != 1) {
            connected_ = false;
            msg.type = WsMessageType::Error;
            return msg;
        }

        const bool isControl = (opcode >= 0x8);
        // RFC 6455 §5.5: Control frames MUST NOT be fragmented (FIN=1) and payload MUST be <= 125 bytes
        if (isControl && (!fin || payLen > 125)) {
            connected_ = false;
            msg.type = WsMessageType::Error;
            return msg;
        }
        if (payLen > kMaxMsgBytes || (!isControl && msg.data.size() > kMaxMsgBytes - payLen)) {
            connected_ = false;
            msg.type = WsMessageType::Error;
            return msg;
        }

        std::vector<uint8_t> frameData(static_cast<size_t>(payLen));
        if (payLen > 0 && rawReadExact(frameData.data(), static_cast<size_t>(payLen), 3000) != 1) {
            connected_ = false;
            msg.type = WsMessageType::Error;
            return msg;
        }
        if (masked) {
            for (size_t i = 0; i < frameData.size(); ++i) {
                frameData[i] ^= maskKey[i & 3];
            }
        }

        if (opcode == 0x8) {
            connected_ = false;
            msg.type = WsMessageType::Closed;
            return msg;
        }
        if (opcode == 0x9) {
            sendFrame(0xA, frameData.data(), frameData.size());
            continue;
        }
        if (opcode == 0xA) {
            continue;
        }

        if (opcode == 0x0) {
            if (!inFragment) {
                connected_ = false;
                msg.type = WsMessageType::Error;
                return msg;
            }
        } else if (opcode == 0x1 || opcode == 0x2) {
            if (inFragment) {
                connected_ = false;
                msg.type = WsMessageType::Error;
                return msg;
            }
            accumOpcode = opcode;
        } else {
            connected_ = false;
            msg.type = WsMessageType::Error;
            return msg;
        }

        msg.data.insert(msg.data.end(), frameData.begin(), frameData.end());

        if (fin) {
            msg.type = (accumOpcode == 0x1) ? WsMessageType::Text : WsMessageType::Binary;
            return msg;
        }
        inFragment = true;
    }

    msg.type = WsMessageType::Closed;
    return msg;
}

} // namespace rommpsp

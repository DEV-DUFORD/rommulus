#include "ws_client_3ds.hpp"
#include "romm3ds/crypto_utils.hpp"
#include <algorithm>
#include <cstdio>
#include <cstring>
#include <poll.h>

namespace romm3ds {

WsClient3DS::WsClient3DS() {
    LightLock_Init(&ioLock_);
    LightLock_Init(&writeLock_);
}

WsClient3DS::~WsClient3DS() {
    close();
}

bool WsClient3DS::connect(
    const std::string& wsUrl,
    const std::string& subprotocols,
    const std::string& cookieHeader,
    const std::string& bearerToken,
    std::string& errorOut
) {
    close();

    auto parsed = streaming::parseWebSocketUrl(wsUrl);
    if (!parsed.valid) {
        errorOut = "Invalid WebSocket URL";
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
    curl_easy_setopt(curl_, CURLOPT_TCP_NODELAY, 1L);
    curl_easy_setopt(curl_, CURLOPT_CONNECTTIMEOUT, 10L);
    curl_easy_setopt(curl_, CURLOPT_SSL_VERIFYPEER, 0L);
    curl_easy_setopt(curl_, CURLOPT_SSL_VERIFYHOST, 0L);
#ifndef ROMM3DS_APP_VERSION
#define ROMM3DS_APP_VERSION "0.5.2"
#endif
    curl_easy_setopt(curl_, CURLOPT_USERAGENT, "RomMulus-3DS/" ROMM3DS_APP_VERSION);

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
    u64 tick = svcGetSystemTick();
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
    req += "User-Agent: RomMulus-3DS/" ROMM3DS_APP_VERSION "\r\n\r\n";

    connected_ = true;
    if (!rawWriteAll(reinterpret_cast<const uint8_t*>(req.data()), req.size())) {
        close();
        errorOut = "WS upgrade write failed";
        return false;
    }

    std::string respHdr;
    respHdr.reserve(512);
    uint8_t ch = 0;
    while (respHdr.size() < 4096) {
        int r = rawReadExact(&ch, 1, 6000);
        if (r != 1) {
            close();
            errorOut = "WS upgrade read timed out";
            return false;
        }
        respHdr.push_back(static_cast<char>(ch));
        if (respHdr.size() >= 4 &&
            respHdr.compare(respHdr.size() - 4, 4, "\r\n\r\n") == 0) {
            break;
        }
    }

    if (respHdr.find(" 101 ") == std::string::npos) {
        size_t eol = respHdr.find('\r');
        std::string statusLine = (eol == std::string::npos) ? respHdr : respHdr.substr(0, eol);
        close();
        errorOut = "WS rejected: " + statusLine;
        return false;
    }

    return true;
}

void WsClient3DS::close() {
    connected_ = false;
    LightLock_Lock(&ioLock_);
    if (curl_) {
        curl_easy_cleanup(curl_);
        curl_ = nullptr;
    }
    sockFd_ = CURL_SOCKET_BAD;
    LightLock_Unlock(&ioLock_);
}

bool WsClient3DS::rawWriteAll(const uint8_t* data, size_t len) {
    // Serialize complete WebSocket frames across Core 0 (inputs) and Core 2 (ACKs/Pongs)
    // so CURLE_AGAIN partial writes never interleave RFC 6455 frame headers/payloads!
    LightLock_Lock(&writeLock_);
    size_t sentTotal = 0;
    u64 deadlineMs = osGetTime() + 4000ULL;
    bool ok = true;
    while (sentTotal < len) {
        size_t n = 0;
        LightLock_Lock(&ioLock_);
        if (!connected_ || !curl_) {
            LightLock_Unlock(&ioLock_);
            ok = false;
            break;
        }
        CURLcode rc = curl_easy_send(curl_, data + sentTotal, len - sentTotal, &n);
        curl_socket_t sfd = sockFd_;
        LightLock_Unlock(&ioLock_);

        if (rc == CURLE_OK) {
            sentTotal += n;
            continue;
        }
        if (rc == CURLE_AGAIN) {
            if (osGetTime() >= deadlineMs) { ok = false; break; }
            if (sfd != CURL_SOCKET_BAD) {
                struct pollfd pfd{};
                pfd.fd = static_cast<int>(sfd);
                pfd.events = POLLOUT;
                ::poll(&pfd, 1, 20);
            } else {
                svcSleepThread(2000000LL);
            }
            continue;
        }
        ok = false;
        break;
    }
    LightLock_Unlock(&writeLock_);
    return ok;
}

int WsClient3DS::rawReadExact(uint8_t* data, size_t len, int timeoutMs) {
    size_t got = 0;
    u64 deadlineMs = osGetTime() + static_cast<u64>(std::max(1, timeoutMs));
    while (got < len) {
        size_t n = 0;
        LightLock_Lock(&ioLock_);
        if (!connected_ || !curl_) {
            LightLock_Unlock(&ioLock_);
            return -1;
        }
        CURLcode rc = curl_easy_recv(curl_, data + got, len - got, &n);
        curl_socket_t sfd = sockFd_;
        LightLock_Unlock(&ioLock_);

        if (rc == CURLE_OK) {
            if (n == 0) return -1;
            got += n;
            continue;
        }
        if (rc == CURLE_AGAIN) {
            u64 nowMs = osGetTime();
            if (nowMs >= deadlineMs) {
                return (got == 0) ? 0 : -1;
            }
            int waitMs = static_cast<int>(std::min<u64>(20, deadlineMs - nowMs));
            if (sfd != CURL_SOCKET_BAD) {
                struct pollfd pfd{};
                pfd.fd = static_cast<int>(sfd);
                pfd.events = POLLIN;
                ::poll(&pfd, 1, std::max(1, waitMs));
            } else {
                svcSleepThread(static_cast<s64>(std::max(1, waitMs)) * 1000000LL);
            }
            continue;
        }
        return -1;
    }
    return 1;
}

bool WsClient3DS::sendFrame(uint8_t opcode, const uint8_t* payload, size_t len) {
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

    u64 t = svcGetSystemTick();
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

bool WsClient3DS::sendText(const std::string& text) {
    return sendFrame(0x1, reinterpret_cast<const uint8_t*>(text.data()), text.size());
}

bool WsClient3DS::sendBinary(const uint8_t* data, size_t len) {
    return sendFrame(0x2, data, len);
}

WsMessage WsClient3DS::recvMessage(int timeoutMs) {
    WsMessage msg;
    if (!connected_) {
        msg.type = WsMessageType::Closed;
        return msg;
    }

    uint8_t accumOpcode = 0;
    while (connected_) {
        uint8_t hdr[2];
        int r = rawReadExact(hdr, 2, msg.data.empty() ? timeoutMs : 2000);
        if (r == 0) {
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

        if (payLen > 2 * 1024 * 1024ULL) {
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

        if (opcode != 0x0) {
            accumOpcode = opcode;
        }
        msg.data.insert(msg.data.end(), frameData.begin(), frameData.end());

        if (fin) {
            msg.type = (accumOpcode == 0x1) ? WsMessageType::Text : WsMessageType::Binary;
            return msg;
        }
    }

    msg.type = WsMessageType::Closed;
    return msg;
}

} // namespace romm3ds

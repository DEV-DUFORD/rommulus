#pragma once

#include "romm3ds/streaming_protocol.hpp"
#include <3ds.h>
#include <curl/curl.h>
#include <cstdint>
#include <string>
#include <vector>

namespace romm3ds {

enum class WsMessageType {
    None,
    Text,
    Binary,
    Closed,
    Error
};

struct WsMessage {
    WsMessageType type = WsMessageType::None;
    std::vector<uint8_t> data;
};

// Native libcurl WebSocket client for Nintendo 3DS (reuses 3ds-curl's proven TLS stack!).
// Synchronizes curl_ws_send() / curl_ws_recv() via LightLock while polling outside the lock.
class WsClient3DS {
public:
    WsClient3DS();
    ~WsClient3DS();

    bool connect(
        const std::string& wsUrl,
        const std::string& subprotocols,
        const std::string& cookieHeader,
        const std::string& bearerToken,
        std::string& errorOut,
        bool allowInsecureTls = false
    );

    void close();
    bool isConnected() const { return connected_; }

    bool sendText(const std::string& text);
    bool sendBinary(const uint8_t* data, size_t len);

    // Reads one complete WebSocket message (blocking up to timeoutMs).
    // Returns WsMessageType::None on timeout with no error.
    WsMessage recvMessage(int timeoutMs = 100);

private:
    bool rawWriteAll(const uint8_t* data, size_t len);
    int rawReadExact(uint8_t* data, size_t len, int timeoutMs);
    bool sendFrame(uint8_t opcode, const uint8_t* payload, size_t len);

    volatile bool connected_ = false;
    CURL* curl_ = nullptr;
    curl_socket_t sockFd_ = CURL_SOCKET_BAD;
    LightLock ioLock_{};
    LightLock writeLock_{};
};

} // namespace romm3ds

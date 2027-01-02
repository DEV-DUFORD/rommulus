#include "webrtc_session_3ds.hpp"
#include "romm3ds/crypto_utils.hpp"
#include <nlohmann/json.hpp>

#include <arpa/inet.h>
#include <cerrno>
#include <cstdio>
#include <cstring>
#include <netdb.h>
#include <poll.h>
#include <sys/socket.h>
#include <unistd.h>

namespace romm3ds {

namespace {
using json = nlohmann::json;

void logRtc(const std::string& line) {
    FILE* f = std::fopen("sdmc:/3ds/rommulus/stream.log", "a");
    if (f) {
        std::fprintf(f, "[rtc] %s\n", line.c_str());
        std::fclose(f);
    }
}

// Monotonic 3DS osGetTime() DTLS timer (avoids newlib gettimeofday quirks)
struct DtlsTimer3DS {
    u64 startMs = 0;
    u32 intMs = 0;
    u32 finMs = 0;
};

void dtlsTimerSet(void* data, uint32_t intMs, uint32_t finMs) {
    auto* t = static_cast<DtlsTimer3DS*>(data);
    t->intMs = intMs;
    t->finMs = finMs;
    if (finMs != 0) {
        t->startMs = osGetTime();
    }
}

int dtlsTimerGet(void* data) {
    auto* t = static_cast<DtlsTimer3DS*>(data);
    if (t->finMs == 0) return -1;
    u64 elapsed = osGetTime() - t->startMs;
    if (elapsed >= t->finMs) return 2;
    if (elapsed >= t->intMs) return 1;
    return 0;
}

// Process-wide cached self-signed ECDSA P-256 DTLS certificate (generated once in ~250ms)
struct CachedDtlsIdentity {
    bool valid = false;
    mbedtls_pk_context key{};
    mbedtls_x509_crt cert{};
    std::string fingerprint; // "AA:BB:...:FF"
};
CachedDtlsIdentity gDtlsId;
DtlsTimer3DS gDtlsTimer;

std::string randomAlphaNum(size_t len) {
    static const char kChars[] = "abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789";
    std::string out;
    out.reserve(len);
    u64 s = svcGetSystemTick() ^ (static_cast<u64>(osGetTime()) << 17);
    for (size_t i = 0; i < len; ++i) {
        s = s * 6364136223846793005ULL + 1442695040888963407ULL;
        out.push_back(kChars[(s >> 32) % (sizeof(kChars) - 1)]);
    }
    return out;
}

std::string ipv4ToString(uint32_t addrNetOrder) {
    struct in_addr a{};
    a.s_addr = addrNetOrder;
    char buf[32] = {0};
    if (::inet_ntop(AF_INET, &a, buf, sizeof(buf))) return std::string(buf);
    return "127.0.0.1";
}

} // namespace

WebRtcTransport3DS::WebRtcTransport3DS() : udpBuf_(8192) {
    LightLock_Init(&dtlsWriteLock_);
    LightLock_Init(&sctpLock_);
    LightLock_Init(&rtcpSendLock_);
    LightLock_Init(&txQueueLock_);
}

WebRtcTransport3DS::~WebRtcTransport3DS() {
    close();
}

bool WebRtcTransport3DS::ensureCertificate(std::string& errorOut) {
    if (gDtlsId.valid) return true;

    mbedtls_entropy_context ent;
    mbedtls_ctr_drbg_context drbg;
    mbedtls_entropy_init(&ent);
    mbedtls_ctr_drbg_init(&drbg);
    const char* pers = "romm3ds_dtls_cert";
    int rc = mbedtls_ctr_drbg_seed(&drbg, mbedtls_entropy_func, &ent,
                                   reinterpret_cast<const unsigned char*>(pers), std::strlen(pers));
    if (rc != 0) {
        mbedtls_ctr_drbg_free(&drbg);
        mbedtls_entropy_free(&ent);
        errorOut = "DTLS cert RNG seed failed";
        return false;
    }

    mbedtls_pk_init(&gDtlsId.key);
    mbedtls_x509_crt_init(&gDtlsId.cert);

    rc = mbedtls_pk_setup(&gDtlsId.key, mbedtls_pk_info_from_type(MBEDTLS_PK_ECKEY));
    if (rc == 0) {
        rc = mbedtls_ecp_gen_key(MBEDTLS_ECP_DP_SECP256R1, mbedtls_pk_ec(gDtlsId.key),
                                 mbedtls_ctr_drbg_random, &drbg);
    }
    if (rc != 0) {
        mbedtls_pk_free(&gDtlsId.key);
        mbedtls_ctr_drbg_free(&drbg);
        mbedtls_entropy_free(&ent);
        errorOut = "ECDSA P-256 keygen failed";
        return false;
    }

    mbedtls_x509write_cert crt;
    mbedtls_x509write_crt_init(&crt);
    mbedtls_x509write_crt_set_version(&crt, MBEDTLS_X509_CRT_VERSION_3);
    mbedtls_x509write_crt_set_md_alg(&crt, MBEDTLS_MD_SHA256);
    mbedtls_x509write_crt_set_subject_key(&crt, &gDtlsId.key);
    mbedtls_x509write_crt_set_issuer_key(&crt, &gDtlsId.key);
    mbedtls_x509write_crt_set_subject_name(&crt, "CN=RomMulus3DS");
    mbedtls_x509write_crt_set_issuer_name(&crt, "CN=RomMulus3DS");
    mbedtls_mpi serial;
    mbedtls_mpi_init(&serial);
    mbedtls_mpi_lset(&serial, 0x33445301);
    mbedtls_x509write_crt_set_serial(&crt, &serial);
    mbedtls_x509write_crt_set_validity(&crt, "20100101000000", "20391231235959");

    uint8_t derBuf[2048];
    int derLen = mbedtls_x509write_crt_der(&crt, derBuf, sizeof(derBuf), mbedtls_ctr_drbg_random, &drbg);
    mbedtls_mpi_free(&serial);
    mbedtls_x509write_crt_free(&crt);
    mbedtls_ctr_drbg_free(&drbg);
    mbedtls_entropy_free(&ent);

    if (derLen <= 0) {
        mbedtls_pk_free(&gDtlsId.key);
        errorOut = "X.509 DER cert write failed";
        return false;
    }

    // mbedtls_x509write_crt_der writes right-aligned at the end of derBuf!
    const uint8_t* derStart = derBuf + sizeof(derBuf) - derLen;
    if (mbedtls_x509_crt_parse_der(&gDtlsId.cert, derStart, static_cast<size_t>(derLen)) != 0) {
        mbedtls_pk_free(&gDtlsId.key);
        errorOut = "X.509 DER parse failed";
        return false;
    }

    auto sha = Sha256Hasher::hash(derStart, static_cast<size_t>(derLen));
    char fp[96];
    size_t pos = 0;
    for (size_t i = 0; i < 32; ++i) {
        pos += static_cast<size_t>(std::snprintf(fp + pos, sizeof(fp) - pos, i == 0 ? "%02X" : ":%02X", sha[i]));
    }
    gDtlsId.fingerprint = fp;
    gDtlsId.valid = true;
    logRtc("cert ok fp=" + gDtlsId.fingerprint.substr(0, 23) + "...");
    return true;
}

bool WebRtcTransport3DS::initUdpSocket(std::string& errorOut) {
    if (udpFd_ >= 0) {
        ::close(udpFd_);
        udpFd_ = -1;
    }

    udpFd_ = ::socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
    if (udpFd_ < 0) {
        errorOut = "Failed creating UDP socket";
        return false;
    }

    // Keep SO_RCVBUF <= 64KB: setting 512KB overflows Nintendo 3DS socket sysmodule's internal 512KB buffer!
    int rcvBuf = 64 * 1024;
    ::setsockopt(udpFd_, SOL_SOCKET, SO_RCVBUF, &rcvBuf, sizeof(rcvBuf));

    // Nintendo 3DS soc:U rejects bind() with port 0; explicitly bind a free port in 41200..45200!
    uint16_t basePort = static_cast<uint16_t>(41200u + (svcGetSystemTick() % 4000u));
    bool boundOk = false;
    uint16_t chosenPort = 0;
    for (int attempt = 0; attempt < 32; ++attempt) {
        uint16_t tryPort = static_cast<uint16_t>(basePort + attempt);
        sockaddr_in bindAddr{};
        bindAddr.sin_family = AF_INET;
        bindAddr.sin_addr.s_addr = htonl(INADDR_ANY);
        bindAddr.sin_port = htons(tryPort);
        if (::bind(udpFd_, reinterpret_cast<sockaddr*>(&bindAddr), sizeof(bindAddr)) == 0) {
            boundOk = true;
            chosenPort = tryPort;
            break;
        }
    }
    if (!boundOk) {
        int e = errno;
        ::close(udpFd_);
        udpFd_ = -1;
        errorOut = "UDP bind failed (errno=" + std::to_string(e) + ")";
        return false;
    }
    localUdpPort_ = chosenPort;

    // Discover our 3DS's real LAN IP via libctru gethostid()
    uint32_t hid = static_cast<uint32_t>(::gethostid());
    if (hid != 0 && hid != 0xFFFFFFFFu) {
        localIp_ = ipv4ToString(hid);
    } else {
        localIp_ = "127.0.0.1";
    }
    logRtc("udp local=" + localIp_ + ":" + std::to_string(localUdpPort_));
    return true;
}

bool WebRtcTransport3DS::sendUdpTo(const uint8_t* data, size_t len, const sockaddr_in& dst) {
    if (udpFd_ < 0 || !data || len == 0) return false;
    ssize_t ret = ::sendto(udpFd_, data, len, 0, reinterpret_cast<const sockaddr*>(&dst), sizeof(dst));
    return ret == static_cast<ssize_t>(len);
}

void WebRtcTransport3DS::handleSignalingText(const std::string& text) {
    if (text == "HELLO") {
        helloAcked_ = true;
        logRtc("sig HELLO -> SESSION server");
        sigWs_.sendText("SESSION server");
        return;
    }
    if (text.rfind("SESSION_OK ", 0) == 0) {
        serverPeerId_ = text.substr(11);
        while (!serverPeerId_.empty() && (serverPeerId_.back() == '\r' || serverPeerId_.back() == '\n' || serverPeerId_.back() == ' ')) {
            serverPeerId_.pop_back();
        }
        logRtc("sig SESSION_OK peer=" + serverPeerId_);
        return;
    }
    if (text.rfind("ERROR ", 0) == 0) {
        std::string msg = text.substr(6);
        logRtc("sig ERROR: " + msg);
        if (msg.find("peer server not found") != std::string::npos) {
            svcSleepThread(500000000LL);
            sigWs_.sendText("SESSION server");
        }
        return;
    }

    size_t sp = text.find(' ');
    if (sp == std::string::npos) return;
    std::string peer = text.substr(0, sp);
    if (serverPeerId_.empty()) serverPeerId_ = peer;
    auto doc = json::parse(text.substr(sp + 1), nullptr, false);
    if (doc.is_discarded() || !doc.is_object()) return;

    if (doc.contains("sdp") && doc["sdp"].is_object()) {
        std::string type = doc["sdp"].value("type", "");
        std::string sdp = doc["sdp"].value("sdp", "");
        if (type == "offer" && !sdp.empty()) {
            if (webrtc::parseSdpOffer(sdp, offer_)) {
                gotOffer_ = true;
                for (const auto& c : offer_.candidates) {
                    remoteCandidates_.push_back(c);
                }
                logRtc("offer parsed: h264Pt=" + std::to_string(offer_.videoH264Pt) +
                       " opusPt=" + std::to_string(offer_.audioOpusPt) +
                       " sctp=" + std::to_string(offer_.sctpPort) +
                       " cands=" + std::to_string(offer_.candidates.size()));
            }
        }
    } else if (doc.contains("ice") && doc["ice"].is_object()) {
        std::string candStr = doc["ice"].value("candidate", "");
        webrtc::IceCandidate c;
        if (!candStr.empty() && webrtc::parseIceCandidateLine(candStr, c)) {
            c.sdpMid = doc["ice"].value("sdpMid", "");
            c.sdpMLineIndex = doc["ice"].value("sdpMLineIndex", 0);
            remoteCandidates_.push_back(c);
            logRtc("trickle cand: " + c.ip + ":" + std::to_string(c.port) + " (" + c.type + ")");
        }
    }
}

void WebRtcTransport3DS::drainSignalingMessages() {
    while (sigWs_.isConnected()) {
        WsMessage m = sigWs_.recvMessage(5);
        if (m.type == WsMessageType::Text) {
            std::string t(reinterpret_cast<const char*>(m.data.data()), m.data.size());
            handleSignalingText(t);
        } else {
            break;
        }
    }
}

void WebRtcTransport3DS::sendStunChecks() {
    if ((!hasPeerAddr_ && remoteCandidates_.empty()) || !gotOffer_) return;
    std::array<uint8_t, 12> tx{};
    u64 tick = svcGetSystemTick();
    for (int i = 0; i < 12; ++i) {
        tick = tick * 6364136223846793005ULL + 1442695040888963407ULL;
        tx[i] = static_cast<uint8_t>((tick >> 32) & 0xFF);
    }
    lastStunTxId_ = tx;
    hasLastStunTxId_ = true;

    // Once ICE is nominated, send keepalives ONLY to the nominated peerAddr_ (without USE-CANDIDATE)
    // so we never accidentally re-nominate a secondary candidate or drop peer-reflexive NAT pinholes!
    if (iceNominated_ && hasPeerAddr_) {
        auto keepalive = webrtc::buildStunBindingRequest(
            tx, offer_.remoteUfrag, localUfrag_, offer_.remotePwd,
            iceTieBreaker_, /*controlling=*/iceControlling_, /*useCandidate=*/false
        );
        sendUdpTo(keepalive.data(), keepalive.size(), peerAddr_);
        lastStunCheckMs_ = osGetTime();
        return;
    }

    auto req = webrtc::buildStunBindingRequest(
        tx, offer_.remoteUfrag, localUfrag_, offer_.remotePwd,
        iceTieBreaker_, /*controlling=*/iceControlling_, /*useCandidate=*/iceControlling_
    );

    auto isPrivateLanIp = [](const std::string& ip) {
        return ip.rfind("10.", 0) == 0 || ip.rfind("192.168.", 0) == 0 ||
               ip.rfind("172.16.", 0) == 0 || ip.rfind("172.17.", 0) == 0 ||
               ip.rfind("172.18.", 0) == 0 || ip.rfind("172.19.", 0) == 0 ||
               ip.rfind("172.2", 0) == 0 || ip.rfind("172.30.", 0) == 0 || ip.rfind("172.31.", 0) == 0;
    };

    // For the first 500ms of ICE, probe direct LAN host candidates first (zero NAT hairpin!)
    bool lanOnlyWindow = !iceNominated_ && iceStartMs_ != 0 && (osGetTime() - iceStartMs_) < 500;
    bool sentAny = false;
    bool probedPeerAddr = false;
    for (int pass = 0; pass < 2; ++pass) {
        for (const auto& c : remoteCandidates_) {
            if (pass == 0 && lanOnlyWindow && !(c.type == "host" && isPrivateLanIp(c.ip))) continue;
            if (pass == 1 && sentAny) break;
            sockaddr_in dst{};
            dst.sin_family = AF_INET;
            dst.sin_port = htons(c.port);
            if (::inet_pton(AF_INET, c.ip.c_str(), &dst.sin_addr) == 1) {
                if (hasPeerAddr_ && dst.sin_addr.s_addr == peerAddr_.sin_addr.s_addr && dst.sin_port == peerAddr_.sin_port) {
                    probedPeerAddr = true;
                }
                sendUdpTo(req.data(), req.size(), dst);
                sentAny = true;
            }
        }
        if (sentAny || !lanOnlyWindow) break;
    }
    // Also probe peer-reflexive (prflx) peerAddr_ learned from an inbound STUN check if not in remoteCandidates_
    if (hasPeerAddr_ && !probedPeerAddr) {
        sendUdpTo(req.data(), req.size(), peerAddr_);
    }
    lastStunCheckMs_ = osGetTime();
}

int WebRtcTransport3DS::dtlsBioSend(void* ctx, const unsigned char* buf, size_t len) {
    auto* self = static_cast<WebRtcTransport3DS*>(ctx);
    if (!self || !self->hasPeerAddr_) return MBEDTLS_ERR_SSL_INTERNAL_ERROR;
    if (!self->sendUdpTo(buf, len, self->peerAddr_)) return MBEDTLS_ERR_SSL_WANT_WRITE;
    return static_cast<int>(len);
}

int WebRtcTransport3DS::dtlsBioRecv(void* ctx, unsigned char* buf, size_t len) {
    auto* self = static_cast<WebRtcTransport3DS*>(ctx);
    if (!self || self->dtlsRxQueue_.empty()) return MBEDTLS_ERR_SSL_WANT_READ;
    auto pkt = std::move(self->dtlsRxQueue_.front());
    self->dtlsRxQueue_.pop_front();
    size_t copyLen = std::min(len, pkt.size());
    std::memcpy(buf, pkt.data(), copyLen);
    return static_cast<int>(copyLen);
}

int WebRtcTransport3DS::dtlsBioRecvTimeout(void* ctx, unsigned char* buf, size_t len, uint32_t timeoutMs) {
    auto* self = static_cast<WebRtcTransport3DS*>(ctx);
    if (!self) return MBEDTLS_ERR_SSL_INTERNAL_ERROR;
    if (!self->dtlsRxQueue_.empty()) return dtlsBioRecv(ctx, buf, len);

    u64 deadline = osGetTime() + timeoutMs;
    while (osGetTime() < deadline) {
        struct pollfd pfd{};
        pfd.fd = self->udpFd_;
        pfd.events = POLLIN;
        u64 rem = deadline - osGetTime();
        int pret = ::poll(&pfd, 1, static_cast<int>(std::min<u64>(rem, 40)));
        if (pret > 0) {
            sockaddr_in from{};
            socklen_t flen = sizeof(from);
            ssize_t n = ::recvfrom(self->udpFd_, self->udpBuf_.data(), self->udpBuf_.size(), 0, reinterpret_cast<sockaddr*>(&from), &flen);
            if (n > 0 && static_cast<size_t>(n) <= self->udpBuf_.size()) {
                uint8_t first = self->udpBuf_[0];
                if (first <= 3) {
                    auto stun = webrtc::parseStunPacket(self->udpBuf_.data(), static_cast<size_t>(n));
                    if (stun.type == webrtc::StunPacketType::BindingRequest) {
                        auto resp = webrtc::buildStunBindingResponse(
                            stun.txId, ntohl(from.sin_addr.s_addr), ntohs(from.sin_port), self->localPwd_
                        );
                        self->sendUdpTo(resp.data(), resp.size(), from);
                    }
                } else if (first >= 20 && first <= 63) {
                    size_t copyLen = std::min<size_t>(len, static_cast<size_t>(n));
                    std::memcpy(buf, self->udpBuf_.data(), copyLen);
                    return static_cast<int>(copyLen);
                }
            }
        }
    }
    return MBEDTLS_ERR_SSL_TIMEOUT;
}

int WebRtcTransport3DS::dtlsExportKeysCb(
    void* pExpkey,
    const unsigned char* ms,
    const unsigned char* /*kb*/,
    size_t /*maclen*/,
    size_t /*keylen*/,
    size_t /*ivlen*/,
    const unsigned char clientRandom[32],
    const unsigned char serverRandom[32],
    mbedtls_tls_prf_types tlsPrfType
) {
    auto* self = static_cast<WebRtcTransport3DS*>(pExpkey);
    if (!self) return 0;

    unsigned char randBytes[64];
    std::memcpy(randBytes, clientRandom, 32);
    std::memcpy(randBytes + 32, serverRandom, 32);

    const char* label = "EXTRACTOR-dtls_srtp";
    int rc = mbedtls_ssl_tls_prf(
        tlsPrfType, ms, 48, label, randBytes, sizeof(randBytes),
        self->srtpKeyBlock_, sizeof(self->srtpKeyBlock_)
    );
    if (rc == 0) {
        self->srtpKeysExported_ = true;
    }
    return 0;
}

bool WebRtcTransport3DS::runDtlsHandshake(std::string& errorOut, const WebRtcProgressFn& progress) {
    mbedtls_ssl_init(&ssl_);
    mbedtls_ssl_config_init(&conf_);
    mbedtls_entropy_init(&entropy_);
    mbedtls_ctr_drbg_init(&ctrDrbg_);
    dtlsInited_ = true;

    const char* pers = "romm3ds_dtls_srtp";
    if (mbedtls_ctr_drbg_seed(&ctrDrbg_, mbedtls_entropy_func, &entropy_,
                              reinterpret_cast<const unsigned char*>(pers), std::strlen(pers)) != 0) {
        errorOut = "DTLS DRBG seed failed";
        return false;
    }

    const bool actAsServer = (offer_.remoteSetup == "active");
    if (mbedtls_ssl_config_defaults(&conf_,
                                    actAsServer ? MBEDTLS_SSL_IS_SERVER : MBEDTLS_SSL_IS_CLIENT,
                                    MBEDTLS_SSL_TRANSPORT_DATAGRAM, MBEDTLS_SSL_PRESET_DEFAULT) != 0) {
        errorOut = "DTLS config defaults failed";
        return false;
    }
    mbedtls_ssl_conf_authmode(&conf_, MBEDTLS_SSL_VERIFY_NONE);
    mbedtls_ssl_conf_rng(&conf_, mbedtls_ctr_drbg_random, &ctrDrbg_);
    mbedtls_ssl_conf_read_timeout(&conf_, 3000);
    mbedtls_ssl_conf_handshake_timeout(&conf_, 400, 4000);

    static const mbedtls_ssl_srtp_profile kSrtpProfiles[] = {
        MBEDTLS_TLS_SRTP_AES128_CM_HMAC_SHA1_80,
        MBEDTLS_TLS_SRTP_UNSET
    };
    mbedtls_ssl_conf_dtls_srtp_protection_profiles(&conf_, kSrtpProfiles);
    mbedtls_ssl_conf_own_cert(&conf_, &gDtlsId.cert, &gDtlsId.key);
    mbedtls_ssl_conf_export_keys_ext_cb(&conf_, dtlsExportKeysCb, this);
    if (actAsServer) {
        // WebRTC validates peer reachability via ICE; disable mbedTLS HelloVerifyRequest dummy cookie callbacks
        // (which otherwise unconditionally fail with MBEDTLS_ERR_SSL_FEATURE_UNAVAILABLE = -0x7080!).
        mbedtls_ssl_conf_dtls_cookies(&conf_, nullptr, nullptr, nullptr);
    }

    if (mbedtls_ssl_setup(&ssl_, &conf_) != 0) {
        errorOut = "DTLS ssl_setup failed";
        return false;
    }
    mbedtls_ssl_set_mtu(&ssl_, 1200);
    mbedtls_ssl_set_timer_cb(&ssl_, &gDtlsTimer, dtlsTimerSet, dtlsTimerGet);
    mbedtls_ssl_set_bio(&ssl_, this, dtlsBioSend, dtlsBioRecv, dtlsBioRecvTimeout);

    srtpKeysExported_ = false;
    bool handshakeDone = false;
    u64 hsDeadline = osGetTime() + 10000ULL;
    while (osGetTime() < hsDeadline) {
        if (progress && !progress("DTLS-SRTP handshake...", 0.94f, "Securing H.264/Opus UDP")) {
            errorOut = "Cancelled";
            return false;
        }
        int rc = mbedtls_ssl_handshake(&ssl_);
        if (rc == 0) {
            handshakeDone = true;
            break;
        }
        if (rc == MBEDTLS_ERR_SSL_WANT_READ || rc == MBEDTLS_ERR_SSL_WANT_WRITE) {
            continue;
        }
        if (rc == MBEDTLS_ERR_SSL_TIMEOUT) {
            errorOut = "DTLS handshake timed out";
            logRtc(errorOut);
            return false;
        }
        char hex[32];
        std::snprintf(hex, sizeof(hex), "-0x%04X", -rc);
        errorOut = std::string("DTLS handshake failed (") + hex + ")";
        logRtc(errorOut);
        return false;
    }

    if (!handshakeDone) {
        errorOut = "DTLS handshake deadline exceeded";
        logRtc(errorOut);
        return false;
    }

    // RFC 8122 §5 / RFC 8827: Verify peer DTLS certificate SHA-256 fingerprint against SDP a=fingerprint:sha-256
    if (!offer_.remoteFingerprint.empty()) {
        const mbedtls_x509_crt* peerCert = mbedtls_ssl_get_peer_cert(&ssl_);
        if (!peerCert || !peerCert->raw.p || peerCert->raw.len == 0) {
            errorOut = "DTLS peer provided no certificate";
            logRtc(errorOut);
            return false;
        }
        auto digest = Sha256Hasher::hash(peerCert->raw.p, peerCert->raw.len);
        std::string actualFp;
        actualFp.reserve(95);
        static const char kHex[] = "0123456789ABCDEF";
        for (size_t i = 0; i < digest.size(); ++i) {
            if (i > 0) actualFp.push_back(':');
            actualFp.push_back(kHex[(digest[i] >> 4) & 0x0F]);
            actualFp.push_back(kHex[digest[i] & 0x0F]);
        }
        std::string expectedFp;
        expectedFp.reserve(offer_.remoteFingerprint.size());
        for (char c : offer_.remoteFingerprint) {
            if (c >= 'a' && c <= 'z') expectedFp.push_back(static_cast<char>(c - 'a' + 'A'));
            else if (c != ' ' && c != '\r' && c != '\n') expectedFp.push_back(c);
        }
        uint8_t fpDiff = (actualFp.size() == expectedFp.size()) ? 0u : 1u;
        size_t cmpLen = std::min(actualFp.size(), expectedFp.size());
        for (size_t i = 0; i < cmpLen; ++i) {
            fpDiff |= static_cast<uint8_t>(actualFp[i] ^ expectedFp[i]);
        }
        if (fpDiff != 0) {
            errorOut = "DTLS peer certificate fingerprint mismatch";
            logRtc(errorOut);
            return false;
        }
    }

    if (!srtpKeysExported_) {
        errorOut = "DTLS finished without SRTP keys";
        logRtc(errorOut);
        return false;
    }

    // RFC 5764 §4.2: client_write_key(16), server_write_key(16), client_write_salt(14), server_write_salt(14)
    if (actAsServer) {
        srtpSend_.init(srtpKeyBlock_ + 16, srtpKeyBlock_ + 46);
        srtpRecv_.init(srtpKeyBlock_ + 0,  srtpKeyBlock_ + 32);
    } else {
        srtpSend_.init(srtpKeyBlock_ + 0,  srtpKeyBlock_ + 32);
        srtpRecv_.init(srtpKeyBlock_ + 16, srtpKeyBlock_ + 46);
    }

    // Switch DTLS BIO to non-blocking reads for main UDP pump and disarm the handshake read_timeout
    // so pausing >3s without incoming DTLS/SCTP traffic never triggers MBEDTLS_ERR_SSL_TIMEOUT (-0x6800)!
    mbedtls_ssl_set_bio(&ssl_, this, dtlsBioSend, dtlsBioRecv, nullptr);
    mbedtls_ssl_conf_read_timeout(&conf_, 0);
    dtlsTimerSet(&gDtlsTimer, 0, 0);
    dtlsReady_ = true;
    logRtc("DTLS-SRTP ready! peer=" + ipv4ToString(peerAddr_.sin_addr.s_addr) + ":" + std::to_string(ntohs(peerAddr_.sin_port)));
    return true;
}

bool WebRtcTransport3DS::connect(
    const std::string& roomUrl,
    const WebstationSessionContext& ctx,
    const std::string& cookieHeader,
    const std::string& bearerToken,
    int width,
    int height,
    int bitrateKbps,
    int targetFps,
    std::string& errorOut,
    const WebRtcProgressFn& progress,
    bool isJoiner,
    bool allowInsecureTls,
    bool softwareBaseline,
    int audioMaxRateHz,
    int audioBitrateBps
) {
    close();
    lastDisconnectReason_.clear();
    targetW_ = width;
    targetH_ = height;
    targetBitrateKbps_ = bitrateKbps;
    targetFps_ = (targetFps <= 30) ? 30 : 60;
    isJoiner_ = isJoiner;
    softwareBaseline_ = softwareBaseline;
    audioMaxRateHz_ = audioMaxRateHz;
    audioBitrateBps_ = audioBitrateBps;
    // RFC 8445 §6.1.1: SDP answerer starts as ICE CONTROLLED with a random 64-bit tie-breaker
    iceControlling_ = false;
    hasLastStunTxId_ = false;
    u64 seed = svcGetSystemTick() ^ (osGetTime() * 0x9E3779B97F4A7C15ULL);
    seed = seed * 6364136223846793005ULL + 1442695040888963407ULL;
    iceTieBreaker_ = seed ^ (seed >> 17);

    if (progress && !progress("Generating DTLS certificate...", 0.87f, "ECDSA P-256")) {
        errorOut = "Cancelled";
        return false;
    }
    if (!ensureCertificate(errorOut)) return false;
    if (!initUdpSocket(errorOut)) return false;

    localUfrag_ = randomAlphaNum(6);
    localPwd_ = randomAlphaNum(24);
    h264Dep_.reset();
    for (int i = 0; i < kReorderSlots; ++i) reorderBuf_[i].occupied = false;
    hasNextVideoSeq_ = false;
    gapStartedMs_ = 0;
    nackSentForGap_ = false;
    videoDropCount_ = 0;
    nackSentCount_ = 0;
    sctp_.reset(5000, 5000);
    sentSctpInit_ = false;
    sentInitialSettings_ = false;
    sentFollowupSettings_ = false;
    dcOpenedMs_ = 0;

    std::string sigUrl = webrtc::buildSignalingWsUrl(roomUrl, ctx.iframeSrc);
    logRtc("sigUrl=" + sigUrl);
    if (progress && !progress("Connecting WebRTC signaling...", 0.89f, "TLS WebSocket")) {
        errorOut = "Cancelled";
        return false;
    }
    if (!sigWs_.connect(sigUrl, "", cookieHeader, bearerToken, errorOut, allowInsecureTls)) {
        logRtc("sigWs connect failed: " + errorOut);
        close();
        return false;
    }

    // Connect ws/room for multiplayer presence so the host sees this New 3DS and can assign P2-P4!
    if (isJoiner || ctx.multiplayer) {
        std::string roomWsUrl = streaming::buildRoomWsUrl(roomUrl, ctx.userToken);
        std::string roomErr;
        if (!roomWsUrl.empty()) {
            if (!roomWs_.connect(roomWsUrl, "", cookieHeader, bearerToken, roomErr, allowInsecureTls)) {
                logRtc("roomWs non-fatal connect error: " + roomErr);
            } else {
                logRtc("roomWs connected!");
            }
        }
    }

    json hello = {
        {"client_type", isJoiner ? "viewer" : "controller"},
        {"client_slot", isJoiner ? -1 : 1},
        {"client_strict_viewer", isJoiner},
        {"client_token", ctx.userToken},
        {"display_id", "primary"},
        {"display_position", "right"},
        {"page_size", {width, height}}
    };
    sigWs_.sendText("HELLO client " + hello.dump());

    // Wait for server SDP offer (up to 12s)
    u64 offerDeadline = osGetTime() + 12000ULL;
    while (osGetTime() < offerDeadline && !gotOffer_) {
        if (progress && !progress("Negotiating WebRTC SDP...", 0.91f, "Waiting for offer")) {
            close();
            errorOut = "Cancelled";
            return false;
        }
        WsMessage m = sigWs_.recvMessage(100);
        if (m.type == WsMessageType::Text) {
            handleSignalingText(std::string(reinterpret_cast<const char*>(m.data.data()), m.data.size()));
        } else if (m.type == WsMessageType::Closed || m.type == WsMessageType::Error) {
            close();
            errorOut = "WebRTC signaling closed before SDP offer";
            return false;
        }
    }
    if (!gotOffer_) {
        close();
        errorOut = "Timed out waiting for WebRTC SDP offer";
        return false;
    }

    sctp_.reset(static_cast<uint16_t>(offer_.sctpPort), static_cast<uint16_t>(offer_.sctpPort));

    if (audioMaxRateHz_ > 0 && audioBitrateBps_ > 0) {
        webrtc::configureMonoAudioFmtp(offer_, audioMaxRateHz_, audioBitrateBps_);
    }

    // Send SDP Answer + our host UDP candidate
    std::string ansSdp = webrtc::buildSdpAnswer(
        offer_, localUfrag_, localPwd_, gDtlsId.fingerprint, localIp_, localUdpPort_
    );
    std::string peer = serverPeerId_.empty() ? "server" : serverPeerId_;
    json ansMsg = {{"sdp", {{"type", "answer"}, {"sdp", ansSdp}}}};
    sigWs_.sendText(peer + " " + ansMsg.dump());

    std::string hostCand = "candidate:1 1 udp 2130706431 " + localIp_ + " " + std::to_string(localUdpPort_) + " typ host";
    json iceMsg = {{"ice", {
        {"candidate", hostCand},
        {"sdpMLineIndex", 0},
        {"sdpMid", offer_.firstMid.empty() ? "video0" : offer_.firstMid}
    }}};
    sigWs_.sendText(peer + " " + iceMsg.dump());
    sentAnswer_ = true;
    logRtc("answer + host cand sent");

    // ICE connectivity check loop (up to 8s)
    iceStartMs_ = osGetTime();
    u64 iceDeadline = iceStartMs_ + 8000ULL;
    while (osGetTime() < iceDeadline && !iceNominated_) {
        if (progress && !progress("Connecting WebRTC ICE...", 0.92f,
                                  "Candidates: " + std::to_string(remoteCandidates_.size()))) {
            close();
            errorOut = "Cancelled";
            return false;
        }
        drainSignalingMessages();
        if (osGetTime() - lastStunCheckMs_ >= 150) {
            sendStunChecks();
        }

        struct pollfd pfd{};
        pfd.fd = udpFd_;
        pfd.events = POLLIN;
        if (::poll(&pfd, 1, 50) > 0) {
            sockaddr_in from{};
            socklen_t flen = sizeof(from);
            ssize_t n = ::recvfrom(udpFd_, udpBuf_.data(), udpBuf_.size(), 0, reinterpret_cast<sockaddr*>(&from), &flen);
            if (n > 0 && static_cast<size_t>(n) <= udpBuf_.size()) {
                uint8_t first = udpBuf_[0];
                if (first <= 3) {
                    auto stun = webrtc::parseStunPacket(udpBuf_.data(), static_cast<size_t>(n));
                    if (stun.type == webrtc::StunPacketType::BindingRequest) {
                        auto resp = webrtc::buildStunBindingResponse(
                            stun.txId, ntohl(from.sin_addr.s_addr), ntohs(from.sin_port), localPwd_
                        );
                        sendUdpTo(resp.data(), resp.size(), from);
                        peerAddr_ = from;
                        hasPeerAddr_ = true;
                        // Reply to server's check AND send our check back immediately
                        sendStunChecks();
                    } else if (stun.type == webrtc::StunPacketType::BindingSuccessResponse) {
                        peerAddr_ = from;
                        hasPeerAddr_ = true;
                        iceNominated_ = true;
                        logRtc("ICE nominated peer=" + ipv4ToString(from.sin_addr.s_addr) + ":" + std::to_string(ntohs(from.sin_port)));
                    } else if (stun.type == webrtc::StunPacketType::BindingErrorResponse) {
                        // RFC 8445 §7.2.5.1: Only flip role on 487 Role Conflict matching our latest txId
                        // (prevents flip-flopping on multi-candidate 487 bursts and non-487 STUN error storms!)
                        if (stun.errorCode == 487 && hasLastStunTxId_ && stun.txId == lastStunTxId_) {
                            iceControlling_ = !iceControlling_;
                            logRtc(std::string("ICE 487 role conflict -> flipping to ") + (iceControlling_ ? "CONTROLLING" : "CONTROLLED"));
                            sendStunChecks();
                        }
                    }
                } else if (first >= 20 && first <= 63) {
                    // Server already initiated DTLS after our STUN check!
                    peerAddr_ = from;
                    hasPeerAddr_ = true;
                    iceNominated_ = true;
                    dtlsRxQueue_.emplace_back(udpBuf_.data(), udpBuf_.data() + n);
                }
            }
        }
    }

    if (!hasPeerAddr_) {
        close();
        errorOut = "WebRTC ICE failed (" + std::to_string(remoteCandidates_.size()) + " server cands)";
        logRtc(errorOut);
        return false;
    }

    if (!runDtlsHandshake(errorOut, progress)) {
        close();
        return false;
    }

    // Request an instant IDR keyframe + start SCTP DataChannel association!
    sendPliKeyframeRequest();
    auto sctpInit = sctp_.buildInit();
    sendDtlsPacket(sctpInit);
    sentSctpInit_ = true;
    lastPliMs_ = osGetTime();
    lastRrMs_ = osGetTime();
    lastSctpInitMs_ = osGetTime();
    sctpAssociatedMs_ = 0;
    return true;
}

void WebRtcTransport3DS::close() {
    dtlsReady_ = false;
    roomWs_.close();
    sigWs_.close();
    if (dtlsInited_) {
        mbedtls_ssl_free(&ssl_);
        mbedtls_ssl_config_free(&conf_);
        mbedtls_ctr_drbg_free(&ctrDrbg_);
        mbedtls_entropy_free(&entropy_);
        dtlsInited_ = false;
    }
    if (udpFd_ >= 0) {
        ::close(udpFd_);
        udpFd_ = -1;
    }
    dtlsRxQueue_.clear();
    LightLock_Lock(&txQueueLock_);
    pendingTxTexts_.clear();
    pendingPli_ = false;
    LightLock_Unlock(&txQueueLock_);
    remoteCandidates_.clear();
    hasPeerAddr_ = false;
    iceNominated_ = false;
    gotOffer_ = false;
    sentAnswer_ = false;
    helloAcked_ = false;
    serverPeerId_.clear();
}

void WebRtcTransport3DS::sendDtlsPacket(const std::vector<uint8_t>& pkt) {
    if (!dtlsReady_ || pkt.empty()) return;
    LightLock_Lock(&dtlsWriteLock_);
    if (dtlsReady_) {
        mbedtls_ssl_write(&ssl_, pkt.data(), pkt.size());
    }
    LightLock_Unlock(&dtlsWriteLock_);
}

bool WebRtcTransport3DS::enqueueControlText(std::string text) {
    if (!dtlsReady_ || text.empty()) return false;
    LightLock_Lock(&txQueueLock_);
    // Coalesce unsent gamepad axis/button/heartbeat commands so stale stick positions never pile up!
    if (text.rfind("js,a,", 0) == 0 || text.rfind("js,b,", 0) == 0) {
        // Prefix through the 4th comma: e.g. "js,a,0,0," or "js,b,0,12,"
        size_t pos = 0;
        int commas = 0;
        for (; pos < text.size() && commas < 4; ++pos) {
            if (text[pos] == ',') ++commas;
        }
        if (commas == 4) {
            for (auto& existing : pendingTxTexts_) {
                if (existing.size() >= pos && existing.compare(0, pos, text, 0, pos) == 0) {
                    existing = std::move(text);
                    LightLock_Unlock(&txQueueLock_);
                    return true;
                }
            }
        }
    } else if (text.rfind("js,hb,", 0) == 0) {
        for (const auto& existing : pendingTxTexts_) {
            if (existing == text) {
                LightLock_Unlock(&txQueueLock_);
                return true;
            }
        }
    }
    if (pendingTxTexts_.size() >= 64) {
        pendingTxTexts_.pop_front();
    }
    pendingTxTexts_.push_back(std::move(text));
    LightLock_Unlock(&txQueueLock_);
    return true;
}

void WebRtcTransport3DS::enqueuePliKeyframeRequest() {
    if (!dtlsReady_) return;
    LightLock_Lock(&txQueueLock_);
    pendingPli_ = true;
    LightLock_Unlock(&txQueueLock_);
}

std::string WebRtcTransport3DS::lastDisconnectReason() const {
    return lastDisconnectReason_;
}

bool WebRtcTransport3DS::sendDataChannelText(const std::string& text) {
    if (!dtlsReady_) return false;
    LightLock_Lock(&sctpLock_);
    if (!sctp_.isChannelOpen()) {
        LightLock_Unlock(&sctpLock_);
        return false;
    }
    auto pkt = sctp_.buildSendText(text);
    LightLock_Unlock(&sctpLock_);
    if (pkt.empty()) return false;
    sendDtlsPacket(pkt);
    return true;
}

void WebRtcTransport3DS::sendPliKeyframeRequest() {
    if (!dtlsReady_ || !hasPeerAddr_) return;
    LightLock_Lock(&rtcpSendLock_);
    if (srtpSend_.isReady()) {
        uint32_t mediaSsrc = offer_.videoSsrc != 0 ? offer_.videoSsrc : 0;
        auto pli = webrtc::buildRtcpPli(localRtcpSsrc_, mediaSsrc);
        auto srtcp = srtpSend_.protectRtcp(pli.data(), pli.size());
        if (!srtcp.empty()) {
            sendUdpTo(srtcp.data(), srtcp.size(), peerAddr_);
        }
    }
    LightLock_Unlock(&rtcpSendLock_);
    lastPliMs_ = osGetTime();
}

void WebRtcTransport3DS::sendNackRequest(uint16_t pid, uint16_t blp) {
    if (!dtlsReady_ || !hasPeerAddr_ || offer_.videoSsrc == 0) return;
    LightLock_Lock(&rtcpSendLock_);
    if (srtpSend_.isReady()) {
        auto nack = webrtc::buildRtcpNack(localRtcpSsrc_, offer_.videoSsrc, pid, blp);
        auto srtcp = srtpSend_.protectRtcp(nack.data(), nack.size());
        if (!srtcp.empty()) {
            sendUdpTo(srtcp.data(), srtcp.size(), peerAddr_);
            ++nackSentCount_;
        }
    }
    LightLock_Unlock(&rtcpSendLock_);
}

void WebRtcTransport3DS::pumpDtlsApplicationData() {
    if (!dtlsReady_) return;
    uint8_t plain[4096];
    // Drain ALL buffered & coalesced DTLS records until WANT_READ (a single UDP datagram can hold multiple records!)
    for (;;) {
        LightLock_Lock(&dtlsWriteLock_);
        int n = mbedtls_ssl_read(&ssl_, plain, sizeof(plain));
        LightLock_Unlock(&dtlsWriteLock_);
        if (n == MBEDTLS_ERR_SSL_WANT_READ || n == MBEDTLS_ERR_SSL_WANT_WRITE) {
            break;
        }
        if (n == MBEDTLS_ERR_SSL_TIMEOUT) {
            dtlsTimerSet(&gDtlsTimer, 0, 0);
            continue;
        }
        if (n <= 0) {
            // Peer sent close_notify (0 / MBEDTLS_ERR_SSL_PEER_CLOSE_NOTIFY) or fatal DTLS error
            dtlsReady_ = false;
            char hex[32];
            if (n < 0) std::snprintf(hex, sizeof(hex), "-0x%04X", -n);
            else std::snprintf(hex, sizeof(hex), "0 (EOF)");
            lastDisconnectReason_ = std::string("DTLS closed (") + hex + ")";
            logRtc("DTLS closed/fatal read rc=" + std::to_string(n) + " (" + hex + ")");
            break;
        }

        std::vector<std::vector<uint8_t>> replies;
        std::vector<std::string> texts;
        bool chanOpen = false;
        uint16_t chanStreamId = 0;
        LightLock_Lock(&sctpLock_);
        sctp_.onIncomingPacket(plain, static_cast<size_t>(n), replies, texts);
        chanOpen = sctp_.isChannelOpen();
        chanStreamId = sctp_.channelStreamId();
        LightLock_Unlock(&sctpLock_);
        for (const auto& rep : replies) {
            sendDtlsPacket(rep);
        }

        // Once DataChannel opens, request configured resolution + limited-range CBR settings (host only)
        if (chanOpen && !sentInitialSettings_) {
            sentInitialSettings_ = true;
            sentFollowupSettings_ = false;
            dcOpenedMs_ = osGetTime();
            logRtc("WebRTC DataChannel OPEN (stream=" + std::to_string(chanStreamId) + ")");
            if (!isJoiner_) {
                sendDataChannelText(streaming::buildSettingsCommand(
                    targetW_, targetH_, targetFps_, targetBitrateKbps_, true,
                    softwareBaseline_, audioBitrateBps_
                ));
                sendDataChannelText(streaming::buildResizeCommand(targetW_, targetH_));
            }
            sendPliKeyframeRequest();
        }
    }
}

bool WebRtcTransport3DS::pump(int timeoutMs, const WebRtcH264NaluFn& onVideoNalus, const WebRtcOpusFn& onOpusAudio) {
    if (udpFd_ < 0 || !dtlsReady_) return false;

    // On Old 3DS/2DS (softwareBaseline_), drain queued control messages & PLIs strictly on this
    // thread so Core 0 never touches udpFd_ or mbedtls_ssl_context concurrently!
    auto drainPendingTx = [&]() {
        if (!softwareBaseline_) return;
        std::deque<std::string> txBatch;
        bool wantPli = false;
        LightLock_Lock(&txQueueLock_);
        if (!pendingTxTexts_.empty()) txBatch.swap(pendingTxTexts_);
        if (pendingPli_) {
            wantPli = true;
            pendingPli_ = false;
        }
        LightLock_Unlock(&txQueueLock_);
        for (const auto& cmd : txBatch) {
            sendDataChannelText(cmd);
        }
        if (wantPli) {
            sendPliKeyframeRequest();
        }
    };
    drainPendingTx();

    u64 nowMs = osGetTime();
    // Periodic ICE keepalive (every 3s), RTCP RR (every 1s), and reliable SCTP INIT retransmit until DataChannel opens!
    if (nowMs - lastStunCheckMs_ >= 3000) {
        sendStunChecks();
    }
    bool assoc = false, chOpen = false;
    std::vector<uint8_t> ctrlPkt;
    LightLock_Lock(&sctpLock_);
    assoc = sctp_.isAssociated();
    chOpen = sctp_.isChannelOpen();
    if (!assoc && (nowMs - lastSctpInitMs_) >= 500) {
        lastSctpInitMs_ = nowMs;
        ctrlPkt = sctp_.buildInit();
    } else if (assoc && !chOpen) {
        if (sctpAssociatedMs_ == 0) {
            sctpAssociatedMs_ = nowMs;
        } else if (nowMs - sctpAssociatedMs_ >= 1000) {
            sctpAssociatedMs_ = nowMs;
            // RFC 8832 §6: DTLS client opens even streams (0), DTLS server opens odd streams (1)
            uint16_t openSid = (offer_.remoteSetup == "active") ? 1u : 0u;
            ctrlPkt = sctp_.buildOpenChannel(openSid, "input");
        }
    }
    LightLock_Unlock(&sctpLock_);
    if (!ctrlPkt.empty()) {
        sendDtlsPacket(ctrlPkt);
    }
    // Re-send SETTINGS + RESIZE + PLI once ~1.5s after DataChannel open (host only) so Selkies
    // reliably applies limited-range color (`video_fullcolor: false`) + exact WxH/bitrate!
    if (sentInitialSettings_ && !sentFollowupSettings_ && chOpen &&
        dcOpenedMs_ != 0 && (nowMs - dcOpenedMs_) >= 1500) {
        sentFollowupSettings_ = true;
        if (!isJoiner_) {
            sendDataChannelText(streaming::buildSettingsCommand(
                targetW_, targetH_, targetFps_, targetBitrateKbps_, true,
                softwareBaseline_, audioBitrateBps_
            ));
            sendDataChannelText(streaming::buildResizeCommand(targetW_, targetH_));
        }
        sendPliKeyframeRequest();
    }
    if (nowMs - lastRrMs_ >= 1000 && hasPeerAddr_) {
        LightLock_Lock(&rtcpSendLock_);
        if (srtpSend_.isReady()) {
            auto rr = webrtc::buildRtcpReceiverReport(localRtcpSsrc_, offer_.videoSsrc, highestVideoSeq_);
            auto srtcp = srtpSend_.protectRtcp(rr.data(), rr.size());
            if (!srtcp.empty()) sendUdpTo(srtcp.data(), srtcp.size(), peerAddr_);
        }
        LightLock_Unlock(&rtcpSendLock_);
        if (sigWs_.isConnected()) {
            sigWs_.recvMessage(0);
        }
        if (roomWs_.isConnected()) {
            roomWs_.recvMessage(0);
        }
        lastRrMs_ = nowMs;
    }

    struct pollfd pfd{};
    pfd.fd = udpFd_;
    pfd.events = POLLIN;
    int pret = ::poll(&pfd, 1, timeoutMs);

    // Drain ALL queued UDP packets directly with MSG_DONTWAIT (eliminates per-packet ::poll() IPC!)
    // BEFORE invoking mvdstdRenderVideoFrame so soc:U's UDP receive queue never overflows!
    std::vector<std::vector<uint8_t>> batchNalus;
    bool batchMarker = false;
    bool batchLoss = false;

    auto rearmGapTimer = [&]() {
        u64 earliest = 0;
        for (int i = 0; i < kReorderSlots; ++i) {
            if (!reorderBuf_[i].occupied) continue;
            if (static_cast<int16_t>(reorderBuf_[i].seq - nextVideoSeq_) > 0) {
                if (earliest == 0 || reorderBuf_[i].arrivedMs < earliest) {
                    earliest = reorderBuf_[i].arrivedMs;
                }
            }
        }
        gapStartedMs_ = earliest;
        nackSentForGap_ = false;
    };

    auto maybeSendGapNack = [&]() {
        // Strictly Old 3DS software path only — keep New 3DS WebRTC behavior untouched!
        if (!softwareBaseline_ || !offer_.videoOffersNack || gapStartedMs_ == 0 || nackSentForGap_) return;
        int highestDelta = 0;
        for (int i = 0; i < kReorderSlots; ++i) {
            if (!reorderBuf_[i].occupied) continue;
            int16_t d = static_cast<int16_t>(reorderBuf_[i].seq - nextVideoSeq_);
            if (d > highestDelta && d < kReorderSlots) highestDelta = d;
        }
        if (highestDelta <= 0) return;
        uint16_t blp = 0;
        for (int d = 1; d < highestDelta && d <= 16; ++d) {
            uint16_t seq = static_cast<uint16_t>(nextVideoSeq_ + d);
            const auto& slot = reorderBuf_[seq & (kReorderSlots - 1)];
            if (!slot.occupied || slot.seq != seq) {
                blp |= static_cast<uint16_t>(1u << (d - 1));
            }
        }
        nackSentForGap_ = true;
        sendNackRequest(nextVideoSeq_, blp);
    };

    auto flushSoftwareAu = [&](bool mark, bool loss) {
        if (softwareBaseline_ && onVideoNalus && (mark || loss)) {
            if (!batchNalus.empty() || loss) {
                onVideoNalus(batchNalus, mark, loss);
                batchNalus.clear();
                batchMarker = false;
                batchLoss = false;
            }
        }
    };

    if (pret > 0) {
        const int maxBurst = softwareBaseline_ ? 24 : 128;
        const u64 burstStartMs = softwareBaseline_ ? osGetTime() : 0;
        for (int burst = 0; burst < maxBurst; ++burst) {
            if (softwareBaseline_ && burst > 0 && (osGetTime() - burstStartMs) >= 4) break;
            sockaddr_in from{};
            socklen_t flen = sizeof(from);
            ssize_t n = ::recvfrom(udpFd_, udpBuf_.data(), udpBuf_.size(), MSG_DONTWAIT, reinterpret_cast<sockaddr*>(&from), &flen);
            if (n <= 0) break;
            if (static_cast<size_t>(n) > udpBuf_.size()) {
                // soc:U reported truncated packet larger than buffer — discard safely instead of overrunning!
                continue;
            }

            uint8_t first = udpBuf_[0];
            if (first <= 3) {
                // STUN keepalive
                auto stun = webrtc::parseStunPacket(udpBuf_.data(), static_cast<size_t>(n));
                if (stun.type == webrtc::StunPacketType::BindingRequest) {
                    auto resp = webrtc::buildStunBindingResponse(
                        stun.txId, ntohl(from.sin_addr.s_addr), ntohs(from.sin_port), localPwd_
                    );
                    sendUdpTo(resp.data(), resp.size(), from);
                }
            } else if (first >= 20 && first <= 63) {
                // DTLS / SCTP DataChannel packet
                dtlsRxQueue_.emplace_back(udpBuf_.data(), udpBuf_.data() + n);
                pumpDtlsApplicationData();
            } else if (first >= 128 && first <= 191 && n >= 12) {
                // SRTP / SRTCP packet (RFC 5761 §4 demux: PT 64..95 reserved for RTCP, incl. rtcp-rsize 205..207)
                uint8_t pt = udpBuf_[1] & 0x7Fu;
                if (pt >= 64 && pt <= 95) continue;

                webrtc::RtpHeaderInfo info;
                if (!srtpRecv_.unprotectRtp(udpBuf_.data(), static_cast<size_t>(n), info)) continue;
                const uint8_t* payload = udpBuf_.data() + info.headerLen;

                if (static_cast<int>(info.payloadType) == offer_.videoH264Pt) {
                    if (offer_.videoSsrc == 0) offer_.videoSsrc = info.ssrc;
                    if (info.ssrc != offer_.videoSsrc) continue;
                    highestVideoSeq_ = info.seq;

                    auto emitOrdered = [&](const uint8_t* p, size_t plen, uint16_t s, bool mark, bool loss) {
                        h264Dep_.pushRtpPayload(p, plen, s, batchNalus);
                        if (mark) batchMarker = true;
                        if (loss) batchLoss = true;
                        flushSoftwareAu(mark, loss);
                    };

                    if (!hasNextVideoSeq_) {
                        hasNextVideoSeq_ = true;
                        nextVideoSeq_ = static_cast<uint16_t>(info.seq + 1);
                        emitOrdered(payload, info.payloadLen, info.seq, info.marker, false);
                    } else {
                        int16_t delta = static_cast<int16_t>(info.seq - nextVideoSeq_);
                        if (delta == 0) {
                            emitOrdered(payload, info.payloadLen, info.seq, info.marker, false);
                            nextVideoSeq_ = static_cast<uint16_t>(nextVideoSeq_ + 1);
                            while (reorderBuf_[nextVideoSeq_ & (kReorderSlots - 1)].occupied &&
                                   reorderBuf_[nextVideoSeq_ & (kReorderSlots - 1)].seq == nextVideoSeq_) {
                                auto& slot = reorderBuf_[nextVideoSeq_ & (kReorderSlots - 1)];
                                slot.occupied = false;
                                emitOrdered(slot.payload.data(), slot.payload.size(), slot.seq, slot.marker, false);
                                nextVideoSeq_ = static_cast<uint16_t>(nextVideoSeq_ + 1);
                            }
                            rearmGapTimer();
                        } else if (delta > 0 && delta < kReorderSlots) {
                            auto& slot = reorderBuf_[info.seq & (kReorderSlots - 1)];
                            slot.occupied = true;
                            slot.seq = info.seq;
                            slot.marker = info.marker;
                            slot.arrivedMs = osGetTime();
                            slot.payload.assign(payload, payload + info.payloadLen);
                            if (gapStartedMs_ == 0) gapStartedMs_ = slot.arrivedMs;
                            maybeSendGapNack();
                        } else if (delta >= kReorderSlots) {
                            for (int i = 0; i < kReorderSlots; ++i) reorderBuf_[i].occupied = false;
                            h264Dep_.reset();
                            ++videoDropCount_;
                            if (osGetTime() - lastPliMs_ >= 1200) sendPliKeyframeRequest();
                            nextVideoSeq_ = static_cast<uint16_t>(info.seq + 1);
                            gapStartedMs_ = 0;
                            emitOrdered(payload, info.payloadLen, info.seq, info.marker, true);
                        }
                    }
                } else if (static_cast<int>(info.payloadType) == offer_.audioOpusPt) {
                    if (onOpusAudio && info.payloadLen > 0) {
                        onOpusAudio(payload, info.payloadLen);
                    }
                }
            }
        }
    }

    // On LAN, real packet reordering resolves in <5ms; waiting 60ms caused visible multi-frame stalls!
    // For Old 3DS software Baseline with Generic NACK, allow 28ms so Wi-Fi retransmissions arrive cleanly.
    // Run this check even when poll() timed out (pret == 0) so tail-of-frame losses never stall!
    const u64 gapLimitMs = (softwareBaseline_ && offer_.videoOffersNack) ? 28ULL : 18ULL;
    if (gapStartedMs_ != 0 && (osGetTime() - gapStartedMs_) >= gapLimitMs) {
        ++videoDropCount_;
        h264Dep_.reset();
        if (osGetTime() - lastPliMs_ >= 1200) sendPliKeyframeRequest();
        batchLoss = true;
        int bestDelta = 9999;
        uint16_t bestSeq = nextVideoSeq_;
        for (int i = 0; i < kReorderSlots; ++i) {
            if (!reorderBuf_[i].occupied) continue;
            int16_t d = static_cast<int16_t>(reorderBuf_[i].seq - nextVideoSeq_);
            if (d >= 0 && d < bestDelta) {
                bestDelta = d;
                bestSeq = reorderBuf_[i].seq;
            }
        }
        if (softwareBaseline_) {
            // Notify loss of the preceding broken frame BEFORE draining buffered packets,
            // so a clean new IDR starting at bestSeq isn't discarded as part of the loss!
            flushSoftwareAu(false, true);
        }
        if (bestDelta < 9999) {
            nextVideoSeq_ = bestSeq;
            while (reorderBuf_[nextVideoSeq_ & (kReorderSlots - 1)].occupied &&
                   reorderBuf_[nextVideoSeq_ & (kReorderSlots - 1)].seq == nextVideoSeq_) {
                auto& slot = reorderBuf_[nextVideoSeq_ & (kReorderSlots - 1)];
                slot.occupied = false;
                h264Dep_.pushRtpPayload(slot.payload.data(), slot.payload.size(), slot.seq, batchNalus);
                if (slot.marker) batchMarker = true;
                if (softwareBaseline_) {
                    flushSoftwareAu(slot.marker, false);
                }
                nextVideoSeq_ = static_cast<uint16_t>(nextVideoSeq_ + 1);
            }
        }
        rearmGapTimer();
    }

    // Submit all collected NALUs from this burst and render AT MOST ONCE so we never fall behind!
    if (onVideoNalus && (!batchNalus.empty() || batchLoss)) {
        onVideoNalus(batchNalus, batchMarker, batchLoss);
    }

    drainPendingTx();
    return true;
}

} // namespace romm3ds

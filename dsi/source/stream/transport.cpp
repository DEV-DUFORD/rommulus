#include "transport.hpp"
#include "../platform/platform_dsi.hpp"
#include "rommdsi/crypto_utils.hpp"
#include <nds.h>
#include <nds/system_counter.h>
extern "C" {
#include <arpa/inet.h>
}
#include <curl/curl.h>
#include <mbedtls/ctr_drbg.h>
#include <mbedtls/entropy.h>
#include <mbedtls/ssl.h>
#include <mbedtls/x509_crt.h>
#include <nlohmann/json.hpp>
#include <algorithm>
#include <cerrno>
#include <cstring>
#include <poll.h>
#include <unistd.h>

namespace rommdsi::stream {
using Json = nlohmann::json;
using Bytes = std::vector<uint8_t>;

uint64_t nowMs() {
    return systemCounterGetTicks() * 1000 / (BUS_CLOCK / 64);
}

static std::string openSignaling(CURL* ws, const Progress& progress) {
    struct Attempt {
        const Progress& progress;
        const char* message;
    } attempt{progress, "Connecting to Selkies"};
    auto tick = +[](void* data, curl_off_t, curl_off_t, curl_off_t, curl_off_t) -> int {
        auto& current = *static_cast<Attempt*>(data);
        return current.progress(current.message, 0.55f) ? 0 : 1;
    };
    curl_easy_setopt(ws, CURLOPT_XFERINFOFUNCTION, tick);
    curl_easy_setopt(ws, CURLOPT_XFERINFODATA, &attempt);
    curl_easy_setopt(ws, CURLOPT_NOPROGRESS, 0L);
    curl_easy_setopt(ws, CURLOPT_TIMEOUT, 15L);
    auto result = curl_easy_perform(ws);
    // Only retry the upgrade, before sending HELLO or allocating another session.
    if (result == CURLE_OPERATION_TIMEDOUT) {
        attempt.message = "Retrying Selkies";
        curl_easy_setopt(ws, CURLOPT_TIMEOUT, 30L);
        result = curl_easy_perform(ws);
    }
    curl_easy_setopt(ws, CURLOPT_NOPROGRESS, 1L);
    curl_easy_setopt(ws, CURLOPT_XFERINFODATA, nullptr);
    curl_easy_setopt(ws, CURLOPT_XFERINFOFUNCTION, nullptr);
    if (result == CURLE_OK) return {};
    if (result == CURLE_ABORTED_BY_CALLBACK) return "Stream cancelled";
    long status = 0;
    curl_easy_getinfo(ws, CURLINFO_RESPONSE_CODE, &status);
    if (status >= 300) return "Selkies HTTP " + std::to_string(status);
    if (result == CURLE_OPERATION_TIMEDOUT) {
        curl_off_t resolved = 0, connected = 0, ready = 0;
        curl_easy_getinfo(ws, CURLINFO_NAMELOOKUP_TIME_T, &resolved);
        curl_easy_getinfo(ws, CURLINFO_CONNECT_TIME_T, &connected);
        curl_easy_getinfo(ws, CURLINFO_PRETRANSFER_TIME_T, &ready);
        if (ready) return "Selkies WS upgrade timeout";
        if (connected) return "Selkies TLS timeout";
        if (resolved) return "Selkies TCP timeout";
        return "Selkies DNS/connect timeout";
    }
    return "Selkies: " + std::string(curl_easy_strerror(result));
}

static std::string fingerprint(const mbedtls_x509_crt& cert) {
    auto hash = Sha256Hasher::hash(cert.raw.p, cert.raw.len);
    std::string result;
    for (uint8_t b : hash) {
        if (!result.empty()) result += ':';
        result += "0123456789ABCDEF"[b >> 4];
        result += "0123456789ABCDEF"[b & 15];
    }
    return result;
}

struct Transport::Impl {
    explicit Impl(Transport& owner) : client(owner) {
        mbedtls_entropy_init(&entropy);
        mbedtls_ctr_drbg_init(&rng);
        mbedtls_pk_init(&key);
        mbedtls_x509_crt_init(&cert);
        mbedtls_ssl_config_init(&config);
        mbedtls_ssl_init(&ssl);
    }
    ~Impl() {
        if (socketFd >= 0) ::close(socketFd);
        if (ws) curl_easy_cleanup(ws);
        curl_slist_free_all(headers);
        mbedtls_ssl_free(&ssl);
        mbedtls_ssl_config_free(&config);
        mbedtls_x509_crt_free(&cert);
        mbedtls_pk_free(&key);
        mbedtls_ctr_drbg_free(&rng);
        mbedtls_entropy_free(&entropy);
    }

    Transport& client;
    CURL* ws = nullptr;
    curl_slist* headers = nullptr;
    std::string incoming, peerId, localUser, localPassword;
    rtc::ParsedSdpOffer offer;
    std::vector<rtc::IceCandidate> candidates;
    int socketFd = -1;
    sockaddr_in peer{};
    std::array<uint8_t, 12> transaction{};
    uint64_t tie = 0;
    bool controlling = false, connected = false, nominated = false;
    uint64_t firstCheck = 0;
    unsigned dtlsSent = 0, dtlsReceived = 0, otherPath = 0;
    uint8_t packet[4096], plain[4096];
    bool nack = false;
    VideoQueue videoQueue;
    size_t queued = 0;
    mbedtls_entropy_context entropy;
    mbedtls_ctr_drbg_context rng;
    mbedtls_pk_context key;
    mbedtls_x509_crt cert;
    mbedtls_ssl_config config;
    mbedtls_ssl_context ssl;
    uint64_t timerStart = 0, lastIce = 0, lastCtrl = 0, lastPli = 0, lastReport = 0, opened = 0;
    uint32_t intermediate = 0, finalDelay = 0, highest = 0;
    unsigned sentFps = Fps;
    bool repeated = false, haveSequence = false;
    rtc::SrtpContext rx, tx;
    rtc::SctpDataChannel channel;

    bool fail(const std::string& reason) {
        client.error = reason;
        return false;
    }

    bool identity() {
        static const unsigned char name[] = "RomMulus-DSi";
        if (mbedtls_ctr_drbg_seed(&rng, mbedtls_entropy_func, &entropy, name, sizeof(name)) ||
            mbedtls_pk_setup(&key, mbedtls_pk_info_from_type(MBEDTLS_PK_ECKEY)) ||
            mbedtls_ecp_gen_key(MBEDTLS_ECP_DP_SECP256R1, mbedtls_pk_ec(key), mbedtls_ctr_drbg_random, &rng))
            return fail("DTLS key generation failed");
        unsigned char random[48];
        if (mbedtls_ctr_drbg_random(&rng, random, sizeof(random))) return fail("DTLS RNG failed");
        localUser = base64Encode(random, 6);
        localPassword = base64Encode(random + 6, 24);
        std::memcpy(&tie, random + 30, sizeof(tie));
        mbedtls_x509write_cert writer;
        mbedtls_x509write_crt_init(&writer);
        mbedtls_x509write_crt_set_version(&writer, MBEDTLS_X509_CRT_VERSION_3);
        mbedtls_x509write_crt_set_md_alg(&writer, MBEDTLS_MD_SHA256);
        mbedtls_x509write_crt_set_subject_key(&writer, &key);
        mbedtls_x509write_crt_set_issuer_key(&writer, &key);
        random[38] &= 0x7f;
        bool ok = !mbedtls_x509write_crt_set_serial_raw(&writer, random + 38, 10) &&
                  !mbedtls_x509write_crt_set_subject_name(&writer, "CN=RomMulusDSi") &&
                  !mbedtls_x509write_crt_set_issuer_name(&writer, "CN=RomMulusDSi") &&
                  !mbedtls_x509write_crt_set_validity(&writer, "20200101000000", "20400101000000");
        int n = ok ? mbedtls_x509write_crt_der(&writer, packet, sizeof(packet), mbedtls_ctr_drbg_random, &rng) : -1;
        mbedtls_x509write_crt_free(&writer);
        if (n <= 0 || mbedtls_x509_crt_parse_der(&cert, packet + sizeof(packet) - n, n))
            return fail("DTLS certificate failed");
        return true;
    }

    bool signal(const std::string& message) {
        size_t sent = 0;
        if (curl_ws_send(ws, message.data(), message.size(), &sent, 0, CURLWS_TEXT) != CURLE_OK ||
            sent != message.size()) return fail("WebRTC signaling send failed");
        return true;
    }

    bool readSignal() {
        size_t n = 0;
        const curl_ws_frame* meta = nullptr;
        auto rc = curl_ws_recv(ws, plain, sizeof(plain), &n, &meta);
        if (rc == CURLE_AGAIN) return true;
        if (rc != CURLE_OK || !meta || (meta->flags & CURLWS_CLOSE)) return fail("Signaling closed");
        if (meta->flags & (CURLWS_PING | CURLWS_PONG)) return true;
        if (incoming.size() + n > 65536) return fail("WebRTC signal too large");
        incoming.append(reinterpret_cast<char*>(plain), n);
        if (meta->bytesleft || (meta->flags & CURLWS_CONT)) return true;
        std::string text;
        text.swap(incoming);
        if (text == "HELLO") return signal("SESSION server");
        if (text.rfind("SESSION_OK ", 0) == 0) {
            peerId = text.substr(11);
            peerId.erase(peerId.find_last_not_of(" \r\n") + 1);
            return true;
        }
        if (text.rfind("ERROR ", 0) == 0) {
            if (text.find("peer server not found") == std::string::npos) return fail("Selkies rejected signaling");
            for (int i = 0; i < 18; ++i) swiWaitForVBlank();
            return signal("SESSION server");
        }
        size_t space = text.find(' ');
        if (space == std::string::npos) return true;
        if (peerId.empty()) peerId = text.substr(0, space);
        if (text.substr(0, space) != peerId) return true;
        auto msg = Json::parse(text.substr(space + 1), nullptr, false);
        if (!msg.is_object()) return true;
        if (!offer.valid && msg.contains("sdp") && msg["sdp"].is_object()) {
            const auto& sdp = msg["sdp"];
            if (!sdp.contains("sdp") || !sdp["sdp"].is_string() ||
                !rtc::parseSdpOffer(sdp["sdp"].get_ref<const std::string&>(), offer) ||
                offer.remoteFingerprint.size() != 95 || offer.videoH264Pt < 0 ||
                std::none_of(offer.media.begin(), offer.media.end(), [](const auto& m) { return m.type == "application"; }))
                return fail("Need H.264 WebRTC + input");
            controlling = sdp["sdp"].get_ref<const std::string&>().find("\na=ice-lite") != std::string::npos;
            nack = offersVideoNack(sdp["sdp"].get_ref<const std::string&>(), offer.videoH264Pt);
            candidates.insert(candidates.end(), offer.candidates.begin(), offer.candidates.end());
        } else if (msg.contains("ice") && msg["ice"].is_object() && candidates.size() < 64) {
            const auto& ice = msg["ice"];
            rtc::IceCandidate c;
            if (ice.contains("candidate") && ice["candidate"].is_string() &&
                rtc::parseIceCandidateLine(ice["candidate"].get<std::string>(), c)) candidates.push_back(c);
        }
        return true;
    }

    bool negotiate(const std::string& room, const WebstationSessionContext& ctx, const AppSettings& settings,
                   const std::string& cookie, const Progress& progress) {
        const auto url = rtc::buildSignalingWsUrl(room, ctx.iframeSrc);
        auto parsed = protocol::parseWebSocketUrl(url);
        if (!parsed.valid || cookie.find_first_of("\r\n") != std::string::npos ||
            settings.bearerToken.find_first_of("\r\n") != std::string::npos)
            return fail("Invalid signaling parameters");
        ws = curl_easy_init();
        if (!ws) return fail("Cannot allocate WebSocket");
        headers = curl_slist_append(nullptr, ("Origin: " + parsed.originHeader).c_str());
        if (!headers) return fail("Cannot allocate Origin");
        if (!settings.bearerToken.empty()) {
            auto* next = curl_slist_append(headers, ("Authorization: Bearer " + settings.bearerToken).c_str());
            if (!next) return fail("Cannot allocate auth header");
            headers = next;
        }
        curl_easy_setopt(ws, CURLOPT_URL, url.c_str());
        curl_easy_setopt(ws, CURLOPT_HTTPHEADER, headers);
        curl_easy_setopt(ws, CURLOPT_COOKIE, cookie.c_str());
        curl_easy_setopt(ws, CURLOPT_CAINFO, PlatformDSi::caBundlePath().c_str());
        curl_easy_setopt(ws, CURLOPT_SSL_VERIFYPEER, settings.allowInsecureTls ? 0L : 1L);
        curl_easy_setopt(ws, CURLOPT_SSL_VERIFYHOST, settings.allowInsecureTls ? 0L : 2L);
        curl_easy_setopt(ws, CURLOPT_HTTP_VERSION, CURL_HTTP_VERSION_1_1);
        curl_easy_setopt(ws, CURLOPT_IPRESOLVE, static_cast<long>(CURL_IPRESOLVE_V4));
        curl_easy_setopt(ws, CURLOPT_CONNECT_ONLY, 2L);
        auto error = openSignaling(ws, progress);
        if (!error.empty()) return fail(error);
        Json hello = {{"client_type", "controller"}, {"client_slot", 1}, {"client_strict_viewer", false},
                      {"client_token", ctx.userToken}, {"display_id", "primary"}, {"display_position", "right"},
                      {"page_size", {Width, Height}}};
        if (!signal("HELLO client " + hello.dump())) return false;
        uint64_t deadline = nowMs() + 15000;
        while (!offer.valid) {
            if (nowMs() >= deadline) return fail("No Selkies SDP offer");
            if (!progress("Waiting for WebRTC offer", 0.65f)) return fail("Stream cancelled");
            if (!readSignal()) return false;
            swiWaitForVBlank();
        }
        channel.reset(offer.sctpPort, offer.sctpPort);
        socketFd = ::socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
        sockaddr_in address{};
        address.sin_family = AF_INET;
        address.sin_len = sizeof(address);
        socklen_t length = sizeof(address);
        if (socketFd < 0 || ::bind(socketFd, reinterpret_cast<sockaddr*>(&address), length) ||
            ::getsockname(socketFd, reinterpret_cast<sockaddr*>(&address), &length))
            return fail("WebRTC UDP bind failed");
        auto ip = PlatformDSi::readTelemetry().ipAddress;
        if (ip.empty() || ip == "0.0.0.0" || ip == "255.255.255.255") return fail("WebRTC requires IPv4");
        uint16_t port = ntohs(address.sin_port);
        configureAudio(offer);
        auto answer = rtc::buildSdpAnswer(offer, localUser, localPassword, fingerprint(cert), ip, port);
        std::string host = "candidate:1 1 udp 2130706431 " + ip + " " + std::to_string(port) + " typ host";
        return signal(peerId + " " + Json{{"sdp", {{"type", "answer"}, {"sdp", answer}}}}.dump()) &&
               signal(peerId + " " + Json{{"ice", {{"candidate", host}, {"sdpMid", offer.firstMid},
                                                    {"sdpMLineIndex", 0}}}}.dump());
    }

    bool send(const Bytes& bytes, const sockaddr_in& to) {
        return ::sendto(socketFd, bytes.data(), bytes.size(), 0, reinterpret_cast<const sockaddr*>(&to),
                        sizeof(to)) == static_cast<int>(bytes.size());
    }

    bool checkIce() {
        if (mbedtls_ctr_drbg_random(&rng, transaction.data(), transaction.size())) return fail("ICE RNG failed");
        auto request = rtc::buildStunBindingRequest(transaction, offer.remoteUfrag, localUser,
            offer.remotePwd, tie, controlling, controlling && !connected);
        lastIce = nowMs();
        if (connected) return send(request, peer) || fail("ICE keepalive failed");
        for (const auto& c : candidates) {
            sockaddr_in to{};
            to.sin_len = sizeof(to);
            to.sin_family = AF_INET;
            to.sin_port = htons(c.port);
            if (inet_pton(AF_INET, c.ip.c_str(), &to.sin_addr) == 1) send(request, to);
        }
        return true;
    }

    bool stun(size_t n, const sockaddr_in& from) {
        const auto msg = rtc::parseStunPacket(packet, n);
        if (msg.type == rtc::StunPacketType::BindingRequest) {
            if (msg.username != localUser + ":" + offer.remoteUfrag) return true;
            auto check = verifyIceCheck(packet, n, localPassword);
            if (check == IceCheck::Invalid) return true;
            auto reply = rtc::buildStunBindingResponse(msg.txId, ntohl(from.sin_addr.s_addr),
                                                       ntohs(from.sin_port), localPassword);
            if (!send(reply, from)) return fail("ICE reply failed");
            if (!controlling && !nominated && check == IceCheck::Nominated && !dtlsReceived) {
                peer = from;
                connected = nominated = true;
            }
            if (!connected) {
                auto req = rtc::buildStunBindingRequest(transaction, offer.remoteUfrag, localUser,
                    offer.remotePwd, tie, controlling, controlling);
                send(req, from);
            }
        } else if (!connected && msg.txId == transaction &&
                   verifyIceCheck(packet, n, offer.remotePwd) != IceCheck::Invalid) {
            if (msg.type == rtc::StunPacketType::BindingSuccessResponse) {
                // A successful check proves reachability, not selection. Selkies
                // can nominate a different pair after trickling more candidates.
                if (!firstCheck || controlling) {
                    firstCheck = nowMs();
                    peer = from;
                }
                if (controlling) connected = nominated = true;
            } else if (msg.errorCode == 487) {
                controlling = !controlling;
                return checkIce();
            }
        }
        return true;
    }

    static int writeUdp(void* ctx, const unsigned char* data, size_t size) {
        auto& self = *static_cast<Impl*>(ctx);
        int rc = ::sendto(self.socketFd, data, size, 0, reinterpret_cast<sockaddr*>(&self.peer), sizeof(self.peer));
        if (rc == static_cast<int>(size)) ++self.dtlsSent;
        return rc < 0 ? MBEDTLS_ERR_SSL_INTERNAL_ERROR : rc;
    }

    static int readUdp(void* ctx, unsigned char* data, size_t size) {
        auto& self = *static_cast<Impl*>(ctx);
        if (!self.queued) return MBEDTLS_ERR_SSL_WANT_READ;
        if (size < self.queued) return MBEDTLS_ERR_SSL_BUFFER_TOO_SMALL;
        int n = self.queued;
        std::memcpy(data, self.packet, n);
        self.queued = 0;
        return n;
    }

    static void setTimer(void* ctx, uint32_t mid, uint32_t end) {
        auto& self = *static_cast<Impl*>(ctx);
        self.timerStart = nowMs();
        self.intermediate = mid;
        self.finalDelay = end;
    }

    static int getTimer(void* ctx) {
        auto& self = *static_cast<Impl*>(ctx);
        if (!self.finalDelay) return -1;
        uint64_t elapsed = nowMs() - self.timerStart;
        return elapsed >= self.finalDelay ? 2 : elapsed >= self.intermediate ? 1 : 0;
    }

    bool handshake(const Progress& progress) {
        bool server = offer.remoteSetup == "active";
        if (mbedtls_ssl_config_defaults(&config, server ? MBEDTLS_SSL_IS_SERVER : MBEDTLS_SSL_IS_CLIENT,
                                        MBEDTLS_SSL_TRANSPORT_DATAGRAM, MBEDTLS_SSL_PRESET_DEFAULT))
            return fail("DTLS configuration failed");
        // WebRTC authenticates the peer using the signaled fingerprint, not a public CA.
        mbedtls_ssl_conf_authmode(&config, MBEDTLS_SSL_VERIFY_OPTIONAL);
        mbedtls_ssl_conf_rng(&config, mbedtls_ctr_drbg_random, &rng);
        mbedtls_ssl_conf_handshake_timeout(&config, 400, 8000);
        if (server) mbedtls_ssl_conf_dtls_cookies(&config, nullptr, nullptr, nullptr);
        static const mbedtls_ssl_srtp_profile profiles[] = {MBEDTLS_TLS_SRTP_AES128_CM_HMAC_SHA1_80, 0};
        if (mbedtls_ssl_conf_dtls_srtp_protection_profiles(&config, profiles) ||
            mbedtls_ssl_conf_own_cert(&config, &cert, &key) || mbedtls_ssl_setup(&ssl, &config) ||
            (!server && mbedtls_ssl_set_hostname(&ssl, nullptr)))
            return fail("DTLS-SRTP setup failed");
        mbedtls_ssl_set_bio(&ssl, this, writeUdp, readUdp, nullptr);
        mbedtls_ssl_set_timer_cb(&ssl, this, setTimer, getTimer);
        mbedtls_ssl_set_mtu(&ssl, 1200);
        uint64_t until = nowMs() + 20000;
        auto timeout = [&]() {
            return fail(std::string("DTLS timeout ") + (server ? "S" : "C") + (nominated ? "+" : "-") +
                        " TX" + std::to_string(dtlsSent) + " RX" + std::to_string(dtlsReceived) +
                        " ALT" + std::to_string(otherPath));
        };
        for (;;) {
            if (!progress("Securing WebRTC media", 0.85f)) return fail("Stream cancelled");
            if (nowMs() >= until) return timeout();
            if (nowMs() - lastIce >= 3000 && !checkIce()) return false;
            int rc = mbedtls_ssl_handshake(&ssl);
            if (rc == 0) break;
            if (rc == MBEDTLS_ERR_SSL_TIMEOUT) return timeout();
            if (rc != MBEDTLS_ERR_SSL_WANT_READ && rc != MBEDTLS_ERR_SSL_WANT_WRITE)
                return fail("DTLS failed: " + std::to_string(rc));
            // A retransmission can return WANT_READ without consuming the queued datagram.
            if (!queued && !receive(20, false)) return false;
        }
        auto* remote = mbedtls_ssl_get_peer_cert(&ssl);
        for (char& c : offer.remoteFingerprint) if (c >= 'a' && c <= 'f') c -= 32;
        if (!remote || fingerprint(*remote) != offer.remoteFingerprint) return fail("DTLS fingerprint mismatch");
        mbedtls_dtls_srtp_info info{};
        mbedtls_ssl_get_dtls_srtp_negotiation_result(&ssl, &info);
        uint8_t keys[60];
        constexpr char label[] = "EXTRACTOR-dtls_srtp";
        if (info.MBEDTLS_PRIVATE(chosen_dtls_srtp_profile) != profiles[0] ||
            mbedtls_ssl_export_keying_material(&ssl, keys, sizeof(keys), label, sizeof(label) - 1, nullptr, 0, 0))
            return fail("SRTP negotiation failed");
        tx.init(keys + (server ? 16 : 0), keys + (server ? 46 : 32));
        rx.init(keys + (server ? 0 : 16), keys + (server ? 32 : 46));
        return true;
    }

    bool writeChannel(const Bytes& bytes) {
        return (!bytes.empty() && mbedtls_ssl_write(&ssl, bytes.data(), bytes.size()) == static_cast<int>(bytes.size()))
            || fail("DataChannel send failed");
    }

    bool readChannel() {
        for (;;) {
            int n = mbedtls_ssl_read(&ssl, plain, sizeof(plain));
            if (n == MBEDTLS_ERR_SSL_WANT_READ || n == MBEDTLS_ERR_SSL_WANT_WRITE) return true;
            if (n <= 0) return fail("DTLS closed");
            std::vector<Bytes> replies;
            std::vector<std::string> texts;
            channel.onIncomingPacket(plain, n, replies, texts);
            for (const auto& reply : replies) if (!writeChannel(reply)) return false;
        }
    }

    int readDatagram(sockaddr_in& from, int wait) {
        for (;;) {
            socklen_t length = sizeof(from);
            int n = ::recvfrom(socketFd, packet, sizeof(packet), MSG_DONTWAIT,
                reinterpret_cast<sockaddr*>(&from), &length);
            if (n >= 0) return n;
            if (errno != EAGAIN && errno != EWOULDBLOCK && errno != EINTR) return -1;
            if (!wait) return 0;
            pollfd fd{socketFd, POLLIN, 0};
            int rc = ::poll(&fd, 1, wait);
            if (rc <= 0) return rc < 0 && errno != EINTR ? -1 : 0;
            wait = 0;
        }
    }

    bool receive(int wait, bool playing) {
        // The session owns both the socket and input. Bound packet processing
        // so controller changes can go out while the video worker is decoding.
        uint64_t deadline = nowMs() + 4;
        do {
            sockaddr_in from{};
            int n = readDatagram(from, wait);
            if (n < 0) return fail("UDP receive failed");
            if (!n || size_t(n) > sizeof(packet)) break;
            if (!handlePacket(n, from, playing) || !client.error.empty()) return false;
            wait = 0;
        } while (playing && nowMs() < deadline);
        return true;
    }

    bool handlePacket(int n, const sockaddr_in& from, bool playing) {
        bool samePair = peer.sin_port == from.sin_port && peer.sin_addr.s_addr == from.sin_addr.s_addr;
        if (packet[0] <= 3) {
            if (playing && !samePair) return true;
            return stun(n, from);
        }
        bool dtls = packet[0] >= 20 && packet[0] <= 63;
        if (!samePair) {
            if (dtls && !playing) ++otherPath;
            return true;
        }
        if (dtls && (connected || (firstCheck && offer.remoteSetup == "active"))) {
            connected = true;
            ++dtlsReceived;
            queued = n;
            return !playing || readChannel();
        }
        if (!playing || n < 12 || (packet[1] >= 192 && packet[1] <= 223)) return true;
        rtc::RtpHeaderInfo h;
        uint32_t before = systemCounterGetTicks();
        bool valid = rx.unprotectRtp(packet, n, h);
        client.stats.srtpTicks += uint32_t(systemCounterGetTicks()) - before;
        if (!valid) {
            ++client.stats.rejected;
            return true;
        }
        if (h.payloadType == offer.videoH264Pt) {
            if (!haveSequence || offer.videoSsrc != h.ssrc) {
                highest = h.seq;
                haveSequence = true;
            } else {
                int16_t delta = static_cast<int16_t>(h.seq - (highest & 0xffff));
                if (delta > 0) highest += delta;
            }
            offer.videoSsrc = h.ssrc;
            if (h.marker && h.payloadLen) ++client.stats.markers;
            videoQueue.push(h, packet + h.headerLen, nowMs());
        } else if (h.payloadType == offer.audioOpusPt) {
            client.audio(h, packet + h.headerLen);
        }
        return true;
    }

    void feedback(const Bytes& bytes) {
        if (!send(tx.protectRtcp(bytes.data(), bytes.size()), peer)) fail("RTCP send failed");
    }
};

Transport::Transport() : impl_(new Impl(*this)) {}
Transport::~Transport() = default;

bool Transport::connect(const std::string& room, const WebstationSessionContext& ctx,
                        const AppSettings& settings, const std::string& cookie, const Progress& progress) {
    auto& p = *impl_;
    if (!progress("Connecting to Selkies", 0.55f)) return p.fail("Stream cancelled");
    if (!p.identity() || !p.negotiate(room, ctx, settings, cookie, progress)) return false;
    uint64_t deadline = nowMs() + 12000;
    while (!p.connected) {
        if (!progress("Connecting WebRTC ICE", 0.75f)) return p.fail("Stream cancelled");
        if (nowMs() >= deadline) return p.fail("No direct WebRTC UDP path");
        if (!p.readSignal()) return false;
        if ((!p.lastIce || nowMs() - p.lastIce >= 350) && !p.checkIce()) return false;
        if (!p.receive(15, false)) return false;
        // Some peers don't send USE-CANDIDATE until they see a ClientHello.
        if (p.firstCheck && nowMs() - p.firstCheck >= 1200) p.connected = true;
    }
    return p.handshake(progress);
}

bool Transport::sendText(const std::string& command) {
    return impl_->writeChannel(impl_->channel.buildSendText(command));
}

void Transport::requestKeyframe() {
    auto& p = *impl_;
    if (!p.lastPli || nowMs() - p.lastPli >= 200) {
        p.feedback(rtc::buildRtcpPli(0x445349, p.offer.videoSsrc));
        p.lastPli = nowMs();
    }
}

bool Transport::ready() const { return impl_->opened != 0; }

unsigned Transport::queuedVideoMs(uint64_t now) const {
    const auto* end = impl_->videoQueue.firstFrameEnd();
    return end ? unsigned(now - end->arrived) : 0;
}

bool Transport::pump(bool videoIdle, unsigned targetFps) {
    auto& p = *impl_;
    uint64_t now = nowMs();
    if (now - p.lastIce >= 3000 && !p.checkIce()) return false;
    if (!p.channel.isChannelOpen() && now - p.lastCtrl >= 750) {
        p.lastCtrl = now;
        if (!p.writeChannel(p.channel.isAssociated() ? p.channel.buildOpenChannel(
                p.offer.remoteSetup == "active" ? 1 : 0, "input") : p.channel.buildInit())) return false;
    }
    const bool setup = !p.opened || (!p.repeated && now - p.opened >= 1500);
    if (p.channel.isChannelOpen() && (setup || targetFps != p.sentFps)) {
        if (!sendText(streamSettings(targetFps))) return false;
        if (p.opened && !sendText("_arg_fps," + std::to_string(targetFps))) return false;
        if (setup) {
            if (!sendText(protocol::buildResizeCommand(Width, Height))) return false;
            p.repeated = p.opened != 0;
            if (!p.opened) p.opened = now;
            requestKeyframe();
        }
        p.sentFps = targetFps;
    }
    if (now - p.lastReport >= 1000) {
        p.lastReport = now;
        if (!p.readSignal()) return false;
        if (p.offer.videoSsrc) p.feedback(rtc::buildRtcpReceiverReport(0x445349, p.offer.videoSsrc, p.highest));
    }
    if (!error.empty() || !p.receive(p.opened && videoIdle && p.videoQueue.ready() ? 0 : 3, true)) return false;
    // RTP may beat DCEP. Preserve the first SPS/PPS and IDR until settings go out.
    if (!p.opened) return true;
    if (videoIdle) {
        const auto time = nowMs();
        if (queuedVideoMs(time) >= 100) {
            const unsigned skipped = p.videoQueue.skipToKeyframe();
            stats.skipped += skipped;
            if (!skipped && time - p.lastPli >= 1000) requestKeyframe();
        }
    }
    for (;;) {
        const auto time = nowMs();
        if (p.nack && !p.videoQueue.ready()) {
            auto request = p.videoQueue.requestMissing(0x445349, time);
            if (!request.empty()) p.feedback(request);
        }
        if (!videoIdle) break;
        auto* slot = p.videoQueue.pop(time);
        if (!slot) break;
        video(*slot, slot->header.marker && p.videoQueue.hasCompleteFrame());
        if (!error.empty() || slot->header.marker) break;
    }
    stats.gaps += p.videoQueue.gaps;
    stats.recovered += p.videoQueue.recovered;
    p.videoQueue.gaps = p.videoQueue.recovered = 0;
    return error.empty();
}
} // namespace rommdsi::stream

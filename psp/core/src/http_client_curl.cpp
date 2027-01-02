#ifdef ROMMPSP_HAS_LIBCURL

#include "rommpsp/http_client.hpp"
#include "rommpsp/romm_url.hpp"
#include "rommpsp/storage.hpp"

#include <chrono>
#include <cstdio>
#include <cstring>
#include <ctime>
#ifdef __PSP__
#include <mbedtls/ssl.h>
#include <mbedtls/x509_crt.h>
#include <pspctrl.h>
#include <pspkernel.h>
#include <pspnet_apctl.h>
#include <psppower.h>
#include <psprtc.h>
#include <sys/select.h>
#endif
#include <curl/curl.h>

namespace rommpsp {

namespace {

bool isPspWifiUp() {
#ifdef __PSP__
    int st = 0;
    return (sceNetApctlGetState(&st) == 0 && st == PSP_NET_APCTL_STATE_GOT_IP);
#else
    return true;
#endif
}

bool isPspCancelPressed() {
#ifdef __PSP__
    scePowerTick(PSP_POWER_TICK_ALL);
    SceCtrlData pad{};
    if (sceCtrlPeekBufferPositive(&pad, 1) >= 0 && (pad.Buttons & PSP_CTRL_CIRCLE)) {
        return true;
    }
#endif
    return false;
}

// curl_easy_perform can sleep for a second between progress callbacks on a
// quiet socket. Keep the multi handle across requests for connection reuse.
CURLcode performTransfer(void*& handle, CURL* curl, const std::atomic<bool>& abort,
                         bool& cancelled, bool allowCancel = true) {
    if (!handle) handle = curl_multi_init();
    auto* multi = static_cast<CURLM*>(handle);
    if (!multi || curl_multi_add_handle(multi, curl) != CURLM_OK) return CURLE_FAILED_INIT;
    CURLcode result = CURLE_RECV_ERROR;
#ifdef __PSP__
    // The PSP resolver is synchronous. Remember even a short Circle press
    // during DNS, without consuming controller events on the heartbeat thread.
    SceCtrlLatch latch{};
    if (allowCancel) sceCtrlReadLatch(&latch);
#endif
    for (;;) {
        bool cancel = abort.load(std::memory_order_relaxed) || (allowCancel && isPspCancelPressed());
#ifdef __PSP__
        if (allowCancel && sceCtrlReadLatch(&latch) > 0 && (latch.uiMake & PSP_CTRL_CIRCLE)) cancel = true;
#endif
        if (cancel || !isPspWifiUp()) {
            cancelled = cancel;
            result = CURLE_ABORTED_BY_CALLBACK;
            break;
        }
        int running = 0;
        if (curl_multi_perform(multi, &running) != CURLM_OK) break;
        if (!running) {
            int remaining = 0;
            while (auto* msg = curl_multi_info_read(multi, &remaining)) {
                if (msg->msg == CURLMSG_DONE && msg->easy_handle == curl) result = msg->data.result;
            }
            break;
        }
        int ready = 0;
        if (curl_multi_wait(multi, nullptr, 0, 40, &ready) != CURLM_OK) break;
#ifdef __PSP__
        if (!ready) sceKernelDelayThread(1000);
#endif
    }
    curl_multi_remove_handle(multi, curl);
    return result;
}

struct ExecBodyState {
    const HttpRequest* request = nullptr;
    std::string* out = nullptr;
    FILE* file = nullptr;
    const std::atomic<bool>* abortFlag = nullptr;
    size_t maxBytes = 0;
    size_t writtenBytes = 0;
    bool aborted = false;
    bool exceededMax = false;
    bool writeError = false;
};

size_t writeToExecBodyCb(char* ptr, size_t size, size_t nmemb, void* userdata) {
    size_t total = size * nmemb;
    auto* st = static_cast<ExecBodyState*>(userdata);
    if (st->abortFlag && st->abortFlag->load(std::memory_order_relaxed)) {
        st->aborted = true;
        return 0;
    }
    if (st->maxBytes > 0 && st->writtenBytes + total > st->maxBytes) {
        st->exceededMax = true;
        return 0;
    }
    if (st->file) {
        if (std::fwrite(ptr, 1, total, st->file) != total) {
            st->writeError = true;
            return 0;
        }
        st->writtenBytes += total;
        return total;
    }
    st->out->append(ptr, total);
    st->writtenBytes += total;
    return total;
}

int execXferInfoCb(void* clientp, curl_off_t, curl_off_t, curl_off_t, curl_off_t) {
    auto* st = static_cast<ExecBodyState*>(clientp);
    const auto* req = st->request;
    if ((st->abortFlag && st->abortFlag->load(std::memory_order_relaxed)) ||
        ((!req || (req->allowCancel && !req->waitForCompletion)) && isPspCancelPressed())) {
        st->aborted = true;
        return 1;
    }
    if (req && req->onWait) req->onWait();
    if (!isPspWifiUp()) {
        return 1;
    }
    return 0;
}

struct HeaderCollector {
    std::map<std::string, std::string>* headers;
    std::string* cookieJar;
};

void mergeCookieString(std::string& jar, const std::string& incoming) {
    if (incoming.empty()) return;
    std::vector<std::pair<std::string, std::string>> cookies;
    auto parseInto = [&](const std::string& src) {
        size_t pos = 0;
        while (pos < src.size()) {
            size_t semi = src.find(';', pos);
            std::string part = (semi == std::string::npos) ? src.substr(pos) : src.substr(pos, semi - pos);
            pos = (semi == std::string::npos) ? src.size() : semi + 1;
            size_t start = 0;
            while (start < part.size() && (part[start] == ' ' || part[start] == '\t')) ++start;
            size_t end = part.size();
            while (end > start && (part[end - 1] == ' ' || part[end - 1] == '\t')) --end;
            part = part.substr(start, end - start);
            size_t eq = part.find('=');
            if (eq == std::string::npos || eq == 0) continue;
            std::string name = part.substr(0, eq);
            std::string value = part.substr(eq + 1);
            bool updated = false;
            for (auto& kv : cookies) {
                if (kv.first == name) {
                    kv.second = value;
                    updated = true;
                    break;
                }
            }
            if (!updated) cookies.emplace_back(std::move(name), std::move(value));
        }
    };
    parseInto(jar);
    parseInto(incoming);
    jar.clear();
    for (size_t i = 0; i < cookies.size(); ++i) {
        if (i > 0) jar.append("; ");
        jar.append(cookies[i].first);
        jar.push_back('=');
        jar.append(cookies[i].second);
    }
}

std::string extractCookieValue(const std::string& cookieJar, const char* targetName) {
    size_t targetLen = std::strlen(targetName);
    size_t pos = 0;
    while (pos < cookieJar.size()) {
        size_t semi = cookieJar.find(';', pos);
        std::string part = (semi == std::string::npos) ? cookieJar.substr(pos) : cookieJar.substr(pos, semi - pos);
        pos = (semi == std::string::npos) ? cookieJar.size() : semi + 1;
        size_t start = 0;
        while (start < part.size() && (part[start] == ' ' || part[start] == '\t')) ++start;
        size_t eq = part.find('=', start);
        if (eq == std::string::npos) continue;
        if (eq - start == targetLen && part.compare(start, targetLen, targetName) == 0) {
            size_t end = part.size();
            while (end > eq + 1 && (part[end - 1] == ' ' || part[end - 1] == '\t')) --end;
            return part.substr(eq + 1, end - (eq + 1));
        }
    }
    return {};
}

size_t headerCb(char* buffer, size_t size, size_t nitems, void* userdata) {
    size_t total = size * nitems;
    auto* col = static_cast<HeaderCollector*>(userdata);
    std::string line(buffer, total);
    while (!line.empty() && (line.back() == '\r' || line.back() == '\n')) line.pop_back();
    size_t colon = line.find(':');
    if (colon != std::string::npos) {
        std::string key = line.substr(0, colon);
        std::string val = line.substr(colon + 1);
        while (!val.empty() && (val.front() == ' ' || val.front() == '\t')) val.erase(val.begin());
        (*col->headers)[key] = val;

        std::string lowerKey = key;
        for (char& c : lowerKey) {
            if (c >= 'A' && c <= 'Z') c = static_cast<char>(c - 'A' + 'a');
        }
        if (lowerKey == "date" && !val.empty()) {
            StorageManager::syncClockFromHttpDate(val);
        }
        if (lowerKey == "set-cookie" && col->cookieJar) {
            size_t semi = val.find(';');
            std::string kv = (semi == std::string::npos) ? val : val.substr(0, semi);
            if (!kv.empty()) mergeCookieString(*col->cookieJar, kv);
        }
    }
    return total;
}

struct StreamState {
    const StreamChunkFn* onChunk = nullptr;
    FILE* file = nullptr;
    const TransferProgressFn* onProgress = nullptr;
    const std::atomic<bool>* abortFlag = nullptr;
    int64_t downloaded = 0;
    std::chrono::steady_clock::time_point lastProgressTick{};
    bool hasProgressTick = false;
    bool cancelled = false;
    bool writeError = false;
};

size_t streamWriteCb(char* ptr, size_t size, size_t nmemb, void* userdata) {
    size_t total = size * nmemb;
    auto* st = static_cast<StreamState*>(userdata);
    if (st->cancelled || (st->abortFlag && st->abortFlag->load(std::memory_order_relaxed))) {
        st->cancelled = true;
        return 0;
    }
    if (st->file) {
        if (std::fwrite(ptr, 1, total, st->file) != total) {
            st->writeError = true;
            return 0;
        }
    } else if (st->onChunk && *st->onChunk) {
        if (!(*st->onChunk)(reinterpret_cast<const uint8_t*>(ptr), total)) {
            st->cancelled = true;
            return 0;
        }
    }
    st->downloaded += static_cast<int64_t>(total);
    return total;
}

int xferInfoCb(void* clientp, curl_off_t dltotal, curl_off_t dlnow, curl_off_t, curl_off_t) {
    auto* st = static_cast<StreamState*>(clientp);
    if ((st->abortFlag && st->abortFlag->load(std::memory_order_relaxed)) || isPspCancelPressed()) {
        st->cancelled = true;
        return 1;
    }
    if (!isPspWifiUp()) {
        return 1;
    }
    if (st->onProgress && *st->onProgress) {
        auto now = std::chrono::steady_clock::now();
        if (!st->hasProgressTick || (dltotal > 0 && dlnow >= dltotal) ||
            std::chrono::duration_cast<std::chrono::milliseconds>(now - st->lastProgressTick).count() >= 150) {
            st->lastProgressTick = now;
            st->hasProgressTick = true;
            if (!(*st->onProgress)(static_cast<int64_t>(dlnow), static_cast<int64_t>(dltotal))) {
                st->cancelled = true;
                return 1;
            }
        }
    }
    return 0;
}

bool isTlsCurlCode(CURLcode code) {
    return code == CURLE_SSL_CONNECT_ERROR ||
           code == CURLE_PEER_FAILED_VERIFICATION ||
           code == CURLE_SSL_CACERT_BADFILE ||
           code == CURLE_SSL_ISSUER_ERROR;
}

bool interruptedRead(CURLcode code) {
    return code == CURLE_RECV_ERROR || code == CURLE_SEND_ERROR || code == CURLE_GOT_NOTHING ||
           code == CURLE_COULDNT_CONNECT || code == CURLE_COULDNT_RESOLVE_HOST ||
           code == CURLE_OPERATION_TIMEDOUT || code == CURLE_PARTIAL_FILE ||
           code == CURLE_ABORTED_BY_CALLBACK;
}

#ifdef __PSP__
struct TlsVerifyDiag {
    int caCount = 0;
    int firstFailDepth = -1;
    uint32_t allFlags = 0;
    int libcYear = 0;
    int utcYear = 0;
};

bool getReliableUtcTime(mbedtls_x509_time& out) {
    if (StorageManager::hasSyncedHttpClock()) {
        int64_t epoch = StorageManager::currentUtcEpoch();
        if (epoch > 1577836800LL) { // >= 2020-01-01
            std::time_t tt = static_cast<std::time_t>(epoch);
            struct tm utc{};
            if (gmtime_r(&tt, &utc)) {
                out.year = utc.tm_year + 1900;
                out.mon = utc.tm_mon + 1;
                out.day = utc.tm_mday;
                out.hour = utc.tm_hour;
                out.min = utc.tm_min;
                out.sec = utc.tm_sec;
                return true;
            }
        }
    }
    ScePspDateTime dt{};
    if (sceRtcGetCurrentClock(&dt, 0) >= 0 && dt.year >= 2020) {
        out.year = dt.year;
        out.mon = dt.month;
        out.day = dt.day;
        out.hour = dt.hour;
        out.min = dt.minute;
        out.sec = dt.second;
        return true;
    }
    return false;
}

int compareX509Time(const mbedtls_x509_time& a, const mbedtls_x509_time& b) {
    if (a.year != b.year) return (a.year < b.year) ? -1 : 1;
    if (a.mon != b.mon) return (a.mon < b.mon) ? -1 : 1;
    if (a.day != b.day) return (a.day < b.day) ? -1 : 1;
    if (a.hour != b.hour) return (a.hour < b.hour) ? -1 : 1;
    if (a.min != b.min) return (a.min < b.min) ? -1 : 1;
    if (a.sec != b.sec) return (a.sec < b.sec) ? -1 : 1;
    return 0;
}

int pspMbedVerifyCb(void* data, mbedtls_x509_crt* crt, int depth, uint32_t* flags) {
    auto* diag = static_cast<TlsVerifyDiag*>(data);
    if (!flags) return 0;
    if (crt && ((*flags) & (MBEDTLS_X509_BADCERT_EXPIRED | MBEDTLS_X509_BADCERT_FUTURE))) {
        mbedtls_x509_time now{};
        if (getReliableUtcTime(now)) {
            if (diag) diag->utcYear = now.year;
            if (compareX509Time(now, crt->valid_from) >= 0) {
                *flags &= ~static_cast<uint32_t>(MBEDTLS_X509_BADCERT_FUTURE);
            }
            if (compareX509Time(now, crt->valid_to) <= 0) {
                *flags &= ~static_cast<uint32_t>(MBEDTLS_X509_BADCERT_EXPIRED);
            }
        }
    }
    if (diag && *flags != 0) {
        if (diag->firstFailDepth < 0) diag->firstFailDepth = depth;
        diag->allFlags |= *flags;
    }
    return 0;
}

CURLcode pspMbedSslCtxCb(CURL* /*curl*/, void* sslCtx, void* userp) {
    auto* conf = static_cast<mbedtls_ssl_config*>(sslCtx);
    auto* diag = static_cast<TlsVerifyDiag*>(userp);
    if (!conf || !diag) return CURLE_OK;
    int count = 0;
    for (const mbedtls_x509_crt* c = conf->ca_chain; c != nullptr; c = c->next) {
        if (c->raw.len > 0) ++count;
    }
    diag->caCount = count;
    std::time_t nowTt = std::time(nullptr);
    struct tm utc{};
    if (gmtime_r(&nowTt, &utc)) diag->libcYear = utc.tm_year + 1900;
    mbedtls_ssl_conf_verify(conf, pspMbedVerifyCb, diag);
    return CURLE_OK;
}
#endif

} // namespace

CurlHttpClient::CurlHttpClient() {
    curl_global_init(CURL_GLOBAL_DEFAULT);
}

CurlHttpClient::~CurlHttpClient() {
    closePersistentHandle();
    curl_global_cleanup();
}

void CurlHttpClient::setBearerToken(const std::string& token) { bearerToken_ = token; }
void CurlHttpClient::setSessionCookie(const std::string& cookie) { sessionCookie_ = cookie; }
void CurlHttpClient::setAuthOrigin(const std::string& origin) { authOrigin_ = origin; }
void CurlHttpClient::setAllowInsecureTls(bool allow) { allowInsecureTls_ = allow; }
void CurlHttpClient::setCaBundlePath(const std::string& path) { caBundlePath_ = path; }
std::string CurlHttpClient::sessionCookie() const { return sessionCookie_; }
std::string CurlHttpClient::lastTransferTag() const { return lastTransferTag_; }

bool CurlHttpClient::isUrlSameAuthOrigin(const std::string& url) const {
    if (authOrigin_.empty() || url.empty()) return false;
    auto a = normalizeServerAddress(authOrigin_);
    auto b = normalizeServerAddress(url);
    if (!a.valid || !b.valid) return false;
    return a.scheme == b.scheme && a.host == b.host && a.port == b.port;
}

void CurlHttpClient::closePersistentHandle() {
    if (easyHandle_) {
        curl_easy_cleanup(static_cast<CURL*>(easyHandle_));
        easyHandle_ = nullptr;
    }
    if (multiHandle_) {
        curl_multi_cleanup(static_cast<CURLM*>(multiHandle_));
        multiHandle_ = nullptr;
    }
}

void CurlHttpClient::requestAbort() { abortRequested_.store(true, std::memory_order_relaxed); }
void CurlHttpClient::clearAbort() { abortRequested_.store(false, std::memory_order_relaxed); }

#ifndef ROMMPSP_APP_VERSION
#define ROMMPSP_APP_VERSION "0.5.2"
#endif

static void applyCommonCurlOpts(
    CURL* curl,
    const std::string& caBundle,
    bool allowInsecure,
    int timeoutSec,
    int connectTimeoutSec = 15
) {
    curl_easy_setopt(curl, CURLOPT_USERAGENT, "RomMulus-PSP/" ROMMPSP_APP_VERSION);
    curl_easy_setopt(curl, CURLOPT_NOSIGNAL, 1L);
    curl_easy_setopt(curl, CURLOPT_IPRESOLVE, CURL_IPRESOLVE_V4); // PSP has no IPv6; avoids AAAA resolver stalls!
    curl_easy_setopt(curl, CURLOPT_HTTP_VERSION, CURL_HTTP_VERSION_1_1);
    curl_easy_setopt(curl, CURLOPT_MAXREDIRS, 5L);
    curl_easy_setopt(curl, CURLOPT_CONNECTTIMEOUT, static_cast<long>(connectTimeoutSec));
    curl_easy_setopt(curl, CURLOPT_TIMEOUT, static_cast<long>(timeoutSec));
    curl_easy_setopt(curl, CURLOPT_BUFFERSIZE, 16384L);
    curl_easy_setopt(curl, CURLOPT_ACCEPT_ENCODING, ""); // Allow gzip JSON compression on PSP 802.11b Wi-Fi!
    if (allowInsecure) {
        curl_easy_setopt(curl, CURLOPT_SSL_VERIFYPEER, 0L);
        curl_easy_setopt(curl, CURLOPT_SSL_VERIFYHOST, 0L);
    } else {
        curl_easy_setopt(curl, CURLOPT_SSL_VERIFYPEER, 1L);
        curl_easy_setopt(curl, CURLOPT_SSL_VERIFYHOST, 2L);
        if (!caBundle.empty()) {
            curl_easy_setopt(curl, CURLOPT_CAINFO, caBundle.c_str());
            // Clear libcurl's build-host default CAPATH (/etc/ssl/certs), which fails mbedTLS on PSP.
            curl_easy_setopt(curl, CURLOPT_CAPATH, nullptr);
        }
#ifdef __PSP__
        else {
            curl_easy_setopt(curl, CURLOPT_CAPATH, nullptr);
        }
#endif
    }
}

bool CurlHttpClient::prepareNetwork(HttpResponse& response) {
    if (abortRequested_.load(std::memory_order_relaxed)) {
        response.cancelled = true;
        response.errorMessage = "Cancelled";
        return false;
    }
    if (networkCheck_ ? networkCheck_() : isPspWifiUp()) return true;
    closePersistentHandle();
    response.errorMessage = "Wi-Fi unavailable";
    return false;
}

HttpResponse CurlHttpClient::execute(const HttpRequest& request) {
    bool retry = false;
    auto response = executeOnce(request, retry);
    if (!retry) return response;
    return executeOnce(request, retry);
}

HttpResponse CurlHttpClient::executeOnce(const HttpRequest& request, bool& retry) {
    retry = false;
    HttpResponse resp;
    if (!prepareNetwork(resp)) return resp;
    if (!easyHandle_) {
        easyHandle_ = curl_easy_init();
    } else {
        curl_easy_reset(static_cast<CURL*>(easyHandle_));
    }
    CURL* curl = static_cast<CURL*>(easyHandle_);
    if (!curl) {
        resp.errorMessage = "curl_easy_init failed";
        return resp;
    }

    const bool sameOrigin = isUrlSameAuthOrigin(request.url);
    const bool attachAuth = !request.omitAuth && sameOrigin;
    // Scope allowInsecureTls_ strictly to the user's configured RomM server origin!
    const bool effInsecureTls = allowInsecureTls_ && sameOrigin;
    const bool manualRedirect = request.followRedirects && (attachAuth || effInsecureTls);

    const int timeout = request.waitForCompletion ? request.timeoutSeconds : std::min(request.timeoutSeconds, 20);
    applyCommonCurlOpts(curl, caBundlePath_, effInsecureTls, timeout);
    curl_easy_setopt(curl, CURLOPT_URL, request.url.c_str());
    if (request.waitForCompletion || request.freshConnection) {
        curl_easy_setopt(curl, CURLOPT_FRESH_CONNECT, 1L);
    }
    if (request.freshConnection) curl_easy_setopt(curl, CURLOPT_FORBID_REUSE, 1L);
    if (!request.waitForCompletion) {
        curl_easy_setopt(curl, CURLOPT_LOW_SPEED_LIMIT, 256L);
        curl_easy_setopt(curl, CURLOPT_LOW_SPEED_TIME, 10L);
    }
    // Never auto-follow redirects while attaching credentials OR while insecure TLS is enabled
    // (prevents libcurl forwarding headers/cookies or skipping TLS verification cross-origin!).
    curl_easy_setopt(curl, CURLOPT_FOLLOWLOCATION, (request.followRedirects && !manualRedirect) ? 1L : 0L);

    if (request.method == "POST") {
        curl_easy_setopt(curl, CURLOPT_POST, 1L);
        curl_easy_setopt(curl, CURLOPT_POSTFIELDS, request.body.data());
        curl_easy_setopt(curl, CURLOPT_POSTFIELDSIZE, static_cast<long>(request.body.size()));
    } else if (request.method != "GET") {
        curl_easy_setopt(curl, CURLOPT_CUSTOMREQUEST, request.method.c_str());
        if (!request.body.empty()) {
            curl_easy_setopt(curl, CURLOPT_POSTFIELDS, request.body.data());
            curl_easy_setopt(curl, CURLOPT_POSTFIELDSIZE, static_cast<long>(request.body.size()));
        }
    }

    if (request.rangeStart >= 0) {
        std::string range = std::to_string(request.rangeStart) + "-";
        if (request.rangeEnd >= request.rangeStart) range += std::to_string(request.rangeEnd);
        curl_easy_setopt(curl, CURLOPT_RANGE, range.c_str());
    }

    struct curl_slist* hdrs = nullptr;
    bool hasAuthHeader = false;
    bool hasCsrfHeader = false;
    for (const auto& kv : request.headers) {
        if (kv.first == "Authorization" || kv.first == "authorization") hasAuthHeader = true;
        if (kv.first == "X-CSRFToken" || kv.first == "x-csrftoken") hasCsrfHeader = true;
        std::string line = kv.first + ": " + kv.second;
        hdrs = curl_slist_append(hdrs, line.c_str());
    }
    if (attachAuth) {
        if (!hasAuthHeader && !bearerToken_.empty()) {
            std::string line = "Authorization: Bearer " + bearerToken_;
            hdrs = curl_slist_append(hdrs, line.c_str());
        }
        if (!sessionCookie_.empty()) {
            curl_easy_setopt(curl, CURLOPT_COOKIE, sessionCookie_.c_str());
            if (!hasCsrfHeader && request.method != "GET" && request.method != "HEAD") {
                std::string csrf = extractCookieValue(sessionCookie_, "romm_csrftoken");
                if (!csrf.empty()) {
                    std::string line = "X-CSRFToken: " + csrf;
                    hdrs = curl_slist_append(hdrs, line.c_str());
                }
            }
        }
    }
    if (hdrs) curl_easy_setopt(curl, CURLOPT_HTTPHEADER, hdrs);

    FILE* outFile = nullptr;
    if (!request.responseFilePath.empty()) {
        outFile = std::fopen(request.responseFilePath.c_str(), "wb");
        if (!outFile) {
            if (hdrs) curl_slist_free_all(hdrs);
            resp.errorMessage = "Failed opening output file";
            return resp;
        }
    }

    ExecBodyState bodySt;
    bodySt.request = &request;
    bodySt.out = &resp.body;
    bodySt.file = outFile;
    bodySt.abortFlag = &abortRequested_;
    bodySt.maxBytes = request.maxResponseBytes;

    std::string capturedCookies = attachAuth ? sessionCookie_ : std::string{};
    HeaderCollector hdrCol{&resp.headers, attachAuth ? &capturedCookies : nullptr};

    curl_easy_setopt(curl, CURLOPT_WRITEFUNCTION, writeToExecBodyCb);
    curl_easy_setopt(curl, CURLOPT_WRITEDATA, &bodySt);
    curl_easy_setopt(curl, CURLOPT_HEADERFUNCTION, headerCb);
    curl_easy_setopt(curl, CURLOPT_HEADERDATA, &hdrCol);
    curl_easy_setopt(curl, CURLOPT_NOPROGRESS, 0L);
    curl_easy_setopt(curl, CURLOPT_XFERINFOFUNCTION, execXferInfoCb);
    curl_easy_setopt(curl, CURLOPT_XFERINFODATA, &bodySt);

    CURLcode code = performTransfer(multiHandle_, curl, abortRequested_, bodySt.aborted,
                                    request.allowCancel && !request.waitForCompletion);
    if (outFile) {
        if (std::fflush(outFile) != 0) bodySt.writeError = true;
        if (std::fclose(outFile) != 0) bodySt.writeError = true;
    }
    if (hdrs) curl_slist_free_all(hdrs);

    long httpCode = 0;
    curl_easy_getinfo(curl, CURLINFO_RESPONSE_CODE, &httpCode);
    resp.statusCode = static_cast<int>(httpCode);
    if (code != CURLE_OK || bodySt.aborted) {
        // Tear down persistent easy handle on any error/cancel so a half-open socket never stalls future requests!
        closePersistentHandle();
        // Only restart reads. A missing POST response does not mean the
        // server failed to claim a stream or write a save.
        retry = (request.method == "GET" || request.method == "HEAD") &&
                !request.waitForCompletion && !bodySt.aborted && !bodySt.exceededMax && !bodySt.writeError &&
                interruptedRead(code);
    }

    if (attachAuth && !capturedCookies.empty()) {
        sessionCookie_ = capturedCookies;
        resp.setCookieHeader = capturedCookies;
    }

    // Manually follow same-origin or credential-stripped cross-origin redirects
    if (code == CURLE_OK && !bodySt.writeError && !bodySt.exceededMax && !bodySt.aborted &&
        manualRedirect &&
        (resp.statusCode == 301 || resp.statusCode == 302 || resp.statusCode == 303 ||
         resp.statusCode == 307 || resp.statusCode == 308)) {
        if (!request.responseFilePath.empty()) StorageManager::removeFile(request.responseFilePath);
        std::string loc;
        for (const auto& h : resp.headers) {
            std::string lk = h.first;
            for (char& c : lk) if (c >= 'A' && c <= 'Z') c = static_cast<char>(c - 'A' + 'a');
            if (lk == "location") { loc = h.second; break; }
        }
        if (!loc.empty()) {
            HttpRequest next = request;
            next.url = resolveRedirectLocation(request.url, loc);
            if (!next.url.empty()) {
                bool nextSameOrigin = isUrlSameAuthOrigin(next.url);
                // Convert 301/302/303 non-HEAD redirects to GET without body; refuse cross-origin 307/308 POST
                if (resp.statusCode == 301 || resp.statusCode == 302 || resp.statusCode == 303) {
                    if (next.method != "GET" && next.method != "HEAD") {
                        next.method = "GET";
                        next.body.clear();
                    }
                } else if (!nextSameOrigin && next.method != "GET" && next.method != "HEAD") {
                    resp.statusCode = 0;
                    resp.errorMessage = "Refused cross-origin redirect on " + next.method;
                    return resp;
                }
                next.followRedirects = false; // Single safe hop (or cross-origin without auth/insecure TLS)
                if (!nextSameOrigin) {
                    next.omitAuth = true;
                    // Strip caller-supplied sensitive headers before leaving authOrigin_
                    for (auto it = next.headers.begin(); it != next.headers.end(); ) {
                        std::string lk = it->first;
                        for (char& c : lk) if (c >= 'A' && c <= 'Z') c = static_cast<char>(c - 'A' + 'a');
                        if (lk == "authorization" || lk == "cookie" || lk == "x-csrftoken") {
                            it = next.headers.erase(it);
                        } else {
                            ++it;
                        }
                    }
                    next.followRedirects = true; // Safe once auth & insecure TLS are stripped
                }
                return execute(next);
            }
        }
    }

    if (code != CURLE_OK || bodySt.writeError || bodySt.exceededMax || bodySt.aborted) {
        if (!request.responseFilePath.empty()) StorageManager::removeFile(request.responseFilePath);
        resp.statusCode = 0;
        resp.cancelled = bodySt.aborted;
        resp.tlsError = isTlsCurlCode(code);
        if (bodySt.aborted) resp.errorMessage = "Cancelled";
        else if (bodySt.exceededMax) resp.errorMessage = "Response exceeded size cap";
        else if (bodySt.writeError) resp.errorMessage = "SD card write failed";
        else resp.errorMessage = curl_easy_strerror(code);
    } else if (!request.responseFilePath.empty() && !resp.ok()) {
        StorageManager::removeFile(request.responseFilePath);
    }
    return resp;
}

HttpResponse CurlHttpClient::uploadMultipart(
    const std::string& url,
    const std::map<std::string, std::string>& headers,
    const std::vector<MultipartPart>& parts,
    int timeoutSeconds
) {
    // Reuse persistent handle (avoid opening a second concurrent mbedTLS+lwIP socket!),
    // suppress Expect: 100-continue, and pace uploads to 4 KB chunks for lwIP's ~11 KB TCP_SND_BUF.
    HttpResponse resp;
    for (int attempt = 0; attempt < 2; ++attempt) {
        resp = HttpResponse{};
        if (attempt > 0) {
            closePersistentHandle();
        }
        if (!prepareNetwork(resp)) return resp;
        if (!easyHandle_) {
            easyHandle_ = curl_easy_init();
        } else {
            curl_easy_reset(static_cast<CURL*>(easyHandle_));
        }
        CURL* curl = static_cast<CURL*>(easyHandle_);
        if (!curl) {
            resp.errorMessage = "curl_easy_init failed";
            return resp;
        }

        int effTimeout = std::max(timeoutSeconds, 120);
        const bool sameOrigin = isUrlSameAuthOrigin(url);
        applyCommonCurlOpts(curl, caBundlePath_, allowInsecureTls_ && sameOrigin, effTimeout, 20);
        curl_easy_setopt(curl, CURLOPT_URL, url.c_str());
        curl_easy_setopt(curl, CURLOPT_UPLOAD_BUFFERSIZE, 4096L);
        curl_easy_setopt(curl, CURLOPT_EXPECT_100_TIMEOUT_MS, 0L);

        struct curl_slist* hdrs = nullptr;
        // Explicitly disable Expect: 100-continue (avoids nginx/lwIP stalls on >1 KB uploads!)
        hdrs = curl_slist_append(hdrs, "Expect:");
        for (const auto& kv : headers) {
            std::string line = kv.first + ": " + kv.second;
            hdrs = curl_slist_append(hdrs, line.c_str());
        }
        if (sameOrigin && !bearerToken_.empty()) {
            std::string line = "Authorization: Bearer " + bearerToken_;
            hdrs = curl_slist_append(hdrs, line.c_str());
        }
        if (sameOrigin && !sessionCookie_.empty()) {
            curl_easy_setopt(curl, CURLOPT_COOKIE, sessionCookie_.c_str());
            std::string csrf = extractCookieValue(sessionCookie_, "romm_csrftoken");
            if (!csrf.empty()) {
                std::string line = "X-CSRFToken: " + csrf;
                hdrs = curl_slist_append(hdrs, line.c_str());
            }
        }
        if (hdrs) curl_easy_setopt(curl, CURLOPT_HTTPHEADER, hdrs);

        curl_mime* mime = curl_mime_init(curl);
        for (const auto& part : parts) {
            curl_mimepart* mp = curl_mime_addpart(mime);
            curl_mime_name(mp, part.fieldName.c_str());
            if (!part.fileName.empty()) curl_mime_filename(mp, part.fileName.c_str());
            if (!part.contentType.empty()) curl_mime_type(mp, part.contentType.c_str());
            curl_mime_data(mp, reinterpret_cast<const char*>(part.data.data()), part.data.size());
        }
        curl_easy_setopt(curl, CURLOPT_MIMEPOST, mime);

        ExecBodyState bodySt;
        bodySt.out = &resp.body;
        bodySt.abortFlag = &abortRequested_;
        std::string capturedCookies = sameOrigin ? sessionCookie_ : std::string{};
        HeaderCollector hdrCol{&resp.headers, sameOrigin ? &capturedCookies : nullptr};

        curl_easy_setopt(curl, CURLOPT_WRITEFUNCTION, writeToExecBodyCb);
        curl_easy_setopt(curl, CURLOPT_WRITEDATA, &bodySt);
        curl_easy_setopt(curl, CURLOPT_HEADERFUNCTION, headerCb);
        curl_easy_setopt(curl, CURLOPT_HEADERDATA, &hdrCol);
        curl_easy_setopt(curl, CURLOPT_NOPROGRESS, 0L);
        curl_easy_setopt(curl, CURLOPT_XFERINFOFUNCTION, execXferInfoCb);
        curl_easy_setopt(curl, CURLOPT_XFERINFODATA, &bodySt);

        CURLcode code = performTransfer(multiHandle_, curl, abortRequested_, bodySt.aborted);
        long httpCode = 0;
        curl_easy_getinfo(curl, CURLINFO_RESPONSE_CODE, &httpCode);
        resp.statusCode = static_cast<int>(httpCode);
        if (sameOrigin && !capturedCookies.empty()) sessionCookie_ = capturedCookies;
        if (code != CURLE_OK || bodySt.aborted) {
            resp.statusCode = 0;
            resp.cancelled = bodySt.aborted;
            resp.tlsError = isTlsCurlCode(code);
            resp.errorMessage = bodySt.aborted ? "Cancelled" : curl_easy_strerror(code);
        }

        curl_mime_free(mime);
        if (hdrs) curl_slist_free_all(hdrs);

        if (resp.cancelled || (code == CURLE_OK && resp.ok())) {
            return resp;
        }
        // Do not duplicate an upload when only the response was lost.
        if (code != CURLE_COULDNT_CONNECT && code != CURLE_COULDNT_RESOLVE_HOST) {
            return resp;
        }
    }
    return resp;
}

HttpResponse CurlHttpClient::downloadToFile(
    const std::string& url,
    const std::string& destinationPath,
    const TransferProgressFn& progress,
    int64_t rangeStart,
    int64_t rangeEnd,
    bool omitAuth
) {
    HttpResponse resp;
    if (!prepareNetwork(resp)) return resp;
    // Free the API persistent socket/mbedTLS context before opening a large ROM download stream!
    closePersistentHandle();

    size_t slash = destinationPath.rfind('/');
    if (slash != std::string::npos) {
        StorageManager::mkdirRecursive(destinationPath.substr(0, slash));
    }

    std::string curUrl = url;
    bool curOmitAuth = omitAuth;
    std::string tmpPath = destinationPath + ".part";

    bool retried = false;
    for (int hop = 0; hop <= 5;) {
        resp = HttpResponse{};
        FILE* f = std::fopen(tmpPath.c_str(), "wb");
        if (!f) {
            resp.errorMessage = "Cannot create file: " + destinationPath;
            return resp;
        }
        std::setvbuf(f, nullptr, _IOFBF, 65536);

        CURL* curl = curl_easy_init();
        if (!curl) {
            std::fclose(f);
            StorageManager::removeFile(tmpPath);
            resp.errorMessage = "curl_easy_init failed";
            return resp;
        }

        const bool sameOrigin = isUrlSameAuthOrigin(curUrl);
        const bool attachAuth = !curOmitAuth && sameOrigin;
        // External downloads ALWAYS enforce strict TLS verification!
        const bool effInsecureTls = allowInsecureTls_ && sameOrigin;
#ifdef __PSP__
        if (!effInsecureTls && caBundlePath_.empty() && curUrl.rfind("https://", 0) == 0) {
            std::fclose(f);
            StorageManager::removeFile(tmpPath);
            curl_easy_cleanup(curl);
            resp.tlsError = true;
            resp.errorMessage = "Missing cacert.pem beside EBOOT.PBP";
            return resp;
        }
#endif

        // Rely on low-speed timeout (no fixed total cap) so 1+ GB PSP ISOs never time out on 802.11b Wi-Fi.
        // Always handle redirects manually so each hop frees its mbedTLS/CA context and gets a fresh
        // 30s connect budget (needed on 333 MHz PSP for GitHub -> release-assets TLS handshakes).
        applyCommonCurlOpts(curl, caBundlePath_, effInsecureTls, 0, 30);
        char errBuf[CURL_ERROR_SIZE] = {};
        curl_easy_setopt(curl, CURLOPT_ERRORBUFFER, errBuf);
#ifdef __PSP__
        TlsVerifyDiag tlsDiag{};
        if (!effInsecureTls && curUrl.rfind("https://", 0) == 0) {
            curl_easy_setopt(curl, CURLOPT_SSL_CTX_FUNCTION, pspMbedSslCtxCb);
            curl_easy_setopt(curl, CURLOPT_SSL_CTX_DATA, &tlsDiag);
        }
#endif
        curl_easy_setopt(curl, CURLOPT_ACCEPT_ENCODING, nullptr); // Never ask nginx/RomM to gzip binary ROMs!
        curl_easy_setopt(curl, CURLOPT_URL, curUrl.c_str());
        curl_easy_setopt(curl, CURLOPT_FOLLOWLOCATION, 0L);
        curl_easy_setopt(curl, CURLOPT_LOW_SPEED_LIMIT, 512L);
        curl_easy_setopt(curl, CURLOPT_LOW_SPEED_TIME, 45L);
        curl_easy_setopt(curl, CURLOPT_BUFFERSIZE, 65536L);

        if (rangeStart >= 0) {
            std::string range = std::to_string(rangeStart) + "-";
            if (rangeEnd >= rangeStart) range += std::to_string(rangeEnd);
            curl_easy_setopt(curl, CURLOPT_RANGE, range.c_str());
        }

        struct curl_slist* hdrs = nullptr;
        if (attachAuth) {
            if (!bearerToken_.empty()) {
                std::string line = "Authorization: Bearer " + bearerToken_;
                hdrs = curl_slist_append(hdrs, line.c_str());
            }
            if (!sessionCookie_.empty()) {
                curl_easy_setopt(curl, CURLOPT_COOKIE, sessionCookie_.c_str());
            }
        }
        if (hdrs) curl_easy_setopt(curl, CURLOPT_HTTPHEADER, hdrs);

        StreamState st;
        st.file = f;
        st.onProgress = &progress;
        st.abortFlag = &abortRequested_;

        HeaderCollector hdrCol{&resp.headers, nullptr};
        curl_easy_setopt(curl, CURLOPT_WRITEFUNCTION, streamWriteCb);
        curl_easy_setopt(curl, CURLOPT_WRITEDATA, &st);
        curl_easy_setopt(curl, CURLOPT_HEADERFUNCTION, headerCb);
        curl_easy_setopt(curl, CURLOPT_HEADERDATA, &hdrCol);
        curl_easy_setopt(curl, CURLOPT_NOPROGRESS, 0L);
        curl_easy_setopt(curl, CURLOPT_XFERINFOFUNCTION, xferInfoCb);
        curl_easy_setopt(curl, CURLOPT_XFERINFODATA, &st);

        CURLcode code = performTransfer(multiHandle_, curl, abortRequested_, st.cancelled);
        long httpCode = 0;
        curl_easy_getinfo(curl, CURLINFO_RESPONSE_CODE, &httpCode);
        resp.statusCode = static_cast<int>(httpCode);

        if (std::fflush(f) != 0) st.writeError = true;
        if (std::fclose(f) != 0) st.writeError = true;
        if (hdrs) curl_slist_free_all(hdrs);
        curl_easy_cleanup(curl);
        closePersistentHandle();

        // Follow redirect safely (freeing previous TLS context & stripping auth/insecure TLS cross-origin)
        if (code == CURLE_OK && !st.cancelled && !st.writeError &&
            (resp.statusCode == 301 || resp.statusCode == 302 || resp.statusCode == 303 ||
             resp.statusCode == 307 || resp.statusCode == 308)) {
            StorageManager::removeFile(tmpPath);
            if (hop >= 5) {
                resp.statusCode = 0;
                resp.errorMessage = "Too many redirects";
                return resp;
            }
            std::string loc;
            for (const auto& h : resp.headers) {
                std::string lk = h.first;
                for (char& c : lk) if (c >= 'A' && c <= 'Z') c = static_cast<char>(c - 'A' + 'a');
                if (lk == "location") { loc = h.second; break; }
            }
            std::string nextUrl = loc.empty() ? std::string{} : resolveRedirectLocation(curUrl, loc);
            if (nextUrl.empty()) {
                resp.statusCode = 0;
                resp.errorMessage = "Invalid redirect Location";
                return resp;
            }
            curUrl = std::move(nextUrl);
            curOmitAuth = curOmitAuth || !isUrlSameAuthOrigin(curUrl);
            retried = false;
            ++hop;
            continue;
        }

        if (code != CURLE_OK || !resp.ok() || st.cancelled || st.writeError) {
            StorageManager::removeFile(tmpPath);
            // Restart the temporary file once on link loss, never append to
            // an unverified partial response or overwrite the installed file.
            if (!retried && !st.cancelled && !st.writeError && interruptedRead(code) &&
                (st.downloaded == 0 || code == CURLE_ABORTED_BY_CALLBACK || !isPspWifiUp())) {
                retried = true;
                if (!prepareNetwork(resp)) return resp;
                continue;
            }
            int origStatus = resp.statusCode;
            if (code != CURLE_OK || st.cancelled || st.writeError) {
                resp.statusCode = 0;
            }
            resp.cancelled = st.cancelled;
            resp.tlsError = isTlsCurlCode(code);
            if (st.cancelled) resp.errorMessage = "Cancelled";
            else if (st.writeError) resp.errorMessage = "SD card write failed (full?)";
            else if (code != CURLE_OK) {
#ifdef __PSP__
                if (resp.tlsError && tlsDiag.allFlags != 0) {
                    auto parsedHost = normalizeServerAddress(curUrl);
                    char diagMsg[160];
                    std::snprintf(
                        diagMsg, sizeof(diagMsg),
                        "TLS %s f=0x%x d=%d ca=%d y=%d/%d",
                        parsedHost.valid ? parsedHost.host.c_str() : "https",
                        static_cast<unsigned>(tlsDiag.allFlags),
                        tlsDiag.firstFailDepth,
                        tlsDiag.caCount,
                        tlsDiag.libcYear,
                        tlsDiag.utcYear
                    );
                    resp.errorMessage = diagMsg;
                } else if (errBuf[0] != '\0') {
                    resp.errorMessage = errBuf;
                } else {
                    resp.errorMessage = curl_easy_strerror(code);
                }
#else
                resp.errorMessage = (errBuf[0] != '\0') ? std::string(errBuf) : std::string(curl_easy_strerror(code));
#endif
            }
            else resp.errorMessage = "HTTP " + std::to_string(origStatus);
            return resp;
        }

        // Crash-safe replace on FatFs: move existing file aside to .old, rename .part -> dst, then remove .old
        std::string oldPath = destinationPath + ".old";
        bool hadExisting = StorageManager::fileExists(destinationPath);
        if (hadExisting) {
            StorageManager::removeFile(oldPath);
            if (std::rename(destinationPath.c_str(), oldPath.c_str()) != 0) {
                StorageManager::removeFile(tmpPath);
                resp.statusCode = 0;
                resp.errorMessage = "Failed replacing existing file";
                return resp;
            }
        }
        if (std::rename(tmpPath.c_str(), destinationPath.c_str()) != 0) {
            if (hadExisting) std::rename(oldPath.c_str(), destinationPath.c_str());
            StorageManager::removeFile(tmpPath);
            resp.statusCode = 0;
            resp.errorMessage = "Failed finalizing downloaded file";
            return resp;
        }
        if (hadExisting) StorageManager::removeFile(oldPath);
        lastTransferTag_ = "curl";
        return resp;
    }
    resp.statusCode = 0;
    resp.errorMessage = "Too many redirects";
    return resp;
}

HttpResponse CurlHttpClient::downloadStream(
    const std::string& url,
    const StreamChunkFn& onChunk,
    const TransferProgressFn& progress,
    int64_t rangeStart,
    int64_t rangeEnd,
    bool omitAuth
) {
    HttpResponse resp;
    if (!prepareNetwork(resp)) return resp;
    CURL* curl = curl_easy_init();
    if (!curl) {
        resp.errorMessage = "curl_easy_init failed";
        return resp;
    }

    const bool sameOrigin = isUrlSameAuthOrigin(url);
    const bool attachAuth = !omitAuth && sameOrigin;
    const bool effInsecureTls = allowInsecureTls_ && sameOrigin;
    applyCommonCurlOpts(curl, caBundlePath_, effInsecureTls, 1200, 30);
    curl_easy_setopt(curl, CURLOPT_URL, url.c_str());
    curl_easy_setopt(curl, CURLOPT_FOLLOWLOCATION, (attachAuth || effInsecureTls) ? 0L : 1L);

    if (rangeStart >= 0) {
        std::string range = std::to_string(rangeStart) + "-";
        if (rangeEnd >= rangeStart) range += std::to_string(rangeEnd);
        curl_easy_setopt(curl, CURLOPT_RANGE, range.c_str());
    }

    struct curl_slist* hdrs = nullptr;
    if (attachAuth) {
        if (!bearerToken_.empty()) {
            std::string line = "Authorization: Bearer " + bearerToken_;
            hdrs = curl_slist_append(hdrs, line.c_str());
        }
        if (!sessionCookie_.empty()) {
            curl_easy_setopt(curl, CURLOPT_COOKIE, sessionCookie_.c_str());
        }
    }
    if (hdrs) curl_easy_setopt(curl, CURLOPT_HTTPHEADER, hdrs);

    StreamState st;
    st.onChunk = &onChunk;
    st.onProgress = &progress;
    st.abortFlag = &abortRequested_;

    HeaderCollector hdrCol{&resp.headers, nullptr};
    curl_easy_setopt(curl, CURLOPT_WRITEFUNCTION, streamWriteCb);
    curl_easy_setopt(curl, CURLOPT_WRITEDATA, &st);
    curl_easy_setopt(curl, CURLOPT_HEADERFUNCTION, headerCb);
    curl_easy_setopt(curl, CURLOPT_HEADERDATA, &hdrCol);
    curl_easy_setopt(curl, CURLOPT_NOPROGRESS, 0L);
    curl_easy_setopt(curl, CURLOPT_XFERINFOFUNCTION, xferInfoCb);
    curl_easy_setopt(curl, CURLOPT_XFERINFODATA, &st);

    CURLcode code = performTransfer(multiHandle_, curl, abortRequested_, st.cancelled);
    long httpCode = 0;
    curl_easy_getinfo(curl, CURLINFO_RESPONSE_CODE, &httpCode);
    resp.statusCode = static_cast<int>(httpCode);
    if (code != CURLE_OK || st.cancelled || st.writeError) {
        resp.statusCode = 0;
        resp.cancelled = st.cancelled;
        resp.tlsError = isTlsCurlCode(code);
        if (st.cancelled) resp.errorMessage = "Cancelled";
        else if (st.writeError) resp.errorMessage = "Stream write failed";
        else resp.errorMessage = curl_easy_strerror(code);
    }

    if (hdrs) curl_slist_free_all(hdrs);
    curl_easy_cleanup(curl);
    closePersistentHandle();
    return resp;
}

} // namespace rommpsp

#endif // ROMMPSP_HAS_LIBCURL

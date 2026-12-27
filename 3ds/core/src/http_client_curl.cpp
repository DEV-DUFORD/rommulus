#ifdef ROMM3DS_HAS_LIBCURL

#include "romm3ds/http_client.hpp"
#include "romm3ds/storage.hpp"
#include <curl/curl.h>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#ifdef __3DS__
#include <3ds.h>
#endif

namespace romm3ds {

namespace {

size_t writeToStringCb(char* ptr, size_t size, size_t nmemb, void* userdata) {
    size_t total = size * nmemb;
    auto* out = static_cast<std::string*>(userdata);
    out->append(ptr, total);
    return total;
}

struct ExecBodyState {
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
    if (st->abortFlag && st->abortFlag->load(std::memory_order_relaxed)) {
        st->aborted = true;
        return 1; // Abort curl_easy_perform immediately on shutdown!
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
    while (!line.empty() && (line.back() == '\r' || line.back() == '\n')) {
        line.pop_back();
    }
    size_t colon = line.find(':');
    if (colon != std::string::npos) {
        std::string key = line.substr(0, colon);
        std::string val = line.substr(colon + 1);
        while (!val.empty() && (val.front() == ' ' || val.front() == '\t')) val.erase(val.begin());
        (*col->headers)[key] = val;

        // Capture Set-Cookie for session cookie auth
        std::string lowerKey = key;
        for (char& c : lowerKey) {
            if (c >= 'A' && c <= 'Z') c = static_cast<char>(c - 'A' + 'a');
        }
        if (lowerKey == "date" && !val.empty() && col->cookieJar) {
            StorageManager::syncClockFromHttpDate(val);
        }
        if (lowerKey == "set-cookie" && col->cookieJar) {
            size_t semi = val.find(';');
            std::string kv = (semi == std::string::npos) ? val : val.substr(0, semi);
            if (!kv.empty()) {
                mergeCookieString(*col->cookieJar, kv);
            }
        }
    }
    return total;
}

struct StreamState {
    const StreamChunkFn* onChunk = nullptr;
    FILE* file = nullptr;
    const TransferProgressFn* onProgress = nullptr;
    int64_t downloaded = 0;
    int64_t expectedTotal = 0;
    std::chrono::steady_clock::time_point lastProgressTick{};
    const std::atomic<bool>* abortFlag = nullptr;
    bool hasProgressTick = false;
    bool cancelled = false;
    bool writeError = false;
    bool suppressBody = false;
};

size_t streamHeaderCb(char* buffer, size_t size, size_t nitems, void* userdata) {
    size_t total = size * nitems;
    auto* st = static_cast<StreamState*>(userdata);
    std::string line(buffer, total);
    if (line.rfind("HTTP/", 0) == 0) {
        size_t sp = line.find(' ');
        if (sp != std::string::npos) {
            int code = std::atoi(line.c_str() + sp + 1);
            // Suppress all non-2xx bodies (3xx redirects AND 4xx/5xx error pages!) so error HTML
            // never gets streamed into CIA/NCSD onChunk writers or destination files!
            st->suppressBody = (code < 200 || code >= 300);
        }
    }
    return total;
}

size_t streamWriteCb(char* ptr, size_t size, size_t nmemb, void* userdata) {
    size_t total = size * nmemb;
    auto* st = static_cast<StreamState*>(userdata);
    if (st->abortFlag && st->abortFlag->load(std::memory_order_relaxed)) {
        st->cancelled = true;
        return 0;
    }
    if (st->cancelled) return 0;
    if (st->suppressBody) return total;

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

std::string extractOriginNormalized(const std::string& url) {
    size_t sp = url.find("://");
    if (sp == std::string::npos) return {};
    std::string scheme = url.substr(0, sp);
    for (char& c : scheme) {
        if (c >= 'A' && c <= 'Z') c = static_cast<char>(c - 'A' + 'a');
    }
    size_t hostStart = sp + 3;
    size_t end = url.find_first_of("/?#", hostStart);
    std::string authority = (end == std::string::npos)
        ? url.substr(hostStart)
        : url.substr(hostStart, end - hostStart);
    for (char& c : authority) {
        if (c >= 'A' && c <= 'Z') c = static_cast<char>(c - 'A' + 'a');
    }
    if (scheme == "http" && authority.size() > 3 && authority.compare(authority.size() - 3, 3, ":80") == 0) {
        authority.erase(authority.size() - 3);
    } else if (scheme == "https" && authority.size() > 4 && authority.compare(authority.size() - 4, 4, ":443") == 0) {
        authority.erase(authority.size() - 4);
    }
    if (authority.empty()) return {};
    return scheme + "://" + authority;
}

bool isRedirectStatus(int code) {
    return code == 301 || code == 302 || code == 303 || code == 307 || code == 308;
}

bool isHttpOrHttpsUrl(const std::string& url) {
    if (url.size() < 8) return false;
    std::string prefix;
    prefix.reserve(8);
    for (size_t i = 0; i < 8 && i < url.size(); ++i) {
        char c = url[i];
        if (c >= 'A' && c <= 'Z') c = static_cast<char>(c - 'A' + 'a');
        prefix.push_back(c);
    }
    return prefix.rfind("http://", 0) == 0 || prefix.rfind("https://", 0) == 0;
}

int xferInfoCb(void* clientp, curl_off_t dltotal, curl_off_t dlnow, curl_off_t, curl_off_t) {
    auto* st = static_cast<StreamState*>(clientp);
    if (st->abortFlag && st->abortFlag->load(std::memory_order_relaxed)) {
        st->cancelled = true;
        return 1;
    }
    if (st->onProgress && *st->onProgress) {
        auto now = std::chrono::steady_clock::now();
        // Throttle UI/input progress callbacks to ~8 Hz so libcurl's receive loop stays saturated!
        if (!st->hasProgressTick || (dltotal > 0 && dlnow >= dltotal) ||
            std::chrono::duration_cast<std::chrono::milliseconds>(now - st->lastProgressTick).count() >= 120) {
            st->lastProgressTick = now;
            st->hasProgressTick = true;
            if (!(*st->onProgress)(static_cast<int64_t>(dlnow), static_cast<int64_t>(dltotal))) {
                st->cancelled = true;
                return 1; // Non-zero aborts libcurl transfer
            }
        }
    }
    return 0;
}

bool isTlsCurlCode(CURLcode code) {
    return code == CURLE_SSL_CONNECT_ERROR ||
           code == CURLE_PEER_FAILED_VERIFICATION ||
           code == CURLE_SSL_CERTPROBLEM ||
           code == CURLE_SSL_CIPHER ||
           code == CURLE_SSL_CACERT_BADFILE ||
           code == CURLE_SSL_ISSUER_ERROR;
}

void applyCommonCurlOpts(
    CURL* curl,
    const std::string& caBundlePath,
    bool allowInsecureTls,
    int timeoutSeconds,
    bool followRedirects
) {
    curl_easy_setopt(curl, CURLOPT_NOSIGNAL, 1L);
#ifndef ROMM3DS_APP_VERSION
#define ROMM3DS_APP_VERSION "0.5.2"
#endif
    curl_easy_setopt(curl, CURLOPT_USERAGENT, "RomMulus-3DS/" ROMM3DS_APP_VERSION);
    curl_easy_setopt(curl, CURLOPT_CONNECTTIMEOUT, 15L);
    curl_easy_setopt(curl, CURLOPT_TIMEOUT, static_cast<long>(timeoutSeconds));
    curl_easy_setopt(curl, CURLOPT_FOLLOWLOCATION, followRedirects ? 1L : 0L);
    curl_easy_setopt(curl, CURLOPT_MAXREDIRS, 5L);
    curl_easy_setopt(curl, CURLOPT_BUFFERSIZE, 262144L);
    curl_easy_setopt(curl, CURLOPT_TCP_NODELAY, 1L);
#if LIBCURL_VERSION_NUM >= 0x075500
    curl_easy_setopt(curl, CURLOPT_PROTOCOLS_STR, "http,https");
#else
    curl_easy_setopt(curl, CURLOPT_PROTOCOLS, CURLPROTO_HTTP | CURLPROTO_HTTPS);
#endif

    if (allowInsecureTls) {
        curl_easy_setopt(curl, CURLOPT_SSL_VERIFYPEER, 0L);
        curl_easy_setopt(curl, CURLOPT_SSL_VERIFYHOST, 0L);
    } else {
        curl_easy_setopt(curl, CURLOPT_SSL_VERIFYPEER, 1L);
        curl_easy_setopt(curl, CURLOPT_SSL_VERIFYHOST, 2L);
        if (!caBundlePath.empty()) {
            curl_easy_setopt(curl, CURLOPT_CAINFO, caBundlePath.c_str());
        }
    }
}

struct curl_slist* buildAuthHeaders(
    const std::map<std::string, std::string>& extraHeaders,
    const std::string& bearerToken,
    const std::string& sessionCookie,
    bool stripSensitiveHeaders = false
) {
    struct curl_slist* list = nullptr;
    bool hasAuth = false;
    bool hasCookie = false;
    bool hasCsrf = false;
    for (const auto& kv : extraHeaders) {
        std::string lowerKey = kv.first;
        for (char& c : lowerKey) {
            if (c >= 'A' && c <= 'Z') c = static_cast<char>(c - 'A' + 'a');
        }
        if (stripSensitiveHeaders &&
            (lowerKey == "authorization" || lowerKey == "cookie" || lowerKey == "x-csrftoken")) {
            continue;
        }
        if (lowerKey == "authorization") hasAuth = true;
        if (lowerKey == "cookie") hasCookie = true;
        if (lowerKey == "x-csrftoken") hasCsrf = true;
        std::string line = kv.first + ": " + kv.second;
        list = curl_slist_append(list, line.c_str());
    }
    if (!stripSensitiveHeaders) {
        if (!hasAuth && !bearerToken.empty()) {
            std::string line = "Authorization: Bearer " + bearerToken;
            list = curl_slist_append(list, line.c_str());
        }
        if (!hasCookie && !sessionCookie.empty()) {
            std::string line = "Cookie: " + sessionCookie;
            list = curl_slist_append(list, line.c_str());
        }
        if (!hasCsrf && !sessionCookie.empty()) {
            std::string csrf = extractCookieValue(sessionCookie, "romm_csrftoken");
            if (!csrf.empty()) {
                std::string line = "X-CSRFToken: " + csrf;
                list = curl_slist_append(list, line.c_str());
            }
        }
    }
    return list;
}

#ifdef __3DS__
// Native Nintendo 3DS http:C + ssl:C hardware-TLS bulk downloader (runs on Core 1 + hardware AES/SHA
// just like FBI & hShop, delivering 5-10x faster HTTPS download speeds on Old 2DS & New 3DS!).
// Returns true if http:C handled the request (success, HTTP error, or user cancel);
// returns false ONLY if http:C could not connect/handshake before reading bytes so caller falls back to libcurl.
bool tryHttpcStreamDownload(
    const std::string& url,
    const std::string& bearerToken,
    const std::string& sessionCookie,
    bool allowInsecureTls,
    const StreamChunkFn& onChunk,
    const TransferProgressFn& progress,
    int64_t rangeStart,
    int64_t rangeEnd,
    HttpResponse& respOut,
    std::string& failDiagOut
) {
    auto recordFail = [&](const char* stage, Result rc) {
        char buf[48];
        std::snprintf(buf, sizeof(buf), "SW:%s:%08lX", stage, static_cast<unsigned long>(rc));
        failDiagOut = buf;
    };

    // On New 3DS (804 MHz + L2 cache), libcurl + -O3 mbedtls on Core 0 with 128 KB buffers avoids
    // http:C's 268 MHz Core 1 contention with fs:USER/AM (which causes 5s TCP zero-window stalls).
    // On Old 3DS/2DS (268 MHz), http:C + ssl:C hardware TLS is ~2-3x faster than software mbedtls!
    bool isNew3ds = false;
    APT_CheckNew3DS(&isNew3ds);
    if (isNew3ds) {
        failDiagOut = "N3DS";
        return false;
    }

    Result initRc = httpcInit(0);
    if (R_FAILED(initRc)) {
        recordFail("init", initRc);
        return false;
    }

    std::string curUrl = url;
    httpcContext ctx{};
    bool ctxOpen = false;
    u32 statusCode = 0;

    auto closeCtx = [&](bool cancelFirst) {
        if (!ctxOpen) return;
        if (cancelFirst) httpcCancelConnection(&ctx);
        httpcCloseContext(&ctx);
        ctxOpen = false;
    };

    const std::string initialOrigin = extractOriginNormalized(url);

    for (int redir = 0; redir < 6; ++redir) {
        Result openRc = httpcOpenContext(&ctx, HTTPC_METHOD_GET, curUrl.c_str(), 1);
        if (R_FAILED(openRc)) {
            recordFail("open", openRc);
            httpcExit();
            return false;
        }
        ctxOpen = true;

        if (allowInsecureTls) {
            httpcSetSSLOpt(&ctx, SSLCOPT_DisableVerify);
        }
        httpcSetKeepAlive(&ctx, HTTPC_KEEPALIVE_ENABLED);
        httpcAddRequestHeaderField(&ctx, "User-Agent", "RomMulus-3DS/" ROMM3DS_APP_VERSION);
        // Never leak RomM Bearer tokens or session cookies across cross-origin redirects (e.g. S3/R2/CDN)!
        const bool sameOrigin = (!initialOrigin.empty() && extractOriginNormalized(curUrl) == initialOrigin);
        if (sameOrigin && !bearerToken.empty()) {
            std::string auth = "Bearer " + bearerToken;
            httpcAddRequestHeaderField(&ctx, "Authorization", auth.c_str());
        }
        if (sameOrigin && !sessionCookie.empty()) {
            httpcAddRequestHeaderField(&ctx, "Cookie", sessionCookie.c_str());
        }
        if (rangeStart >= 0) {
            std::string rng = "bytes=" + std::to_string(rangeStart) + "-";
            if (rangeEnd >= rangeStart) rng += std::to_string(rangeEnd);
            httpcAddRequestHeaderField(&ctx, "Range", rng.c_str());
        }

        Result begRc = httpcBeginRequest(&ctx);
        if (R_FAILED(begRc)) {
            recordFail("beg", begRc);
            closeCtx(true);
            httpcExit();
            return false;
        }
        Result stRc = httpcGetResponseStatusCodeTimeout(&ctx, &statusCode, 15000000000ULL);
        if (R_FAILED(stRc)) {
            recordFail("st", stRc);
            closeCtx(true);
            httpcExit();
            return false;
        }

        if (statusCode == 301 || statusCode == 302 || statusCode == 303 || statusCode == 307 || statusCode == 308) {
            char loc[1024] = {0};
            if (R_FAILED(httpcGetResponseHeader(&ctx, "Location", loc, sizeof(loc) - 1)) || loc[0] == '\0') {
                recordFail("loc", -1);
                closeCtx(true);
                httpcExit();
                return false;
            }
            std::string locStr(loc);
            if (locStr.rfind("//", 0) == 0) {
                size_t schemeEnd = curUrl.find("://");
                if (schemeEnd == std::string::npos) {
                    recordFail("loc", -2);
                    closeCtx(true);
                    httpcExit();
                    return false;
                }
                curUrl = curUrl.substr(0, schemeEnd + 1) + locStr;
            } else if (locStr[0] == '/') {
                size_t schemeEnd = curUrl.find("://");
                size_t hostEnd = (schemeEnd != std::string::npos) ? curUrl.find_first_of("/?#", schemeEnd + 3) : std::string::npos;
                std::string origin = (hostEnd != std::string::npos) ? curUrl.substr(0, hostEnd) : curUrl;
                curUrl = origin + locStr;
            } else if (isHttpOrHttpsUrl(locStr)) {
                curUrl = locStr;
            } else {
                // Path/query-relative or non-HTTP(S) redirect -> fall back cleanly to libcurl
                recordFail("loc", -3);
                closeCtx(true);
                httpcExit();
                return false;
            }
            if (!isHttpOrHttpsUrl(curUrl)) {
                recordFail("loc", -4);
                closeCtx(true);
                httpcExit();
                return false;
            }
            closeCtx(true);
            continue;
        }
        break;
    }

    respOut.statusCode = static_cast<int>(statusCode);
    if (statusCode < 200 || statusCode >= 300) {
        respOut.errorMessage = "HTTP " + std::to_string(statusCode);
        closeCtx(true);
        httpcExit();
        return true;
    }

    u32 dlInit = 0, contentSize32 = 0;
    httpcGetDownloadSizeState(&ctx, &dlInit, &contentSize32);
    int64_t expectedTotal = static_cast<int64_t>(contentSize32);
    if (expectedTotal <= 0) {
        char clBuf[64] = {0};
        if (R_SUCCEEDED(httpcGetResponseHeader(&ctx, "Content-Length", clBuf, sizeof(clBuf) - 1))) {
            expectedTotal = std::strtoll(clBuf, nullptr, 10);
        }
    }

    // 64 KB receive chunk drains http:C frequently and pipelines smoothly on Old 3DS/2DS
    std::vector<uint8_t> buf(64 * 1024);
    int64_t totalRead = 0;
    auto lastTick = std::chrono::steady_clock::now();
    bool hasTick = false;

    const Result kPending = static_cast<Result>(HTTPC_RESULTCODE_DOWNLOADPENDING);
    Result r = kPending;
    while (r == kPending) {
        u32 before = 0, after = 0, curTotal = 0;
        httpcGetDownloadSizeState(&ctx, &before, &curTotal);
        r = httpcReceiveDataTimeout(&ctx, buf.data(), static_cast<u32>(buf.size()), 30000000000ULL);
        httpcGetDownloadSizeState(&ctx, &after, &curTotal);

        u32 got = (after >= before) ? (after - before) : 0;
        if (got > buf.size()) got = static_cast<u32>(buf.size());

        if (got > 0) {
            if (!onChunk(buf.data(), got)) {
                respOut.cancelled = true;
                respOut.statusCode = 0;
                respOut.errorMessage = "Transfer cancelled";
                closeCtx(true);
                httpcExit();
                return true;
            }
            totalRead += got;
        }

        if (progress) {
            auto now = std::chrono::steady_clock::now();
            if (!hasTick || r != kPending ||
                std::chrono::duration_cast<std::chrono::milliseconds>(now - lastTick).count() >= 150) {
                lastTick = now;
                hasTick = true;
                int64_t denom = (expectedTotal > 0) ? expectedTotal : static_cast<int64_t>(curTotal);
                if (!progress(totalRead, denom)) {
                    respOut.cancelled = true;
                    respOut.statusCode = 0;
                    respOut.errorMessage = "Transfer cancelled";
                    closeCtx(true);
                    httpcExit();
                    return true;
                }
            }
        }

        if (r != kPending && R_FAILED(r)) {
            if (totalRead == 0) {
                // Failed before delivering any bytes -> allow seamless libcurl fallback!
                recordFail("rx", r);
                closeCtx(true);
                httpcExit();
                return false;
            }
            respOut.statusCode = 0;
            respOut.errorMessage = "http:C download interrupted";
            closeCtx(true);
            httpcExit();
            return true;
        }
    }

    closeCtx(false);
    httpcExit();
    return true;
}
#endif

} // namespace

CurlHttpClient::CurlHttpClient() {
#ifdef __3DS__
    caBundlePath_ = "romfs:/cacert.pem";
#endif
}

CurlHttpClient::~CurlHttpClient() {
    closePersistentHandle();
}

void CurlHttpClient::closePersistentHandle() {
    std::lock_guard<std::mutex> lk(handleMutex_);
    if (easyHandle_) {
        curl_easy_cleanup(static_cast<CURL*>(easyHandle_));
        easyHandle_ = nullptr;
    }
}

void CurlHttpClient::tryClosePersistentHandle() {
    std::unique_lock<std::mutex> lk(handleMutex_, std::try_to_lock);
    if (lk.owns_lock() && easyHandle_) {
        curl_easy_cleanup(static_cast<CURL*>(easyHandle_));
        easyHandle_ = nullptr;
    }
}

void CurlHttpClient::requestAbort() {
    abortRequested_.store(true, std::memory_order_relaxed);
}

void CurlHttpClient::clearAbort() {
    abortRequested_.store(false, std::memory_order_relaxed);
}

void CurlHttpClient::setBearerToken(const std::string& token) {
    std::lock_guard<std::mutex> lk(authMutex_);
    bearerToken_ = token;
}
void CurlHttpClient::setSessionCookie(const std::string& cookie) {
    std::lock_guard<std::mutex> lk(authMutex_);
    sessionCookie_ = cookie;
}
void CurlHttpClient::setAllowInsecureTls(bool allow) {
    std::lock_guard<std::mutex> lk(authMutex_);
    allowInsecureTls_ = allow;
}
void CurlHttpClient::setCaBundlePath(const std::string& path) {
    std::lock_guard<std::mutex> lk(authMutex_);
    caBundlePath_ = path;
}
std::string CurlHttpClient::sessionCookie() const {
    std::lock_guard<std::mutex> lk(authMutex_);
    return sessionCookie_;
}
std::string CurlHttpClient::lastTransferTag() const {
    std::lock_guard<std::mutex> lk(tagMutex_);
    return lastTransferTag_;
}

HttpResponse CurlHttpClient::execute(const HttpRequest& request) {
    HttpResponse resp;
    if (abortRequested_.load(std::memory_order_relaxed)) {
        resp.cancelled = true;
        resp.errorMessage = "Aborted";
        return resp;
    }
    std::lock_guard<std::mutex> lk(handleMutex_);

    auto isStaleKeepAliveErr = [](CURLcode c) {
        return c == CURLE_SEND_ERROR || c == CURLE_RECV_ERROR || c == CURLE_GOT_NOTHING ||
               c == CURLE_COULDNT_CONNECT || c == CURLE_SSL_CONNECT_ERROR;
    };

    const std::string initialOrigin = extractOriginNormalized(request.url);
    std::string curUrl = request.url;
    std::string curMethod = request.method;
    std::string curBody = request.body;

    for (int hop = 0; hop <= 5; ++hop) {
        const bool sameOrigin = (!initialOrigin.empty() && extractOriginNormalized(curUrl) == initialOrigin);
        const bool stripAuth = request.omitAuth || !sameOrigin;

        for (int attempt = 0; attempt < 2; ++attempt) {
            if (abortRequested_.load(std::memory_order_relaxed)) {
                resp.cancelled = true;
                resp.errorMessage = "Aborted";
                return resp;
            }
            bool reusedHandle = (easyHandle_ != nullptr);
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

            std::string snapBearer, snapCookie, snapCa;
            bool snapInsecure = false;
            {
                std::lock_guard<std::mutex> alk(authMutex_);
                snapBearer = bearerToken_;
                snapCookie = sessionCookie_;
                snapCa = caBundlePath_;
                snapInsecure = allowInsecureTls_;
            }

            resp = HttpResponse{};
            // Follow redirects manually below so Authorization/Cookie/X-CSRFToken never leak cross-origin.
            applyCommonCurlOpts(curl, snapCa, snapInsecure, request.timeoutSeconds, false);
            curl_easy_setopt(curl, CURLOPT_URL, curUrl.c_str());
            // Request gzip/deflate on JSON API responses (4x smaller wire payloads & 4x less TLS decryption on 268 MHz Old 2DS!)
            if (request.responseFilePath.empty() && request.rangeStart < 0) {
                curl_easy_setopt(curl, CURLOPT_ACCEPT_ENCODING, "");
            }

            if (curMethod == "POST") {
                curl_easy_setopt(curl, CURLOPT_POST, 1L);
                curl_easy_setopt(curl, CURLOPT_POSTFIELDS, curBody.data());
                curl_easy_setopt(curl, CURLOPT_POSTFIELDSIZE, static_cast<long>(curBody.size()));
            } else if (curMethod == "PUT" || curMethod == "DELETE" || curMethod == "PATCH") {
                curl_easy_setopt(curl, CURLOPT_CUSTOMREQUEST, curMethod.c_str());
                if (!curBody.empty()) {
                    curl_easy_setopt(curl, CURLOPT_POSTFIELDS, curBody.data());
                    curl_easy_setopt(curl, CURLOPT_POSTFIELDSIZE, static_cast<long>(curBody.size()));
                }
            } else if (curMethod == "HEAD") {
                curl_easy_setopt(curl, CURLOPT_NOBODY, 1L);
            }

            if (request.rangeStart >= 0) {
                std::string range = std::to_string(request.rangeStart) + "-";
                if (request.rangeEnd >= request.rangeStart) {
                    range += std::to_string(request.rangeEnd);
                }
                curl_easy_setopt(curl, CURLOPT_RANGE, range.c_str());
            }

            static const std::string kEmptyAuth;
            struct curl_slist* hdrs = buildAuthHeaders(
                request.headers,
                stripAuth ? kEmptyAuth : snapBearer,
                stripAuth ? kEmptyAuth : snapCookie,
                stripAuth
            );
            if (hdrs) curl_easy_setopt(curl, CURLOPT_HTTPHEADER, hdrs);

            std::string capturedCookie;
            HeaderCollector hc{&resp.headers, stripAuth ? nullptr : &capturedCookie};
            FILE* outFile = nullptr;
            std::vector<char> outFileBuf;
            if (!request.responseFilePath.empty()) {
                outFile = std::fopen(request.responseFilePath.c_str(), "wb");
                if (!outFile) {
                    if (hdrs) curl_slist_free_all(hdrs);
                    resp.errorMessage = "Cannot open response file: " + request.responseFilePath;
                    return resp;
                }
                outFileBuf.resize(64 * 1024);
                std::setvbuf(outFile, outFileBuf.data(), _IOFBF, outFileBuf.size());
            }
            ExecBodyState execState{&resp.body, outFile, &abortRequested_, request.maxResponseBytes, 0, false, false, false};
            curl_easy_setopt(curl, CURLOPT_HEADERFUNCTION, headerCb);
            curl_easy_setopt(curl, CURLOPT_HEADERDATA, &hc);
            curl_easy_setopt(curl, CURLOPT_WRITEFUNCTION, writeToExecBodyCb);
            curl_easy_setopt(curl, CURLOPT_WRITEDATA, &execState);
            curl_easy_setopt(curl, CURLOPT_NOPROGRESS, 0L);
            curl_easy_setopt(curl, CURLOPT_XFERINFOFUNCTION, execXferInfoCb);
            curl_easy_setopt(curl, CURLOPT_XFERINFODATA, &execState);
            if (request.maxResponseBytes > 0) {
                curl_easy_setopt(curl, CURLOPT_MAXFILESIZE_LARGE, static_cast<curl_off_t>(request.maxResponseBytes));
            }
            if (!request.responseFilePath.empty()) {
                // Abort truly stalled cover transfers after 12s below 2 KB/s (Old 2DS 2.4 GHz Wi-Fi friendly!)
                curl_easy_setopt(curl, CURLOPT_LOW_SPEED_LIMIT, 2048L);
                curl_easy_setopt(curl, CURLOPT_LOW_SPEED_TIME, 12L);
            }

            CURLcode res = curl_easy_perform(curl);
            if (hdrs) curl_slist_free_all(hdrs);
            bool fileCloseErr = false;
            if (outFile) {
                if (std::fflush(outFile) != 0) fileCloseErr = true;
                if (std::fclose(outFile) != 0) fileCloseErr = true;
                outFile = nullptr;
            }

            if (res == CURLE_OK && !fileCloseErr) {
                long code = 0;
                curl_easy_getinfo(curl, CURLINFO_RESPONSE_CODE, &code);
                resp.statusCode = static_cast<int>(code);
                if (!stripAuth && !capturedCookie.empty()) {
                    resp.setCookieHeader = capturedCookie;
                    std::lock_guard<std::mutex> alk(authMutex_);
                    mergeCookieString(sessionCookie_, capturedCookie);
                }
                if (request.followRedirects && isRedirectStatus(resp.statusCode) && hop < 5) {
                    char* redirUrl = nullptr;
                    curl_easy_getinfo(curl, CURLINFO_REDIRECT_URL, &redirUrl);
                    if (redirUrl && redirUrl[0] != '\0') {
                        std::string nextUrl(redirUrl);
                        if (!isHttpOrHttpsUrl(nextUrl)) {
                            if (!request.responseFilePath.empty()) {
                                std::remove(request.responseFilePath.c_str());
                            }
                            resp.statusCode = 0;
                            resp.errorMessage = "Blocked redirect to non-HTTP(S) URL";
                            return resp;
                        }
                        if (!request.responseFilePath.empty()) {
                            std::remove(request.responseFilePath.c_str());
                        }
                        curUrl = std::move(nextUrl);
                        if ((resp.statusCode == 301 || resp.statusCode == 302 || resp.statusCode == 303) &&
                            curMethod != "GET" && curMethod != "HEAD") {
                            curMethod = "GET";
                            curBody.clear();
                        }
                        break; // follow next redirect hop
                    }
                }
                if (!resp.ok() && !request.responseFilePath.empty()) {
                    std::remove(request.responseFilePath.c_str());
                }
                return resp;
            }
            if (fileCloseErr) {
                if (!request.responseFilePath.empty()) std::remove(request.responseFilePath.c_str());
                resp.statusCode = 0;
                resp.errorMessage = "Disk write error (SD card full?)";
                return resp;
            }

            if (!request.responseFilePath.empty()) {
                std::remove(request.responseFilePath.c_str());
            }

            // Destroy broken/stale handle before returning or retrying once on a fresh socket
            curl_easy_cleanup(curl);
            easyHandle_ = nullptr;

            if (execState.aborted || abortRequested_.load(std::memory_order_relaxed)) {
                resp.cancelled = true;
                resp.errorMessage = "Aborted";
                return resp;
            }
            if (execState.exceededMax || res == CURLE_FILESIZE_EXCEEDED) {
                resp.statusCode = 413; // Payload Too Large -> permanentFailure in TextureCache3DS for instant coverUrl fallback!
                resp.body.clear();
                resp.errorMessage = "Response exceeded max size limit";
                return resp;
            }
            if (execState.writeError) {
                resp.errorMessage = "Disk write error";
                return resp;
            }

            if (attempt == 0 && reusedHandle && isStaleKeepAliveErr(res)) {
                continue;
            }

            resp.errorMessage = curl_easy_strerror(res);
            resp.tlsError = isTlsCurlCode(res);
            return resp;
        }
    }
    return resp;
}

HttpResponse CurlHttpClient::uploadMultipart(
    const std::string& url,
    const std::map<std::string, std::string>& headers,
    const std::vector<MultipartPart>& parts,
    int timeoutSeconds
) {
    HttpResponse resp;
    CURL* curl = curl_easy_init();
    if (!curl) {
        resp.errorMessage = "curl_easy_init failed";
        return resp;
    }

    std::string snapBearer, snapCookie, snapCa;
    bool snapInsecure = false;
    {
        std::lock_guard<std::mutex> alk(authMutex_);
        snapBearer = bearerToken_;
        snapCookie = sessionCookie_;
        snapCa = caBundlePath_;
        snapInsecure = allowInsecureTls_;
    }

    const std::string initialOrigin = extractOriginNormalized(url);
    std::string curUrl = url;
    for (int hop = 0; hop <= 5; ++hop) {
        if (hop > 0) curl_easy_reset(curl);
        const bool sameOrigin = (!initialOrigin.empty() && extractOriginNormalized(curUrl) == initialOrigin);
        resp = HttpResponse{};
        applyCommonCurlOpts(curl, snapCa, snapInsecure, timeoutSeconds, false);
        curl_easy_setopt(curl, CURLOPT_URL, curUrl.c_str());

        static const std::string kEmptyAuth;
        struct curl_slist* hdrs = buildAuthHeaders(
            headers,
            sameOrigin ? snapBearer : kEmptyAuth,
            sameOrigin ? snapCookie : kEmptyAuth,
            !sameOrigin
        );
        if (hdrs) curl_easy_setopt(curl, CURLOPT_HTTPHEADER, hdrs);

        curl_mime* mime = curl_mime_init(curl);
        for (const auto& p : parts) {
            curl_mimepart* mp = curl_mime_addpart(mime);
            curl_mime_name(mp, p.fieldName.c_str());
            if (!p.fileName.empty()) curl_mime_filename(mp, p.fileName.c_str());
            if (!p.contentType.empty()) curl_mime_type(mp, p.contentType.c_str());
            curl_mime_data(mp, reinterpret_cast<const char*>(p.data.data()), p.data.size());
        }
        curl_easy_setopt(curl, CURLOPT_MIMEPOST, mime);

        std::string capturedCookie;
        HeaderCollector hc{&resp.headers, sameOrigin ? &capturedCookie : nullptr};
        StreamState upSt;
        upSt.abortFlag = &abortRequested_;
        curl_easy_setopt(curl, CURLOPT_HEADERFUNCTION, headerCb);
        curl_easy_setopt(curl, CURLOPT_HEADERDATA, &hc);
        curl_easy_setopt(curl, CURLOPT_WRITEFUNCTION, writeToStringCb);
        curl_easy_setopt(curl, CURLOPT_WRITEDATA, &resp.body);
        curl_easy_setopt(curl, CURLOPT_NOPROGRESS, 0L);
        curl_easy_setopt(curl, CURLOPT_XFERINFOFUNCTION, xferInfoCb);
        curl_easy_setopt(curl, CURLOPT_XFERINFODATA, &upSt);

        CURLcode res = curl_easy_perform(curl);
        if (res == CURLE_OK) {
            long code = 0;
            curl_easy_getinfo(curl, CURLINFO_RESPONSE_CODE, &code);
            resp.statusCode = static_cast<int>(code);
            if (sameOrigin && !capturedCookie.empty()) {
                resp.setCookieHeader = capturedCookie;
                std::lock_guard<std::mutex> alk(authMutex_);
                mergeCookieString(sessionCookie_, capturedCookie);
            }
            if ((resp.statusCode == 307 || resp.statusCode == 308) && hop < 5) {
                char* redirUrl = nullptr;
                curl_easy_getinfo(curl, CURLINFO_REDIRECT_URL, &redirUrl);
                if (redirUrl && redirUrl[0] != '\0' && isHttpOrHttpsUrl(redirUrl)) {
                    curUrl = redirUrl;
                    curl_mime_free(mime);
                    if (hdrs) curl_slist_free_all(hdrs);
                    continue;
                }
            }
        } else {
            resp.cancelled = upSt.cancelled || abortRequested_.load(std::memory_order_relaxed);
            resp.errorMessage = resp.cancelled ? "Aborted" : curl_easy_strerror(res);
            resp.tlsError = isTlsCurlCode(res);
        }

        curl_mime_free(mime);
        if (hdrs) curl_slist_free_all(hdrs);
        break;
    }

    curl_easy_cleanup(curl);
    return resp;
}

HttpResponse CurlHttpClient::downloadToFile(
    const std::string& url,
    const std::string& destinationPath,
    const TransferProgressFn& progress,
    int64_t rangeStart,
    int64_t rangeEnd
) {
    HttpResponse resp;
    std::string tmpPath = destinationPath + ".part";
    FILE* f = std::fopen(tmpPath.c_str(), "wb");
    if (!f) {
        resp.errorMessage = "Cannot open file for writing: " + tmpPath;
        return resp;
    }
    // 256 KB stdio buffer minimizes SD card write syscalls on 3DS
    std::vector<char> stdioBuf(256 * 1024);
    std::setvbuf(f, stdioBuf.data(), _IOFBF, stdioBuf.size());

    std::string snapBearer, snapCookie, snapCa;
    bool snapInsecure = false;
    {
        std::lock_guard<std::mutex> alk(authMutex_);
        snapBearer = bearerToken_;
        snapCookie = sessionCookie_;
        snapCa = caBundlePath_;
        snapInsecure = allowInsecureTls_;
    }

#ifdef __3DS__
    bool httpcWriteErr = false;
    HttpResponse httpcResp;
    std::string httpcFailDiag;
    {
        std::lock_guard<std::mutex> lk(tagMutex_);
        lastTransferTag_ = "HW";
    }
    if (tryHttpcStreamDownload(
            url, snapBearer, snapCookie, snapInsecure,
            [&](const uint8_t* data, size_t len) -> bool {
                if (std::fwrite(data, 1, len, f) != len) {
                    httpcWriteErr = true;
                    return false;
                }
                return true;
            },
            progress, rangeStart, rangeEnd, httpcResp, httpcFailDiag)) {
        if (std::fflush(f) != 0) httpcWriteErr = true;
        if (std::fclose(f) != 0) httpcWriteErr = true;
        if (httpcResp.ok() && !httpcWriteErr) {
            std::remove(destinationPath.c_str());
            if (std::rename(tmpPath.c_str(), destinationPath.c_str()) != 0) {
                httpcResp.statusCode = 0;
                httpcResp.errorMessage = "Failed to finalize downloaded file";
                std::remove(tmpPath.c_str());
            }
        } else {
            std::remove(tmpPath.c_str());
            if (httpcWriteErr) {
                httpcResp.statusCode = 0;
                httpcResp.cancelled = false;
                httpcResp.errorMessage = "SD card write error (out of space?)";
            }
        }
        return httpcResp;
    }
    {
        std::lock_guard<std::mutex> lk(tagMutex_);
        lastTransferTag_ = httpcFailDiag.empty() ? "SW" : httpcFailDiag;
    }
#endif

    CURL* curl = curl_easy_init();
    if (!curl) {
        std::fclose(f);
        std::remove(tmpPath.c_str());
        resp.errorMessage = "curl_easy_init failed";
        return resp;
    }

    const std::string initialOrigin = extractOriginNormalized(url);
    std::string curUrl = url;
    StreamState st;
    st.file = f;
    st.onProgress = progress ? &progress : nullptr;
    st.abortFlag = &abortRequested_;

    CURLcode res = CURLE_OK;
    for (int hop = 0; hop <= 5; ++hop) {
        if (hop > 0) curl_easy_reset(curl);
        st.suppressBody = false;
        const bool sameOrigin = (!initialOrigin.empty() && extractOriginNormalized(curUrl) == initialOrigin);

        // Large downloads (3DS games up to 2GB!) need no total-transfer timeout, only low-speed stall timeout
        applyCommonCurlOpts(curl, snapCa, snapInsecure, 0, false);
        curl_easy_setopt(curl, CURLOPT_BUFFERSIZE, 128L * 1024L);
        curl_easy_setopt(curl, CURLOPT_LOW_SPEED_LIMIT, 1024L);
        curl_easy_setopt(curl, CURLOPT_LOW_SPEED_TIME, 30L);
        curl_easy_setopt(curl, CURLOPT_URL, curUrl.c_str());

        if (rangeStart >= 0) {
            std::string range = std::to_string(rangeStart) + "-";
            if (rangeEnd >= rangeStart) range += std::to_string(rangeEnd);
            curl_easy_setopt(curl, CURLOPT_RANGE, range.c_str());
        }

        static const std::string kEmptyAuth;
        struct curl_slist* hdrs = buildAuthHeaders(
            {},
            sameOrigin ? snapBearer : kEmptyAuth,
            sameOrigin ? snapCookie : kEmptyAuth,
            !sameOrigin
        );
        if (hdrs) curl_easy_setopt(curl, CURLOPT_HTTPHEADER, hdrs);

        curl_easy_setopt(curl, CURLOPT_HEADERFUNCTION, streamHeaderCb);
        curl_easy_setopt(curl, CURLOPT_HEADERDATA, &st);
        curl_easy_setopt(curl, CURLOPT_WRITEFUNCTION, streamWriteCb);
        curl_easy_setopt(curl, CURLOPT_WRITEDATA, &st);
        curl_easy_setopt(curl, CURLOPT_NOPROGRESS, 0L);
        curl_easy_setopt(curl, CURLOPT_XFERINFOFUNCTION, xferInfoCb);
        curl_easy_setopt(curl, CURLOPT_XFERINFODATA, &st);

        res = curl_easy_perform(curl);
        if (hdrs) curl_slist_free_all(hdrs);
        if (res == CURLE_OK && !st.writeError) {
            long code = 0;
            curl_easy_getinfo(curl, CURLINFO_RESPONSE_CODE, &code);
            resp.statusCode = static_cast<int>(code);
            if (isRedirectStatus(resp.statusCode) && hop < 5) {
                char* redirUrl = nullptr;
                curl_easy_getinfo(curl, CURLINFO_REDIRECT_URL, &redirUrl);
                if (redirUrl && redirUrl[0] != '\0' && isHttpOrHttpsUrl(redirUrl)) {
                    curUrl = redirUrl;
                    continue;
                }
            }
        }
        break;
    }

    if (std::fflush(f) != 0) st.writeError = true;
    if (std::fclose(f) != 0) st.writeError = true;

    if (res == CURLE_OK && !st.writeError) {
        if (resp.ok()) {
            std::remove(destinationPath.c_str());
            if (std::rename(tmpPath.c_str(), destinationPath.c_str()) != 0) {
                resp.statusCode = 0;
                resp.errorMessage = "Failed to finalize downloaded file";
                std::remove(tmpPath.c_str());
            }
        } else {
            std::remove(tmpPath.c_str());
            resp.errorMessage = "HTTP " + std::to_string(resp.statusCode);
        }
    } else {
        std::remove(tmpPath.c_str());
        resp.cancelled = st.cancelled;
        resp.tlsError = isTlsCurlCode(res);
        resp.errorMessage = st.cancelled ? "Download cancelled"
                          : (st.writeError ? "SD card write error (out of space?)" : curl_easy_strerror(res));
    }

    curl_easy_cleanup(curl);
    return resp;
}

HttpResponse CurlHttpClient::downloadStream(
    const std::string& url,
    const StreamChunkFn& onChunk,
    const TransferProgressFn& progress,
    int64_t rangeStart,
    int64_t rangeEnd
) {
    HttpResponse resp;
    std::string snapBearer, snapCookie, snapCa;
    bool snapInsecure = false;
    {
        std::lock_guard<std::mutex> alk(authMutex_);
        snapBearer = bearerToken_;
        snapCookie = sessionCookie_;
        snapCa = caBundlePath_;
        snapInsecure = allowInsecureTls_;
    }
#ifdef __3DS__
    std::string httpcFailDiag;
    {
        std::lock_guard<std::mutex> lk(tagMutex_);
        lastTransferTag_ = "HW";
    }
    if (tryHttpcStreamDownload(url, snapBearer, snapCookie, snapInsecure, onChunk, progress, rangeStart, rangeEnd, resp, httpcFailDiag)) {
        return resp;
    }
    {
        std::lock_guard<std::mutex> lk(tagMutex_);
        lastTransferTag_ = httpcFailDiag.empty() ? "SW" : httpcFailDiag;
    }
#endif
    CURL* curl = curl_easy_init();
    if (!curl) {
        resp.errorMessage = "curl_easy_init failed";
        return resp;
    }

    const std::string initialOrigin = extractOriginNormalized(url);
    std::string curUrl = url;
    StreamState st;
    st.onChunk = &onChunk;
    st.onProgress = progress ? &progress : nullptr;
    st.abortFlag = &abortRequested_;

    bool blockedNonHttpRedirect = false;
    CURLcode res = CURLE_OK;
    for (int hop = 0; hop <= 5; ++hop) {
        if (hop > 0) curl_easy_reset(curl);
        st.suppressBody = false;
        const bool sameOrigin = (!initialOrigin.empty() && extractOriginNormalized(curUrl) == initialOrigin);

        applyCommonCurlOpts(curl, snapCa, snapInsecure, 0, false);
        curl_easy_setopt(curl, CURLOPT_BUFFERSIZE, 128L * 1024L);
        curl_easy_setopt(curl, CURLOPT_LOW_SPEED_LIMIT, 1024L);
        curl_easy_setopt(curl, CURLOPT_LOW_SPEED_TIME, 30L);
        curl_easy_setopt(curl, CURLOPT_URL, curUrl.c_str());

        if (rangeStart >= 0) {
            std::string range = std::to_string(rangeStart) + "-";
            if (rangeEnd >= rangeStart) range += std::to_string(rangeEnd);
            curl_easy_setopt(curl, CURLOPT_RANGE, range.c_str());
        }

        static const std::string kEmptyAuth;
        struct curl_slist* hdrs = buildAuthHeaders(
            {},
            sameOrigin ? snapBearer : kEmptyAuth,
            sameOrigin ? snapCookie : kEmptyAuth,
            !sameOrigin
        );
        if (hdrs) curl_easy_setopt(curl, CURLOPT_HTTPHEADER, hdrs);

        curl_easy_setopt(curl, CURLOPT_HEADERFUNCTION, streamHeaderCb);
        curl_easy_setopt(curl, CURLOPT_HEADERDATA, &st);
        curl_easy_setopt(curl, CURLOPT_WRITEFUNCTION, streamWriteCb);
        curl_easy_setopt(curl, CURLOPT_WRITEDATA, &st);
        curl_easy_setopt(curl, CURLOPT_NOPROGRESS, 0L);
        curl_easy_setopt(curl, CURLOPT_XFERINFOFUNCTION, xferInfoCb);
        curl_easy_setopt(curl, CURLOPT_XFERINFODATA, &st);

        res = curl_easy_perform(curl);
        if (hdrs) curl_slist_free_all(hdrs);
        if (res == CURLE_OK) {
            long code = 0;
            curl_easy_getinfo(curl, CURLINFO_RESPONSE_CODE, &code);
            resp.statusCode = static_cast<int>(code);
            if (isRedirectStatus(resp.statusCode) && hop < 5) {
                char* redirUrl = nullptr;
                curl_easy_getinfo(curl, CURLINFO_REDIRECT_URL, &redirUrl);
                if (redirUrl && redirUrl[0] != '\0') {
                    if (isHttpOrHttpsUrl(redirUrl)) {
                        curUrl = redirUrl;
                        continue;
                    }
                    blockedNonHttpRedirect = true;
                }
            }
        }
        break;
    }

    if (res != CURLE_OK) {
        resp.cancelled = st.cancelled;
        resp.tlsError = isTlsCurlCode(res);
        resp.errorMessage = st.cancelled ? "Transfer cancelled" : curl_easy_strerror(res);
    } else if (blockedNonHttpRedirect) {
        resp.statusCode = 0;
        resp.errorMessage = "Blocked redirect to non-HTTP(S) URL";
    } else if (!resp.ok()) {
        resp.errorMessage = "HTTP " + std::to_string(resp.statusCode);
    }

    curl_easy_cleanup(curl);
    return resp;
}

} // namespace romm3ds

#endif // ROMM3DS_HAS_LIBCURL

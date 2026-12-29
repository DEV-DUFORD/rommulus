#ifdef ROMMDSI_HAS_LIBCURL

#include "rommdsi/http_client.hpp"
#include "rommdsi/romm_url.hpp"
#include "rommdsi/storage.hpp"

#include <chrono>
#include <cstdio>
#include <cstring>
#include <curl/curl.h>

namespace rommdsi {

namespace {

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
    if (st->abortFlag && st->abortFlag->load(std::memory_order_relaxed)) {
        st->cancelled = true;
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
}

void CurlHttpClient::requestAbort() { abortRequested_.store(true, std::memory_order_relaxed); }
void CurlHttpClient::clearAbort() { abortRequested_.store(false, std::memory_order_relaxed); }

#ifndef ROMMDSI_APP_VERSION
#define ROMMDSI_APP_VERSION "0.5.2"
#endif

static void applyCommonCurlOpts(
    CURL* curl,
    const std::string& caBundle,
    bool allowInsecure,
    int timeoutSec
) {
    curl_easy_setopt(curl, CURLOPT_USERAGENT, "RomMulus-DSi/" ROMMDSI_APP_VERSION);
    curl_easy_setopt(curl, CURLOPT_NOSIGNAL, 1L);
    curl_easy_setopt(curl, CURLOPT_HTTP_VERSION, CURL_HTTP_VERSION_1_1);
    curl_easy_setopt(curl, CURLOPT_MAXREDIRS, 5L);
    curl_easy_setopt(curl, CURLOPT_CONNECTTIMEOUT, 15L);
    curl_easy_setopt(curl, CURLOPT_TIMEOUT, static_cast<long>(timeoutSec));
    curl_easy_setopt(curl, CURLOPT_BUFFERSIZE, 16384L);
    curl_easy_setopt(curl, CURLOPT_ACCEPT_ENCODING, ""); // Allow gzip JSON compression on DSi Wi-Fi!
    if (allowInsecure) {
        curl_easy_setopt(curl, CURLOPT_SSL_VERIFYPEER, 0L);
        curl_easy_setopt(curl, CURLOPT_SSL_VERIFYHOST, 0L);
    } else {
        curl_easy_setopt(curl, CURLOPT_SSL_VERIFYPEER, 1L);
        curl_easy_setopt(curl, CURLOPT_SSL_VERIFYHOST, 2L);
        if (!caBundle.empty()) {
            curl_easy_setopt(curl, CURLOPT_CAINFO, caBundle.c_str());
        }
    }
}

HttpResponse CurlHttpClient::execute(const HttpRequest& request) {
    HttpResponse resp;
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

    applyCommonCurlOpts(curl, caBundlePath_, effInsecureTls, request.timeoutSeconds);
    curl_easy_setopt(curl, CURLOPT_URL, request.url.c_str());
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

    CURLcode code = curl_easy_perform(curl);
    if (outFile) {
        if (std::fflush(outFile) != 0) bodySt.writeError = true;
        if (std::fclose(outFile) != 0) bodySt.writeError = true;
    }
    if (hdrs) curl_slist_free_all(hdrs);

    if (attachAuth && !capturedCookies.empty()) {
        sessionCookie_ = capturedCookies;
        resp.setCookieHeader = capturedCookies;
    }

    long httpCode = 0;
    curl_easy_getinfo(curl, CURLINFO_RESPONSE_CODE, &httpCode);
    resp.statusCode = static_cast<int>(httpCode);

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
        applyCommonCurlOpts(curl, caBundlePath_, allowInsecureTls_ && sameOrigin, effTimeout);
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

        CURLcode code = curl_easy_perform(curl);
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
        // Only retry once on transport/connection reset errors (not 4xx client errors)
        if (code == CURLE_OK && resp.statusCode >= 400 && resp.statusCode < 500) {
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
    size_t slash = destinationPath.rfind('/');
    if (slash != std::string::npos) {
        StorageManager::mkdirRecursive(destinationPath.substr(0, slash));
    }

    std::string curUrl = url;
    bool curOmitAuth = omitAuth;
    std::string tmpPath = destinationPath + ".part";

    // Bounded iterative redirect loop (max 5 hops) prevents ARM9 stack overflow on redirect loops
    for (int hop = 0; hop <= 5; ++hop) {
        resp = HttpResponse{};
        FILE* f = std::fopen(tmpPath.c_str(), "wb");
        if (!f) {
            resp.errorMessage = "Cannot create file: " + destinationPath;
            return resp;
        }

        CURL* curl = curl_easy_init();
        if (!curl) {
            std::fclose(f);
            StorageManager::removeFile(tmpPath);
            resp.errorMessage = "curl_easy_init failed";
            return resp;
        }

        const bool sameOrigin = isUrlSameAuthOrigin(curUrl);
        const bool attachAuth = !curOmitAuth && sameOrigin;
        // External downloads (e.g. GitHub .nds emulators) ALWAYS enforce strict TLS verification!
        const bool effInsecureTls = allowInsecureTls_ && sameOrigin;
        const bool manualRedirect = attachAuth || effInsecureTls;

        // Long timeout (20 min) for large DS ROMs over 802.11g DSi Wi-Fi
        applyCommonCurlOpts(curl, caBundlePath_, effInsecureTls, 1200);
        curl_easy_setopt(curl, CURLOPT_URL, curUrl.c_str());
        curl_easy_setopt(curl, CURLOPT_FOLLOWLOCATION, manualRedirect ? 0L : 1L);
        curl_easy_setopt(curl, CURLOPT_LOW_SPEED_LIMIT, 1024L);
        curl_easy_setopt(curl, CURLOPT_LOW_SPEED_TIME, 30L);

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

        CURLcode code = curl_easy_perform(curl);
        long httpCode = 0;
        curl_easy_getinfo(curl, CURLINFO_RESPONSE_CODE, &httpCode);
        resp.statusCode = static_cast<int>(httpCode);

        if (std::fflush(f) != 0) st.writeError = true;
        if (std::fclose(f) != 0) st.writeError = true;
        if (hdrs) curl_slist_free_all(hdrs);
        curl_easy_cleanup(curl);

        // Follow redirect safely (stripping auth/insecure TLS if cross-origin)
        if (code == CURLE_OK && !st.cancelled && !st.writeError && manualRedirect &&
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
            continue;
        }

        if (code != CURLE_OK || !resp.ok() || st.cancelled || st.writeError) {
            StorageManager::removeFile(tmpPath);
            int origStatus = resp.statusCode;
            if (code != CURLE_OK || st.cancelled || st.writeError) {
                resp.statusCode = 0;
            }
            resp.cancelled = st.cancelled;
            resp.tlsError = isTlsCurlCode(code);
            if (st.cancelled) resp.errorMessage = "Cancelled";
            else if (st.writeError) resp.errorMessage = "SD card write failed (full?)";
            else if (code != CURLE_OK) resp.errorMessage = curl_easy_strerror(code);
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
    CURL* curl = curl_easy_init();
    if (!curl) {
        resp.errorMessage = "curl_easy_init failed";
        return resp;
    }

    const bool sameOrigin = isUrlSameAuthOrigin(url);
    const bool attachAuth = !omitAuth && sameOrigin;
    const bool effInsecureTls = allowInsecureTls_ && sameOrigin;
    applyCommonCurlOpts(curl, caBundlePath_, effInsecureTls, 1200);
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

    CURLcode code = curl_easy_perform(curl);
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
    return resp;
}

} // namespace rommdsi

#endif // ROMMDSI_HAS_LIBCURL

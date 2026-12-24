#pragma once

#include <atomic>
#include <cstdint>
#include <functional>
#include <map>
#include <mutex>
#include <string>
#include <vector>

namespace romm3ds {

struct HttpRequest {
    std::string method = "GET";
    std::string url;
    std::map<std::string, std::string> headers;
    std::string body;
    bool followRedirects = true;
    int timeoutSeconds = 30;
    int64_t rangeStart = -1;
    int64_t rangeEnd = -1;
    size_t maxResponseBytes = 0; // 0 = unlimited; >0 aborts cleanly before OOM on oversized responses
    std::string responseFilePath; // If non-empty, stream response body directly to this file (zero RAM buffer!)
    bool omitAuth = false; // Set true for third-party CDN URLs so RomM tokens/cookies are never leaked
};

struct MultipartPart {
    std::string fieldName;
    std::string fileName;
    std::string contentType;
    std::vector<uint8_t> data;
};

struct HttpResponse {
    int statusCode = 0;
    std::string body;
    std::map<std::string, std::string> headers;
    std::string setCookieHeader;
    std::string errorMessage;
    bool tlsError = false;
    bool cancelled = false;

    bool ok() const { return statusCode >= 200 && statusCode < 300; }
};

// Return false from progress callback to cancel an active transfer.
using TransferProgressFn = std::function<bool(int64_t downloadedBytes, int64_t totalBytes)>;

// Return false from chunk callback to abort a streamed download.
using StreamChunkFn = std::function<bool(const uint8_t* data, size_t len)>;

class IHttpClient {
public:
    virtual ~IHttpClient() = default;

    virtual void setBearerToken(const std::string& token) = 0;
    virtual void setSessionCookie(const std::string& cookie) = 0;
    virtual void setAllowInsecureTls(bool allow) = 0;
    virtual void setCaBundlePath(const std::string& path) = 0;
    virtual std::string sessionCookie() const = 0;
    virtual std::string lastTransferTag() const { return {}; }

    virtual HttpResponse execute(const HttpRequest& request) = 0;

    virtual HttpResponse uploadMultipart(
        const std::string& url,
        const std::map<std::string, std::string>& headers,
        const std::vector<MultipartPart>& parts,
        int timeoutSeconds = 60
    ) = 0;

    virtual HttpResponse downloadToFile(
        const std::string& url,
        const std::string& destinationPath,
        const TransferProgressFn& progress = nullptr,
        int64_t rangeStart = -1,
        int64_t rangeEnd = -1
    ) = 0;

    virtual HttpResponse downloadStream(
        const std::string& url,
        const StreamChunkFn& onChunk,
        const TransferProgressFn& progress = nullptr,
        int64_t rangeStart = -1,
        int64_t rangeEnd = -1
    ) = 0;
};

#ifdef ROMM3DS_HAS_LIBCURL
class CurlHttpClient : public IHttpClient {
public:
    CurlHttpClient();
    ~CurlHttpClient() override;

    void setBearerToken(const std::string& token) override;
    void setSessionCookie(const std::string& cookie) override;
    void setAllowInsecureTls(bool allow) override;
    void setCaBundlePath(const std::string& path) override;
    std::string sessionCookie() const override;
    std::string lastTransferTag() const override;
    void closePersistentHandle();
    void tryClosePersistentHandle();
    void requestAbort();
    void clearAbort();

    HttpResponse execute(const HttpRequest& request) override;
    HttpResponse uploadMultipart(
        const std::string& url,
        const std::map<std::string, std::string>& headers,
        const std::vector<MultipartPart>& parts,
        int timeoutSeconds = 60
    ) override;
    HttpResponse downloadToFile(
        const std::string& url,
        const std::string& destinationPath,
        const TransferProgressFn& progress = nullptr,
        int64_t rangeStart = -1,
        int64_t rangeEnd = -1
    ) override;
    HttpResponse downloadStream(
        const std::string& url,
        const StreamChunkFn& onChunk,
        const TransferProgressFn& progress = nullptr,
        int64_t rangeStart = -1,
        int64_t rangeEnd = -1
    ) override;

private:
    mutable std::mutex authMutex_;
    std::string bearerToken_;
    std::string sessionCookie_;
    std::string caBundlePath_;
    bool allowInsecureTls_ = false;
    void* easyHandle_ = nullptr; // Persistent CURL* for HTTP/1.1 Keep-Alive + TLS session reuse!
    std::mutex handleMutex_;
    mutable std::mutex tagMutex_;
    std::string lastTransferTag_;
    std::atomic<bool> abortRequested_{false};
};
#endif

} // namespace romm3ds

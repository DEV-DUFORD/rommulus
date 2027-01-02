#pragma once

#include <atomic>
#include <cstdint>
#include <functional>
#include <map>
#include <string>
#include <vector>

namespace rommpsp {

struct HttpRequest {
    std::string method = "GET";
    std::string url;
    std::map<std::string, std::string> headers;
    std::string body;
    bool followRedirects = true;
    int timeoutSeconds = 30;
    int64_t rangeStart = -1;
    int64_t rangeEnd = -1;
    size_t maxResponseBytes = 0;
    std::string responseFilePath;
    bool omitAuth = false;
    bool freshConnection = false;
    // A server-side job can be silent until it finishes. Honor its explicit
    // deadline instead of aborting on low throughput or replaying the request.
    bool waitForCompletion = false;
    bool allowCancel = true;
    std::function<void()> onWait;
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

    bool ok() const {
        return statusCode >= 200 && statusCode < 300 && !cancelled && errorMessage.empty();
    }
};

using TransferProgressFn = std::function<bool(int64_t downloadedBytes, int64_t totalBytes)>;
using StreamChunkFn = std::function<bool(const uint8_t* data, size_t len)>;

class IHttpClient {
public:
    virtual ~IHttpClient() = default;

    virtual void setBearerToken(const std::string& token) = 0;
    virtual void setSessionCookie(const std::string& cookie) = 0;
    virtual void setAuthOrigin(const std::string& origin) = 0;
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
        int64_t rangeEnd = -1,
        bool omitAuth = false
    ) = 0;

    virtual HttpResponse downloadStream(
        const std::string& url,
        const StreamChunkFn& onChunk,
        const TransferProgressFn& progress = nullptr,
        int64_t rangeStart = -1,
        int64_t rangeEnd = -1,
        bool omitAuth = false
    ) = 0;
};

#ifdef ROMMPSP_HAS_LIBCURL
class CurlHttpClient : public IHttpClient {
public:
    CurlHttpClient();
    ~CurlHttpClient() override;

    void setBearerToken(const std::string& token) override;
    void setSessionCookie(const std::string& cookie) override;
    void setAuthOrigin(const std::string& origin) override;
    void setAllowInsecureTls(bool allow) override;
    void setCaBundlePath(const std::string& path) override;
    std::string sessionCookie() const override;
    std::string lastTransferTag() const override;
    void closePersistentHandle();
    void requestAbort();
    void clearAbort();
    void setNetworkCheck(const std::function<bool()>& check) { networkCheck_ = check; }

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
        int64_t rangeEnd = -1,
        bool omitAuth = false
    ) override;
    HttpResponse downloadStream(
        const std::string& url,
        const StreamChunkFn& onChunk,
        const TransferProgressFn& progress = nullptr,
        int64_t rangeStart = -1,
        int64_t rangeEnd = -1,
        bool omitAuth = false
    ) override;

private:
    bool isUrlSameAuthOrigin(const std::string& url) const;
    bool prepareNetwork(HttpResponse& response);
    HttpResponse executeOnce(const HttpRequest& request, bool& retry);

    std::string bearerToken_;
    std::string sessionCookie_;
    std::string authOrigin_;
    std::string caBundlePath_;
    bool allowInsecureTls_ = false;
    void* easyHandle_ = nullptr; // Persistent CURL* for HTTP/1.1 Keep-Alive + TLS session reuse
    void* multiHandle_ = nullptr;
    std::function<bool()> networkCheck_;
    std::string lastTransferTag_;
    std::atomic<bool> abortRequested_{false};
};
#endif

} // namespace rommpsp

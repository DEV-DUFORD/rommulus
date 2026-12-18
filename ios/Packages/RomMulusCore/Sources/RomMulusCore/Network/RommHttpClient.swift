import Foundation

/// Shared error taxonomy across all RomM API clients (1:1 parity with `RommApiError`).
public enum RommApiError: Error, Equatable, Sendable {
    case notFound
    /// HTTP 401 — credentials not accepted; caller must re-authenticate.
    case authExpired
    case serverError(httpCode: Int?, detail: String? = nil)
    case networkError
    case tlsError
    case parseError
    case originNotConfigured
}

/// Non-redirecting URLSessionDelegate used for `/api/login` so unexpected 3xx redirects are
/// surfaced as errors rather than silently consumed.
final class NoRedirectDelegate: NSObject, URLSessionTaskDelegate, @unchecked Sendable {
    func urlSession(
        _ session: URLSession,
        task: URLSessionTask,
        willPerformHTTPRedirection response: HTTPURLResponse,
        newRequest request: URLRequest,
        completionHandler: @escaping (URLRequest?) -> Void
    ) {
        completionHandler(nil)
    }
}

/// Thread-safe Bearer token provider injected into `RommHttpClient`.
public protocol BearerTokenProvider: Sendable {
    func currentBearerToken(for origin: String) -> String?
}

/// Shared HTTP client wrapping `URLSession` with:
/// - Automatic `Authorization: Bearer <token>` injection when a durable client token is present
/// - Cookie persistence for legacy username/password sessions (`HTTPCookieStorage`)
/// - Automatic `X-CSRFToken` header extraction from `romm_csrftoken` cookie on mutating requests
/// - Consistent TLS vs network error classification
public final class RommHttpClient: @unchecked Sendable {
    public let session: URLSession
    public let noRedirectSession: URLSession
    public let cookieStorage: HTTPCookieStorage
    private let lock = NSLock()
    private var _bearerToken: String?
    private var _bearerOrigin: String?
    private let noRedirectDelegate = NoRedirectDelegate()

    public init(
        cookieStorage: HTTPCookieStorage = .shared,
        timeoutInterval: TimeInterval = 30
    ) {
        self.cookieStorage = cookieStorage
        let config = URLSessionConfiguration.default
        config.httpCookieStorage = cookieStorage
        config.httpShouldSetCookies = true
        config.httpCookieAcceptPolicy = .always
        config.timeoutIntervalForRequest = timeoutInterval
        config.timeoutIntervalForResource = 300
        config.httpAdditionalHeaders = [
            "User-Agent": "RomMulus-iOS/0.5.1",
            "Accept": "application/json",
        ]
        self.session = URLSession(configuration: config)

        let noRedirConfig = config.copy() as! URLSessionConfiguration
        self.noRedirectSession = URLSession(
            configuration: noRedirConfig,
            delegate: noRedirectDelegate,
            delegateQueue: nil
        )
    }

    public func setBearerToken(_ token: String?, forOrigin origin: String?) {
        lock.lock()
        defer { lock.unlock() }
        _bearerToken = token
        _bearerOrigin = origin.flatMap { RommServerAddress.webOrigin(from: $0) }
    }

    public func currentBearerToken(for url: URL) -> String? {
        lock.lock()
        defer { lock.unlock() }
        guard let token = _bearerToken, !token.isEmpty else { return nil }
        if let allowed = _bearerOrigin, let urlOrigin = RommServerAddress.webOrigin(from: url.absoluteString) {
            guard allowed.caseInsensitiveCompare(urlOrigin) == .orderedSame else { return nil }
        }
        return token
    }

    public func clearCookies(for origin: String? = nil) {
        guard let cookies = cookieStorage.cookies else { return }
        if let origin, let host = URL(string: origin)?.host?.lowercased() {
            for cookie in cookies where cookie.domain.lowercased().contains(host) {
                cookieStorage.deleteCookie(cookie)
            }
        } else {
            for cookie in cookies {
                cookieStorage.deleteCookie(cookie)
            }
        }
    }

    public func csrfToken(for url: URL) -> String? {
        cookieStorage.cookies(for: url)?.first(where: { $0.name == "romm_csrftoken" })?.value
    }

    public func cookies(for url: URL) -> [HTTPCookie] {
        cookieStorage.cookies(for: url) ?? []
    }

    public func prepareRequest(
        url: URL,
        method: String = "GET",
        body: Data? = nil,
        contentType: String? = nil,
        explicitAuthorization: String? = nil,
        includeBearer: Bool = true,
        includeCsrf: Bool = false
    ) -> URLRequest {
        var req = URLRequest(url: url)
        req.httpMethod = method
        req.httpBody = body
        if let contentType {
            req.setValue(contentType, forHTTPHeaderField: "Content-Type")
        }
        if let explicitAuthorization {
            req.setValue(explicitAuthorization, forHTTPHeaderField: "Authorization")
        } else if includeBearer, let token = currentBearerToken(for: url) {
            req.setValue("Bearer \(token)", forHTTPHeaderField: "Authorization")
        }
        if includeCsrf, let csrf = csrfToken(for: url) {
            req.setValue(csrf, forHTTPHeaderField: "X-CSRFToken")
        }
        return req
    }

    public func execute(
        _ request: URLRequest,
        followRedirects: Bool = true
    ) async throws -> (Data, HTTPURLResponse) {
        let activeSession = followRedirects ? session : noRedirectSession
        let (data, response) = try await activeSession.data(for: request)
        guard let http = response as? HTTPURLResponse else {
            throw RommApiError.networkError
        }
        return (data, http)
    }

    public static func classifyResponse(_ response: HTTPURLResponse, body: Data? = nil) -> RommApiError? {
        switch response.statusCode {
        case 200...299:
            return nil
        case 401:
            return .authExpired
        case 404:
            return .notFound
        default:
            let detail = body.flatMap(extractDetailMessage)
            return .serverError(httpCode: response.statusCode, detail: detail)
        }
    }

    public static func classifyTransportError(_ error: Error) -> RommApiError {
        if let apiErr = error as? RommApiError { return apiErr }
        let nsError = error as NSError
        if nsError.domain == NSURLErrorDomain {
            switch nsError.code {
            case NSURLErrorSecureConnectionFailed,
                 NSURLErrorServerCertificateHasBadDate,
                 NSURLErrorServerCertificateUntrusted,
                 NSURLErrorServerCertificateHasUnknownRoot,
                 NSURLErrorServerCertificateNotYetValid,
                 NSURLErrorClientCertificateRejected,
                 NSURLErrorClientCertificateRequired:
                return .tlsError
            default:
                return .networkError
            }
        }
        return .networkError
    }

    public static func extractDetailMessage(from data: Data) -> String? {
        guard let obj = try? JSONSerialization.jsonObject(with: data) as? [String: Any] else { return nil }
        if let str = obj["detail"] as? String, !str.isEmpty { return str }
        if let dict = obj["detail"] as? [String: Any], let msg = dict["message"] as? String, !msg.isEmpty {
            return msg
        }
        if let msg = obj["message"] as? String, !msg.isEmpty { return msg }
        return nil
    }

    public static func parseISO8601Date(_ raw: String?) -> Date? {
        guard let raw, !raw.isEmpty else { return nil }
        let fmtFractional = ISO8601DateFormatter()
        fmtFractional.formatOptions = [.withInternetDateTime, .withFractionalSeconds]
        if let d = fmtFractional.date(from: raw) { return d }
        let fmtStandard = ISO8601DateFormatter()
        fmtStandard.formatOptions = [.withInternetDateTime]
        if let d = fmtStandard.date(from: raw) { return d }
        // Handle naive UTC timestamps without trailing Z
        if !raw.hasSuffix("Z") && !raw.contains("+") {
            if let d = fmtFractional.date(from: raw + "Z") { return d }
            if let d = fmtStandard.date(from: raw + "Z") { return d }
        }
        return nil
    }

    public static func formatISO8601Date(_ date: Date) -> String {
        let fmt = ISO8601DateFormatter()
        fmt.formatOptions = [.withInternetDateTime, .withFractionalSeconds]
        return fmt.string(from: date)
    }
}

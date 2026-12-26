import Foundation
import Darwin

public enum ServerAddressInvalidReason: String, Equatable, Sendable {
    case blank
    case missingScheme
    case unsupportedScheme
    case missingHost
    case invalidPort
    case credentialsPresent
    case queryOrFragment
    case invalidFormat
    /// HTTP to a non-private (public) host, which is never allowed.
    case insecurePublicHttp
}

public enum AddressClassification: Equatable, Sendable {
    /// HTTPS (any valid host) or HTTP to a loopback address.
    case secure
    /// HTTP to a private-LAN host (drives the amber warning).
    case privateLanHttp
}

public struct ValidServerAddress: Equatable, Hashable, Sendable {
    /// Single canonical origin string: `scheme://host[:port]/basePath`.
    public let origin: String
    public let scheme: String
    public let host: String
    /// Explicit non-default port, or nil when it is the scheme default (omitted).
    public let port: Int?
    /// Base path without redundant trailing slash(es); empty when none.
    public let basePath: String

    public init(origin: String, scheme: String, host: String, port: Int?, basePath: String) {
        self.origin = origin
        self.scheme = scheme
        self.host = host
        self.port = port
        self.basePath = basePath
    }

    public var classification: AddressClassification {
        scheme == "http" ? .privateLanHttp : .secure
    }

    public var isPrivateLanHttp: Bool {
        scheme == "http"
    }

    public var url: URL {
        guard let parsed = URL(string: origin) else {
            preconditionFailure("Cannot build URL from validated origin: \(origin)")
        }
        return parsed
    }
}

public enum ServerAddressResult: Equatable, Sendable {
    case valid(ValidServerAddress)
    case invalid(ServerAddressInvalidReason)

    public var validAddress: ValidServerAddress? {
        if case .valid(let addr) = self { return addr }
        return nil
    }
}

/// Shared, pure canonicalizer for RomM server addresses (1:1 parity with Android `RommServerAddress.kt`).
///
/// Policy: HTTPS is accepted for any valid host; HTTP is accepted only for
/// private-LAN hosts (loopback, RFC1918, link-local, ULA, `.local`). Public HTTP
/// is rejected as `.insecurePublicHttp`. HTTPS is never silently downgraded to HTTP.
public enum RommServerAddress {

    public static func parseAndNormalize(_ input: String?) -> ServerAddressResult {
        switch parseStructure(input) {
        case .invalid(let reason):
            return .invalid(reason)
        case .valid(let parsed):
            return enforceHttpPolicy(parsed)
        }
    }

    public static func parseStructure(_ input: String?) -> ServerAddressResult {
        guard let raw = input else { return .invalid(.blank) }
        let trimmed = raw.trimmingCharacters(in: .whitespacesAndNewlines)
        guard !trimmed.isEmpty else { return .invalid(.blank) }

        // Reject control characters or internal whitespace anywhere in the URL.
        if trimmed.unicodeScalars.contains(where: { CharacterSet.controlCharacters.contains($0) || $0 == " " || $0 == "\t" }) {
            return .invalid(.invalidFormat)
        }

        let withScheme: String
        if trimmed.contains("://") {
            withScheme = trimmed
        } else {
            withScheme = inferScheme(trimmed) + trimmed
        }

        guard let schemeRange = withScheme.range(of: "://") else {
            return .invalid(.invalidFormat)
        }
        let schemeLower = String(withScheme[..<schemeRange.lowerBound]).lowercased()
        guard schemeLower == "http" || schemeLower == "https" else {
            return .invalid(.unsupportedScheme)
        }

        // Reject explicit invalid port before URLComponents silently drops/fails.
        let afterScheme = String(withScheme[schemeRange.upperBound...])
        let authority = extractAuthority(afterScheme)
        if authority.isEmpty {
            return .invalid(.missingHost)
        }
        if authority.contains("@") {
            return .invalid(.credentialsPresent)
        }
        if let portValidation = validateExplicitPort(authority), !portValidation {
            return .invalid(.invalidPort)
        }

        guard let components = URLComponents(string: withScheme) else {
            return .invalid(.invalidFormat)
        }
        if components.user != nil || components.password != nil {
            return .invalid(.credentialsPresent)
        }
        if components.query != nil || components.fragment != nil || withScheme.contains("?") || withScheme.contains("#") {
            return .invalid(.queryOrFragment)
        }
        guard let rawHost = components.host, !rawHost.isEmpty else {
            return .invalid(.missingHost)
        }
        let host = rawHost.lowercased()

        // Validate host characters (reject spaces, malformed brackets, etc.)
        if host.contains(" ") {
            return .invalid(.invalidFormat)
        }

        if let port = components.port, !(1...65535).contains(port) {
            return .invalid(.invalidPort)
        }

        let defaultPort = (schemeLower == "https") ? 443 : 80
        let canonicalPort: Int? = (components.port == nil || components.port == defaultPort) ? nil : components.port

        let basePath = stripTrailingSlashes(components.percentEncodedPath)
        let origin = buildCanonicalOrigin(scheme: schemeLower, host: host, port: canonicalPort, basePath: basePath)

        return .valid(ValidServerAddress(
            origin: origin,
            scheme: schemeLower,
            host: host,
            port: canonicalPort,
            basePath: basePath
        ))
    }

    public static func apiURL(origin: String, path: String, queryItems: [URLQueryItem] = []) -> URL? {
        guard case .valid(let valid) = parseAndNormalize(origin) else { return nil }
        return apiURL(valid: valid, path: path, queryItems: queryItems)
    }

    private static let rfc3986QueryAllowed = CharacterSet(
        charactersIn: "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789-._~"
    )

    public static func apiURL(valid: ValidServerAddress, path: String, queryItems: [URLQueryItem] = []) -> URL? {
        let trimmedPath = path.hasPrefix("/") ? String(path.dropFirst()) : path
        let fullPath = valid.basePath + "/api/" + trimmedPath
        var components = URLComponents()
        components.scheme = valid.scheme
        components.host = valid.host
        components.port = valid.port
        components.path = fullPath
        if !queryItems.isEmpty {
            // Strict RFC 3986 percent-encoding of query keys/values (matching OkHttp's
            // addQueryParameter): Foundation's URLComponents leaves '+', ':', and '/' unencoded,
            // breaking ISO-8601 '+00:00' timestamps and causing reverse proxies to 404 on
            // 'container=http://webstation-X:3000'.
            components.percentEncodedQuery = queryItems.map { item in
                let k = item.name.addingPercentEncoding(withAllowedCharacters: rfc3986QueryAllowed) ?? item.name
                if let val = item.value {
                    let v = val.addingPercentEncoding(withAllowedCharacters: rfc3986QueryAllowed) ?? val
                    return "\(k)=\(v)"
                }
                return k
            }.joined(separator: "&")
        }
        return components.url
    }

    public static func resolveRelativeURL(origin: String, relativeOrAbsolute: String?) -> String? {
        guard let raw = relativeOrAbsolute?.trimmingCharacters(in: .whitespacesAndNewlines), !raw.isEmpty else {
            return nil
        }
        if raw.lowercased().hasPrefix("http://") || raw.lowercased().hasPrefix("https://") {
            return raw
        }
        let normalizedOrigin: String
        if case .valid(let valid) = parseStructure(origin) {
            normalizedOrigin = valid.origin
        } else {
            normalizedOrigin = origin.hasSuffix("/") ? String(origin.dropLast()) : origin
        }
        guard !normalizedOrigin.isEmpty else { return nil }
        let suffix = raw.hasPrefix("/") ? raw : "/\(raw)"
        return normalizedOrigin + suffix
    }

    /// Returns the origin string `scheme://host[:port]` (without basePath) for same-origin checks.
    public static func webOrigin(from origin: String) -> String? {
        guard case .valid(let valid) = parseStructure(origin) else { return nil }
        let portPart = valid.port.map { ":\($0)" } ?? ""
        let hostPart = valid.host.contains(":") ? "[\(valid.host)]" : valid.host
        return "\(valid.scheme)://\(hostPart)\(portPart)"
    }

    // MARK: - Private Helpers

    private static func enforceHttpPolicy(_ valid: ValidServerAddress) -> ServerAddressResult {
        if valid.scheme == "https" { return .valid(valid) }
        return isPrivateLanHost(valid.host) ? .valid(valid) : .invalid(.insecurePublicHttp)
    }

    private static func buildCanonicalOrigin(scheme: String, host: String, port: Int?, basePath: String) -> String {
        let portPart = port.map { ":\($0)" } ?? ""
        let hostPart = host.contains(":") ? "[\(host)]" : host
        return "\(scheme)://\(hostPart)\(portPart)\(basePath)"
    }

    private static func stripTrailingSlashes(_ path: String) -> String {
        var result = path
        while result.hasSuffix("/") {
            result.removeLast()
        }
        return result
    }

    private static let privateDomainSuffixes: [String] = [
        ".local",
        ".localhost",
        ".localdomain",
        ".lan",
        ".home",
        ".home.arpa",
        ".internal",
        ".intranet",
        ".private",
        ".corp",
        ".localnet",
        ".box",
        ".ts.net",
        ".tailscale.net",
    ]

    public static func isPrivateLanHost(_ host: String) -> Bool {
        var lower = host.lowercased()
        while lower.hasSuffix(".") { lower.removeLast() }
        guard !lower.isEmpty else { return false }
        if lower == "localhost" {
            return true
        }
        if lower.contains(":") {
            return isPrivateIPv6(lower)
        }
        if isIPv4Literal(lower) {
            return isPrivateIPv4(lower)
        }
        if !lower.contains(".") {
            return true
        }
        return privateDomainSuffixes.contains(where: { lower.hasSuffix($0) })
    }

    private static func isIPv4Literal(_ host: String) -> Bool {
        let parts = host.split(separator: ".", omittingEmptySubsequences: false)
        guard parts.count == 4 else { return false }
        return parts.allSatisfy { part in
            guard !part.isEmpty, part.count <= 3, part.allSatisfy(\.isNumber),
                  let val = Int(part), (0...255).contains(val) else { return false }
            return true
        }
    }

    private static func isPrivateIPv4(_ host: String) -> Bool {
        let octets = host.split(separator: ".").compactMap { Int($0) }
        guard octets.count == 4 else { return false }
        let a = octets[0], b = octets[1]
        return a == 127 ||
            a == 10 ||
            (a == 100 && (64...127).contains(b)) ||
            (a == 172 && (16...31).contains(b)) ||
            (a == 192 && b == 168) ||
            (a == 169 && b == 254)
    }

    private static func isPrivateIPv6(_ host: String) -> Bool {
        let stripped: String
        if host.hasPrefix("[") && host.hasSuffix("]") {
            stripped = String(host.dropFirst().dropLast())
        } else {
            stripped = host
        }
        var addr = in6_addr()
        guard inet_pton(AF_INET6, stripped, &addr) == 1 else { return false }
        let bytes = withUnsafeBytes(of: &addr) { Array($0) }
        guard bytes.count == 16 else { return false }
        let b0 = bytes[0]
        let b1 = bytes[1]
        let isLoopback = bytes.prefix(15).allSatisfy { $0 == 0 } && bytes[15] == 1
        let isUniqueLocal = (b0 & 0xfe) == 0xfc
        let isLinkLocal = b0 == 0xfe && (b1 & 0xc0) == 0x80
        return isLoopback || isUniqueLocal || isLinkLocal
    }

    private static func inferScheme(_ input: String) -> String {
        let authority = extractAuthority(input)
        let host = extractHostFromAuthority(authority)
        return (isIPv4Literal(host) || host.contains(":")) ? "http://" : "https://"
    }

    private static func extractAuthority(_ input: String) -> String {
        let delimiters = CharacterSet(charactersIn: "/?#")
        if let range = input.rangeOfCharacter(from: delimiters) {
            return String(input[..<range.lowerBound])
        }
        return input
    }

    private static func extractHostFromAuthority(_ authority: String) -> String {
        if authority.hasPrefix("[") {
            if let close = authority.firstIndex(of: "]") {
                return String(authority[authority.index(after: authority.startIndex)..<close])
            }
            return authority
        }
        if let colon = authority.lastIndex(of: ":") {
            let potentialPort = authority[authority.index(after: colon)...]
            if !potentialPort.isEmpty && potentialPort.allSatisfy(\.isNumber) {
                return String(authority[..<colon])
            }
        }
        return authority
    }

    private static func validateExplicitPort(_ authority: String) -> Bool? {
        if authority.hasPrefix("[") {
            guard let close = authority.firstIndex(of: "]") else { return false }
            let afterBracket = authority[authority.index(after: close)...]
            if afterBracket.isEmpty { return nil }
            guard afterBracket.hasPrefix(":") else { return false }
            let portStr = String(afterBracket.dropFirst())
            guard !portStr.isEmpty, portStr.allSatisfy(\.isNumber),
                  let port = Int(portStr), (1...65535).contains(port) else { return false }
            return true
        }
        let colonCount = authority.filter { $0 == ":" }.count
        if colonCount == 0 { return nil }
        if colonCount > 1 { return false } // unbracketed IPv6 or malformed
        guard let colon = authority.lastIndex(of: ":") else { return nil }
        let portStr = String(authority[authority.index(after: colon)...])
        guard !portStr.isEmpty, portStr.allSatisfy(\.isNumber),
              let port = Int(portStr), (1...65535).contains(port) else { return false }
        return true
    }
}

import Foundation

/// Scopes requested when minting a durable client token (mirrors `OnboardingContract.kt`).
public enum RommClientTokenScopes {
    public static let foregroundNative: [String] = [
        "me.read",
        "roms.read",
        "roms.user.read",
        "roms.user.write",
        "platforms.read",
        "assets.read",
        "assets.write",
        "devices.read",
        "devices.write",
        "firmware.read",
        "collections.read",
        "collections.write",
    ]

    public static let legacy48Fallback: [String] = [
        "me.read",
        "roms.read",
        "platforms.read",
        "assets.read",
        "assets.write",
        "firmware.read",
        "collections.read",
    ]

    public static let minimumRequired: [String] = [
        "me.read",
        "roms.read",
    ]

    public static func resolveScopes(grantedOauthScopes: [String]) -> [String] {
        guard !grantedOauthScopes.isEmpty else { return foregroundNative }
        let grantedSet = Set(grantedOauthScopes)
        let intersected = foregroundNative.filter { grantedSet.contains($0) }
        return intersected.isEmpty ? minimumRequired : intersected
    }
}

public struct DeviceAuthInitRequest: Encodable, Sendable {
    public let client_device_identifier: String
    public let name: String
    public let client: String
    public let platform: String
    public let client_version: String
    public let requested_scopes: [String]

    public init(
        clientDeviceIdentifier: String,
        name: String,
        client: String = "rommulus",
        platform: String = "ios",
        clientVersion: String = "0.5.1",
        requestedScopes: [String] = RommClientTokenScopes.foregroundNative
    ) {
        self.client_device_identifier = clientDeviceIdentifier
        self.name = name
        self.client = client
        self.platform = platform
        self.client_version = clientVersion
        self.requested_scopes = requestedScopes
    }
}

public struct DeviceAuthInitInfo: Equatable, Sendable {
    public let deviceCode: String
    public let userCode: String
    public let verificationUrl: String
    public let expiresInSeconds: Int
    public let pollIntervalSeconds: Int

    public init(
        deviceCode: String,
        userCode: String,
        verificationUrl: String,
        expiresInSeconds: Int,
        pollIntervalSeconds: Int
    ) {
        self.deviceCode = deviceCode
        self.userCode = userCode
        self.verificationUrl = verificationUrl
        self.expiresInSeconds = expiresInSeconds
        self.pollIntervalSeconds = pollIntervalSeconds
    }
}

public enum DeviceAuthInitResult: Equatable, Sendable {
    case success(DeviceAuthInitInfo)
    case unsupported
    case failure
}

public enum DeviceAuthTokenResult: Equatable, Sendable {
    case pending
    case slowDown
    case approved(token: String, deviceId: String, scopes: [String])
    case denied
    case expired
    case failure
}

/// RomM 5.1+ QR / OIDC device-code authentication (`POST /api/auth/device/init` & `POST /api/auth/device/token`).
public enum DeviceAuthService {

    private struct InitResponse: Decodable {
        let device_code: String?
        let user_code: String?
        let verification_path_complete: String?
        let expires_in: Int?
        let interval: Int?
    }

    private struct TokenPayload: Encodable {
        let device_code: String
    }

    private struct TokenResponse: Decodable {
        let access_token: String?
        let device_id: String?
        let scopes: [String]?
    }

    private struct ErrorResponse: Decodable {
        let detail: String?
    }

    public static func initiate(
        client: RommHttpClient,
        origin: String,
        request: DeviceAuthInitRequest
    ) async -> DeviceAuthInitResult {
        guard let url = RommServerAddress.apiURL(origin: origin, path: "auth/device/init"),
              let body = try? JSONEncoder().encode(request) else {
            return .failure
        }
        let req = client.prepareRequest(
            url: url,
            method: "POST",
            body: body,
            contentType: "application/json",
            includeBearer: false
        )
        do {
            let (data, http) = try await client.execute(req)
            if http.statusCode == 404 || http.statusCode == 405 {
                return .unsupported
            }
            guard (200...299).contains(http.statusCode),
                  let parsed = try? JSONDecoder().decode(InitResponse.self, from: data),
                  let deviceCode = parsed.device_code, !deviceCode.isEmpty,
                  let userCode = parsed.user_code, !userCode.isEmpty,
                  let relativePath = parsed.verification_path_complete,
                  let expiresIn = parsed.expires_in, expiresIn > 0,
                  let interval = parsed.interval, interval > 0,
                  let verificationUrl = buildVerificationUrl(origin: origin, relative: relativePath) else {
                return .failure
            }
            return .success(DeviceAuthInitInfo(
                deviceCode: deviceCode,
                userCode: userCode,
                verificationUrl: verificationUrl,
                expiresInSeconds: expiresIn,
                pollIntervalSeconds: interval
            ))
        } catch {
            return .failure
        }
    }

    public static func poll(
        client: RommHttpClient,
        origin: String,
        deviceCode: String
    ) async -> DeviceAuthTokenResult {
        guard let url = RommServerAddress.apiURL(origin: origin, path: "auth/device/token"),
              let body = try? JSONEncoder().encode(TokenPayload(device_code: deviceCode)) else {
            return .failure
        }
        let req = client.prepareRequest(
            url: url,
            method: "POST",
            body: body,
            contentType: "application/json",
            includeBearer: false
        )
        do {
            let (data, http) = try await client.execute(req)
            if (200...299).contains(http.statusCode) {
                guard let parsed = try? JSONDecoder().decode(TokenResponse.self, from: data),
                      let token = parsed.access_token, !token.isEmpty,
                      let deviceId = parsed.device_id, !deviceId.isEmpty else {
                    return .failure
                }
                return .approved(token: token, deviceId: deviceId, scopes: parsed.scopes ?? [])
            }
            let detail = (try? JSONDecoder().decode(ErrorResponse.self, from: data))?.detail
            switch detail {
            case "authorization_pending": return .pending
            case "slow_down": return .slowDown
            case "access_denied": return .denied
            case "expired_token": return .expired
            default: return .failure
            }
        } catch {
            return .failure
        }
    }

    public static func fetchBearerUser(
        client: RommHttpClient,
        origin: String,
        token: String
    ) async -> VerifiedUser? {
        guard let url = RommServerAddress.apiURL(origin: origin, path: "users/me") else { return nil }
        let req = client.prepareRequest(
            url: url,
            method: "GET",
            explicitAuthorization: "Bearer \(token)",
            includeBearer: false
        )
        do {
            let (data, http) = try await client.execute(req)
            guard (200...299).contains(http.statusCode), !data.isEmpty else { return nil }
            let user = AuthService.parseVerifiedUser(data)
            return (user.username?.isEmpty == false) ? user : nil
        } catch {
            return nil
        }
    }

    public static func buildVerificationUrl(origin: String, relative: String) -> String? {
        guard case .valid(let valid) = RommServerAddress.parseAndNormalize(origin) else { return nil }
        guard relative.hasPrefix("/"),
              !relative.hasPrefix("//"),
              let relComponents = URLComponents(string: relative),
              relComponents.scheme == nil,
              relComponents.host == nil else { return nil }
        var components = URLComponents()
        components.scheme = valid.scheme
        components.host = valid.host
        components.port = valid.port
        components.percentEncodedPath = valid.basePath + relComponents.percentEncodedPath
        components.percentEncodedQuery = relComponents.percentEncodedQuery
        return components.url?.absoluteString
    }
}

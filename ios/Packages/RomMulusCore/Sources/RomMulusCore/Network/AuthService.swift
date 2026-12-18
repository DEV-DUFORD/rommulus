import Foundation

public enum AuthError: Error, Equatable, Sendable {
    case invalidCredentials
    case serverError(Int?)
    case networkError
    case tlsError
    case postLoginHeartbeatFailed(Int?)
    case verificationFailed(Int?)
    case originNotConfigured
    case loginNotAvailable
}

public struct AuthSuccess: Equatable, Sendable {
    public let heartbeatAfterLogin: HeartbeatResponse
    public let verifiedUser: VerifiedUser

    public init(heartbeatAfterLogin: HeartbeatResponse, verifiedUser: VerifiedUser) {
        self.heartbeatAfterLogin = heartbeatAfterLogin
        self.verifiedUser = verifiedUser
    }
}

public enum AuthService {

    private struct VerifiedUserPayload: Decodable {
        let username: String?
        let name: String?
        let user: String?
        let admin: Bool?
        let role: String?
        let oauth_scopes: [String]?
    }

    public static func parseVerifiedUser(_ data: Data) -> VerifiedUser {
        guard let parsed = try? JSONDecoder().decode(VerifiedUserPayload.self, from: data) else {
            return VerifiedUser(username: nil, isAdmin: false)
        }
        let username = parsed.username ?? parsed.name ?? parsed.user
        let isAdmin = parsed.admin ?? (parsed.role?.lowercased() == "admin")
        return VerifiedUser(
            username: username,
            isAdmin: isAdmin,
            oauthScopes: parsed.oauth_scopes ?? []
        )
    }

    /// Executes the 3-step RomM username/password login flow:
    /// 1. `POST /api/login` with HTTP Basic Auth and empty body (redirects disabled)
    /// 2. `GET /api/heartbeat`
    /// 3. `GET /api/users/me`
    public static func login(
        client: RommHttpClient,
        origin: String,
        username: String,
        password: String
    ) async -> Result<AuthSuccess, AuthError> {
        guard let loginUrl = RommServerAddress.apiURL(origin: origin, path: "login"),
              let meUrl = RommServerAddress.apiURL(origin: origin, path: "users/me") else {
            return .failure(.originNotConfigured)
        }

        let rawCreds = "\(username):\(password)"
        guard let credData = rawCreds.data(using: .utf8) else {
            return .failure(.invalidCredentials)
        }
        let authHeader = "Basic \(credData.base64EncodedString())"
        let loginReq = client.prepareRequest(
            url: loginUrl,
            method: "POST",
            body: Data(),
            explicitAuthorization: authHeader,
            includeBearer: false
        )

        do {
            let (_, http) = try await client.execute(loginReq, followRedirects: false)
            switch http.statusCode {
            case 200...299:
                break
            case 401:
                return .failure(.invalidCredentials)
            default:
                return .failure(.serverError(http.statusCode))
            }
        } catch {
            return .failure(mapTransportError(error))
        }

        // Step 2: Confirm session with heartbeat
        let heartbeat: HeartbeatResponse
        switch await HeartbeatService.execute(client: client, origin: origin) {
        case .success(let hb):
            heartbeat = hb
        case .failure(.httpError(let code)):
            return .failure(.postLoginHeartbeatFailed(code))
        case .failure(.tlsError):
            return .failure(.tlsError)
        case .failure:
            return .failure(.postLoginHeartbeatFailed(nil))
        }

        // Step 3: Verify user via /api/users/me
        let verifyReq = client.prepareRequest(url: meUrl, method: "GET", includeBearer: false)
        do {
            let (data, http) = try await client.execute(verifyReq)
            switch http.statusCode {
            case 200...299:
                let user = data.isEmpty ? VerifiedUser(username: username, isAdmin: false) : parseVerifiedUser(data)
                return .success(AuthSuccess(heartbeatAfterLogin: heartbeat, verifiedUser: user))
            default:
                return .failure(.verificationFailed(http.statusCode))
            }
        } catch {
            return .failure(mapTransportError(error))
        }
    }

    public static func verifyExistingSession(
        client: RommHttpClient,
        origin: String
    ) async -> Result<AuthSuccess, AuthError> {
        await verifySession(client: client, origin: origin, authorization: nil)
    }

    public static func verifyBearerSession(
        client: RommHttpClient,
        origin: String,
        token: String
    ) async -> Result<AuthSuccess, AuthError> {
        guard !token.trimmingCharacters(in: .whitespacesAndNewlines).isEmpty else {
            return .failure(.verificationFailed(401))
        }
        return await verifySession(client: client, origin: origin, authorization: "Bearer \(token)")
    }

    private static func verifySession(
        client: RommHttpClient,
        origin: String,
        authorization: String?
    ) async -> Result<AuthSuccess, AuthError> {
        guard let meUrl = RommServerAddress.apiURL(origin: origin, path: "users/me") else {
            return .failure(.originNotConfigured)
        }
        let req = client.prepareRequest(
            url: meUrl,
            method: "GET",
            explicitAuthorization: authorization,
            includeBearer: authorization == nil
        )
        do {
            let (data, http) = try await client.execute(req)
            switch http.statusCode {
            case 200...299:
                let user = data.isEmpty ? VerifiedUser(username: nil, isAdmin: false) : parseVerifiedUser(data)
                switch await HeartbeatService.execute(client: client, origin: origin) {
                case .success(let hb):
                    return .success(AuthSuccess(heartbeatAfterLogin: hb, verifiedUser: user))
                case .failure(.httpError(let code)):
                    return .failure(.postLoginHeartbeatFailed(code))
                case .failure(.tlsError):
                    return .failure(.tlsError)
                case .failure:
                    return .failure(.postLoginHeartbeatFailed(nil))
                }
            case 401:
                return .failure(.verificationFailed(401))
            default:
                return .failure(.serverError(http.statusCode))
            }
        } catch {
            return .failure(mapTransportError(error))
        }
    }

    private static func mapTransportError(_ error: Error) -> AuthError {
        switch RommHttpClient.classifyTransportError(error) {
        case .tlsError: return .tlsError
        default: return .networkError
        }
    }
}

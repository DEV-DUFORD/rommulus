import Foundation

public enum SessionRestoreResult: Equatable, Sendable {
    case restored(SessionRecord)
    case noSession
    case expired
    case networkUnavailable(SessionRecord)
}

/// High-level auth & durable session lifecycle manager (mirrors Android `AuthRepository` + `QrLoginRepository`).
public final class AuthRepository: @unchecked Sendable {
    public let client: RommHttpClient
    public let storage: RommStorage
    public let tokenStore: ClientTokenStoreProtocol

    public init(
        client: RommHttpClient,
        storage: RommStorage,
        tokenStore: ClientTokenStoreProtocol = KeychainTokenStore()
    ) {
        self.client = client
        self.storage = storage
        self.tokenStore = tokenStore
    }

    public func checkHeartbeat(origin: String) async -> Result<HeartbeatResponse, HeartbeatError> {
        await HeartbeatService.execute(client: client, origin: origin)
    }

    /// Probes whether the RomM server allows anonymous Kiosk / public demo access (e.g. `https://demo.romm.app`).
    public func probeKioskAvailable(origin: String) async -> Bool {
        guard case .valid(let valid) = RommServerAddress.parseAndNormalize(origin) else { return false }
        client.setBearerToken(nil, forOrigin: nil)
        client.clearCookies(for: valid.origin)
        if case .success = await AuthService.verifyExistingSession(client: client, origin: valid.origin) {
            return true
        }
        return false
    }

    /// Signs in anonymously to a RomM server running in Kiosk / `DISABLE_AUTH` mode.
    public func signInKiosk(origin: String) async -> Result<SessionRecord, AuthError> {
        guard case .valid(let valid) = RommServerAddress.parseAndNormalize(origin) else {
            return .failure(.originNotConfigured)
        }
        client.setBearerToken(nil, forOrigin: nil)
        switch await AuthService.verifyExistingSession(client: client, origin: valid.origin) {
        case .failure(let err):
            return .failure(err)
        case .success(let ok):
            let record = SessionRecord(
                origin: valid.origin,
                username: ok.verifiedUser.username ?? "kiosk",
                isAdmin: ok.verifiedUser.isAdmin,
                serverVersion: ok.heartbeatAfterLogin.version,
                deviceId: nil,
                clientDeviceIdentifier: storage.clientDeviceIdentifier
            )
            storage.saveSession(record)
            return .success(record)
        }
    }

    /// Username/password login + durable client token acquisition with scope fallback.
    public func login(origin: String, username: String, password: String) async -> Result<SessionRecord, AuthError> {
        guard case .valid(let valid) = RommServerAddress.parseAndNormalize(origin) else {
            return .failure(.originNotConfigured)
        }
        client.setBearerToken(nil, forOrigin: nil)
        let authResult = await AuthService.login(client: client, origin: valid.origin, username: username, password: password)
        switch authResult {
        case .failure(let err):
            return .failure(err)
        case .success(let success):
            let resolvedUsername = success.verifiedUser.username ?? username
            let token = await acquireDurableToken(
                origin: valid.origin,
                grantedScopes: success.verifiedUser.oauthScopes
            )
            if let token {
                tokenStore.setToken(token, origin: valid.origin, username: resolvedUsername)
                client.setBearerToken(token, forOrigin: valid.origin)
            }
            let record = SessionRecord(
                origin: valid.origin,
                username: resolvedUsername,
                isAdmin: success.verifiedUser.isAdmin,
                serverVersion: success.heartbeatAfterLogin.version,
                deviceId: nil,
                clientDeviceIdentifier: storage.clientDeviceIdentifier
            )
            storage.saveSession(record)
            return .success(record)
        }
    }

    /// Completes QR / OIDC device auth once `DeviceAuthService.poll` returns `.approved`.
    public func completeDeviceAuth(
        origin: String,
        token: String,
        deviceId: String
    ) async -> Result<SessionRecord, AuthError> {
        guard case .valid(let valid) = RommServerAddress.parseAndNormalize(origin) else {
            return .failure(.originNotConfigured)
        }
        guard let user = await DeviceAuthService.fetchBearerUser(client: client, origin: valid.origin, token: token),
              let username = user.username, !username.isEmpty else {
            return .failure(.verificationFailed(401))
        }
        let version: String?
        if case .success(let hb) = await HeartbeatService.execute(client: client, origin: valid.origin) {
            version = hb.version
        } else {
            version = nil
        }

        tokenStore.setToken(token, origin: valid.origin, username: username)
        client.setBearerToken(token, forOrigin: valid.origin)
        let record = SessionRecord(
            origin: valid.origin,
            username: username,
            isAdmin: user.isAdmin,
            serverVersion: version,
            deviceId: deviceId,
            clientDeviceIdentifier: storage.clientDeviceIdentifier
        )
        storage.saveSession(record)
        return .success(record)
    }

    /// Attempts to restore an existing durable session at app launch.
    public func restoreSession() async -> SessionRestoreResult {
        guard let record = storage.loadSession() else { return .noSession }
        if let token = tokenStore.getToken(origin: record.origin, username: record.username) {
            client.setBearerToken(token, forOrigin: record.origin)
            switch await AuthService.verifyBearerSession(client: client, origin: record.origin, token: token) {
            case .success(let ok):
                let updated = SessionRecord(
                    origin: record.origin,
                    username: ok.verifiedUser.username ?? record.username,
                    isAdmin: ok.verifiedUser.isAdmin,
                    serverVersion: ok.heartbeatAfterLogin.version ?? record.serverVersion,
                    deviceId: record.deviceId,
                    clientDeviceIdentifier: record.clientDeviceIdentifier,
                    signedInAtMillis: record.signedInAtMillis
                )
                storage.saveSession(updated)
                return .restored(updated)
            case .failure(.verificationFailed):
                // Try cookie fallback before expiring.
                break
            case .failure(.networkError), .failure(.tlsError), .failure(.postLoginHeartbeatFailed), .failure(.serverError):
                return .networkUnavailable(record)
            case .failure:
                return .expired
            }
        }

        // Fallback: check session cookies.
        switch await AuthService.verifyExistingSession(client: client, origin: record.origin) {
        case .success(let ok):
            let resolvedUser = ok.verifiedUser.username ?? record.username
            if let freshToken = await acquireDurableToken(origin: record.origin, grantedScopes: ok.verifiedUser.oauthScopes) {
                tokenStore.setToken(freshToken, origin: record.origin, username: resolvedUser)
                client.setBearerToken(freshToken, forOrigin: record.origin)
            }
            return .restored(record)
        case .failure(.networkError), .failure(.tlsError), .failure(.postLoginHeartbeatFailed), .failure(.serverError):
            return .networkUnavailable(record)
        case .failure:
            return .expired
        }
    }

    public func logout() {
        if let record = storage.loadSession() {
            tokenStore.clearToken(origin: record.origin, username: record.username)
            client.clearCookies(for: record.origin)
        }
        client.setBearerToken(nil, forOrigin: nil)
        storage.clearSession()
    }

    private func acquireDurableToken(origin: String, grantedScopes: [String]) async -> String? {
        let primary = RommClientTokenScopes.resolveScopes(grantedOauthScopes: grantedScopes)
        let candidates: [[String]] = [
            primary,
            RommClientTokenScopes.legacy48Fallback,
            RommClientTokenScopes.minimumRequired,
        ]
        for scopes in candidates {
            switch await RommSyncApi.acquireClientToken(client: client, origin: origin, scopes: scopes) {
            case .success(let info):
                return info.token
            case .tokenLimitReached:
                // Free the oldest RomMulus iOS token if at cap and retry once.
                if case .success(let list) = await RommSyncApi.listClientTokens(client: client, origin: origin),
                   let oldest = list.filter({ $0.name.contains("rommulus") }).sorted(by: { ($0.createdAtEpochSeconds ?? 0) < ($1.createdAtEpochSeconds ?? 0) }).first {
                    let revoked = await RommSyncApi.revokeClientToken(client: client, origin: origin, tokenId: oldest.id)
                    if revoked, case .success(let retry) = await RommSyncApi.acquireClientToken(client: client, origin: origin, scopes: scopes) {
                        return retry.token
                    }
                }
                return nil
            case .failure(.serverError(let code, _)) where code == 400 || code == 403 || code == 422:
                continue
            case .failure:
                return nil
            }
        }
        return nil
    }
}

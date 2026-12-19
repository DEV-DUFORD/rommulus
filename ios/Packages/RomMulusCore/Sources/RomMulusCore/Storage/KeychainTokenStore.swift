import Foundation
import Security

public protocol ClientTokenStoreProtocol: Sendable {
    func getToken(origin: String, username: String) -> String?
    @discardableResult
    func setToken(_ token: String, origin: String, username: String) -> Bool
    func clearToken(origin: String, username: String)
    func clearAll()
}

/// Keychain-backed client token store (`kSecClassGenericPassword`, `kSecAttrAccessibleAfterFirstUnlockThisDeviceOnly`).
public final class KeychainTokenStore: ClientTokenStoreProtocol, @unchecked Sendable {
    private let service: String

    public init(service: String = "com.devduford.rommulus.client-tokens") {
        self.service = service
    }

    private func accountKey(origin: String, username: String) -> String {
        "\(origin.lowercased())::\(username.lowercased())"
    }

    public func getToken(origin: String, username: String) -> String? {
        let query: [String: Any] = [
            kSecClass as String: kSecClassGenericPassword,
            kSecAttrService as String: service,
            kSecAttrAccount as String: accountKey(origin: origin, username: username),
            kSecReturnData as String: true,
            kSecMatchLimit as String: kSecMatchLimitOne,
        ]
        var result: AnyObject?
        let status = SecItemCopyMatching(query as CFDictionary, &result)
        guard status == errSecSuccess, let data = result as? Data else { return nil }
        return String(data: data, encoding: .utf8)
    }

    @discardableResult
    public func setToken(_ token: String, origin: String, username: String) -> Bool {
        guard let data = token.data(using: .utf8) else { return false }
        let account = accountKey(origin: origin, username: username)
        let baseQuery: [String: Any] = [
            kSecClass as String: kSecClassGenericPassword,
            kSecAttrService as String: service,
            kSecAttrAccount as String: account,
        ]
        SecItemDelete(baseQuery as CFDictionary)
        var addQuery = baseQuery
        addQuery[kSecValueData as String] = data
        addQuery[kSecAttrAccessible as String] = kSecAttrAccessibleAfterFirstUnlockThisDeviceOnly
        let status = SecItemAdd(addQuery as CFDictionary, nil)
        return status == errSecSuccess
    }

    public func clearToken(origin: String, username: String) {
        let query: [String: Any] = [
            kSecClass as String: kSecClassGenericPassword,
            kSecAttrService as String: service,
            kSecAttrAccount as String: accountKey(origin: origin, username: username),
        ]
        SecItemDelete(query as CFDictionary)
    }

    public func clearAll() {
        let query: [String: Any] = [
            kSecClass as String: kSecClassGenericPassword,
            kSecAttrService as String: service,
        ]
        SecItemDelete(query as CFDictionary)
    }
}

/// In-memory token store for unit tests and ephemeral preview sessions.
public final class InMemoryTokenStore: ClientTokenStoreProtocol, @unchecked Sendable {
    private let lock = NSLock()
    private var tokens: [String: String] = [:]

    public init() {}

    private func key(_ origin: String, _ username: String) -> String {
        "\(origin.lowercased())::\(username.lowercased())"
    }

    public func getToken(origin: String, username: String) -> String? {
        lock.lock(); defer { lock.unlock() }
        return tokens[key(origin, username)]
    }

    @discardableResult
    public func setToken(_ token: String, origin: String, username: String) -> Bool {
        lock.lock(); defer { lock.unlock() }
        tokens[key(origin, username)] = token
        return true
    }

    public func clearToken(origin: String, username: String) {
        lock.lock(); defer { lock.unlock() }
        tokens.removeValue(forKey: key(origin, username))
    }

    public func clearAll() {
        lock.lock(); defer { lock.unlock() }
        tokens.removeAll()
    }
}

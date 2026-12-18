import Foundation

public enum HeartbeatError: Error, Equatable, Sendable {
    case originNotConfigured
    case networkError
    case tlsError
    case httpError(Int)
    case parseError
}

public enum HeartbeatService {

    private struct HeartbeatPayload: Decodable {
        struct SystemSection: Decodable {
            let VERSION: String?
            let SHOW_SETUP_WIZARD: Bool?
        }
        struct EmulationSection: Decodable {
            let DISABLE_EMULATOR_JS: Bool?
        }
        struct FrontendSection: Decodable {
            let DISABLE_USERPASS_LOGIN: Bool?
        }
        struct OidcSection: Decodable {
            let ENABLED: Bool?
            let PROVIDER: String?
        }

        let SYSTEM: SystemSection?
        let EMULATION: EmulationSection?
        let FRONTEND: FrontendSection?
        let OIDC: OidcSection?
        // Legacy pre-5.0 flat fields
        let version: String?
        let setup_complete: Bool?
        let userpass_enabled: Bool?
        let emulatorjs_enabled: Bool?
        let message: String?
    }

    public static func parse(_ data: Data) -> Result<HeartbeatResponse, HeartbeatError> {
        guard !data.isEmpty,
              let json = try? JSONDecoder().decode(HeartbeatPayload.self, from: data) else {
            return .failure(.parseError)
        }

        let version = json.SYSTEM?.VERSION ?? json.version
        let setupComplete: Bool
        if let sys = json.SYSTEM {
            setupComplete = !(sys.SHOW_SETUP_WIZARD ?? true)
        } else {
            setupComplete = json.setup_complete ?? false
        }

        let userpassEnabled: Bool
        if let fe = json.FRONTEND {
            userpassEnabled = !(fe.DISABLE_USERPASS_LOGIN ?? true)
        } else {
            userpassEnabled = json.userpass_enabled ?? false
        }

        let emulatorJsEnabled: Bool
        if let emu = json.EMULATION {
            emulatorJsEnabled = !(emu.DISABLE_EMULATOR_JS ?? true)
        } else {
            emulatorJsEnabled = json.emulatorjs_enabled ?? false
        }

        let oidcEnabled = json.OIDC?.ENABLED == true
        let oidcProvider = json.OIDC?.PROVIDER?.trimmingCharacters(in: .whitespacesAndNewlines)

        return .success(HeartbeatResponse(
            version: version,
            setupComplete: setupComplete,
            userpassEnabled: userpassEnabled,
            emulatorJsEnabled: emulatorJsEnabled,
            rawMessage: json.message,
            oidcEnabled: oidcEnabled,
            oidcProvider: (oidcProvider?.isEmpty == false) ? oidcProvider : nil
        ))
    }

    public static func execute(
        client: RommHttpClient,
        origin: String
    ) async -> Result<HeartbeatResponse, HeartbeatError> {
        guard let url = RommServerAddress.apiURL(origin: origin, path: "heartbeat") else {
            return .failure(.originNotConfigured)
        }
        let request = client.prepareRequest(url: url, method: "GET", includeBearer: false)
        do {
            let (data, http) = try await client.execute(request)
            guard (200...299).contains(http.statusCode) else {
                return .failure(.httpError(http.statusCode))
            }
            return parse(data)
        } catch {
            switch RommHttpClient.classifyTransportError(error) {
            case .tlsError: return .failure(.tlsError)
            default: return .failure(.networkError)
            }
        }
    }
}

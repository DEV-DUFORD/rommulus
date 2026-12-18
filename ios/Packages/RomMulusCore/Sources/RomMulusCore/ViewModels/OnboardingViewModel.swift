import Foundation

@MainActor
public final class OnboardingViewModel: ObservableObject {
    public enum Step: Equatable {
        case enterServer
        case chooseAuthMethod(HeartbeatResponse)
        case qrLogin(DeviceAuthInitInfo)
    }

    @Published public var step: Step = .enterServer
    @Published public var serverInput: String
    @Published public var normalizedOrigin: String = ""
    @Published public var privateLanHttpWarning: Bool = false
    @Published public var kioskModeAvailable: Bool = false
    @Published public var username: String = ""
    @Published public var password: String = ""
    @Published public var isLoading: Bool = false
    @Published public var errorMessage: String?
    @Published public var qrStatusMessage: String?

    private let container: AppContainer
    private var qrPollTask: Task<Void, Never>?

    public init(container: AppContainer) {
        self.container = container
        self.serverInput = container.storage.lastServerOrigin
    }

    deinit {
        qrPollTask?.cancel()
    }

    public func probeServer() async {
        errorMessage = nil
        privateLanHttpWarning = false

        switch RommServerAddress.parseAndNormalize(serverInput) {
        case .invalid(let reason):
            errorMessage = Self.describeInvalidReason(reason)
            return
        case .valid(let valid):
            normalizedOrigin = valid.origin
            privateLanHttpWarning = valid.isPrivateLanHttp
            container.storage.lastServerOrigin = valid.origin
        }

        isLoading = true
        defer { isLoading = false }

        switch await container.authRepository.checkHeartbeat(origin: normalizedOrigin) {
        case .success(let hb):
            if !hb.setupComplete {
                errorMessage = "Your RomM server hasn't completed its initial setup wizard yet."
                return
            }
            kioskModeAvailable = await container.authRepository.probeKioskAvailable(origin: normalizedOrigin)
            step = .chooseAuthMethod(hb)
        case .failure(.tlsError):
            errorMessage = "TLS certificate error connecting to \(normalizedOrigin). Ensure your HTTPS certificate is trusted by iOS."
        case .failure(.httpError(let code)):
            errorMessage = "Server responded with HTTP \(code). Check the server URL."
        case .failure(.parseError):
            errorMessage = "Server did not return a valid RomM heartbeat response."
        case .failure:
            errorMessage = "Could not reach \(normalizedOrigin). Check network connectivity and server URL."
        }
    }

    public func continueInKioskMode() async {
        errorMessage = nil
        isLoading = true
        defer { isLoading = false }

        switch await container.authRepository.signInKiosk(origin: normalizedOrigin) {
        case .success(let record):
            await container.didSignIn(record)
        case .failure:
            errorMessage = "Could not connect in public/kiosk mode. Please sign in with an account."
        }
    }

    public func signInWithPassword() async {
        errorMessage = nil
        let trimmedUser = username.trimmingCharacters(in: .whitespacesAndNewlines)
        guard !trimmedUser.isEmpty, !password.isEmpty else {
            errorMessage = "Enter both username and password."
            return
        }
        isLoading = true
        defer { isLoading = false }

        switch await container.authRepository.login(origin: normalizedOrigin, username: trimmedUser, password: password) {
        case .success(let record):
            password = ""
            await container.didSignIn(record)
        case .failure(.invalidCredentials):
            errorMessage = "Invalid username or password."
        case .failure(.tlsError):
            errorMessage = "TLS certificate error during sign-in."
        case .failure(.networkError):
            errorMessage = "Network error communicating with the server."
        case .failure(.serverError(let code)):
            errorMessage = "Server error (\(code.map(String.init) ?? "unknown")) during sign-in."
        case .failure:
            errorMessage = "Sign-in verification failed. Please try again."
        }
    }

    public func startQrDeviceAuth(deviceName: String = "RomMulus iOS") async {
        errorMessage = nil
        qrStatusMessage = nil
        isLoading = true

        let initReq = DeviceAuthInitRequest(
            clientDeviceIdentifier: container.storage.clientDeviceIdentifier,
            name: deviceName
        )
        let result = await DeviceAuthService.initiate(
            client: container.httpClient,
            origin: normalizedOrigin,
            request: initReq
        )
        isLoading = false

        switch result {
        case .success(let info):
            step = .qrLogin(info)
            qrStatusMessage = "Scan the QR code or tap Open in Browser to approve this device."
            startPolling(info: info)
        case .unsupported:
            errorMessage = "This RomM server version does not support QR / Device code sign-in. Use username & password instead."
        case .failure:
            errorMessage = "Could not start QR sign-in. Please try again."
        }
    }

    public func cancelQrLogin() {
        qrPollTask?.cancel()
        qrPollTask = nil
        qrStatusMessage = nil
        step = .enterServer
    }

    public func goBackToServer() {
        qrPollTask?.cancel()
        qrPollTask = nil
        errorMessage = nil
        step = .enterServer
    }

    private func startPolling(info: DeviceAuthInitInfo) {
        qrPollTask?.cancel()
        qrPollTask = Task { [weak self] in
            guard let self else { return }
            var intervalNs = UInt64(max(2, info.pollIntervalSeconds)) * 1_000_000_000
            let deadline = Date().addingTimeInterval(TimeInterval(info.expiresInSeconds))

            while !Task.isCancelled && Date() < deadline {
                try? await Task.sleep(nanoseconds: intervalNs)
                if Task.isCancelled { return }

                let pollResult = await DeviceAuthService.poll(
                    client: container.httpClient,
                    origin: normalizedOrigin,
                    deviceCode: info.deviceCode
                )
                switch pollResult {
                case .pending:
                    continue
                case .slowDown:
                    intervalNs += 2_000_000_000
                case .approved(let token, let deviceId, _):
                    qrStatusMessage = "Approved! Completing sign-in…"
                    switch await container.authRepository.completeDeviceAuth(origin: normalizedOrigin, token: token, deviceId: deviceId) {
                    case .success(let record):
                        await container.didSignIn(record)
                        return
                    case .failure:
                        errorMessage = "Device was approved, but verifying your account failed."
                        return
                    }
                case .denied:
                    errorMessage = "Sign-in request was denied."
                    qrStatusMessage = nil
                    return
                case .expired:
                    errorMessage = "Sign-in code expired. Request a new code to try again."
                    qrStatusMessage = nil
                    return
                case .failure:
                    continue
                }
            }
            if !Task.isCancelled {
                errorMessage = "Sign-in code expired."
                qrStatusMessage = nil
            }
        }
    }

    public static func describeInvalidReason(_ reason: ServerAddressInvalidReason) -> String {
        switch reason {
        case .blank: return "Enter your RomM server URL."
        case .unsupportedScheme: return "Only http:// and https:// addresses are supported."
        case .missingHost: return "Server address is missing a hostname."
        case .invalidPort: return "Port number must be between 1 and 65535."
        case .credentialsPresent: return "Do not include a username or password in the URL."
        case .queryOrFragment: return "Remove query parameters or fragments from the server URL."
        case .insecurePublicHttp: return "Plain HTTP is only allowed for local/private LAN servers. Use https:// for public servers."
        default: return "Enter a valid RomM server URL (e.g. https://romm.example.com)."
        }
    }
}

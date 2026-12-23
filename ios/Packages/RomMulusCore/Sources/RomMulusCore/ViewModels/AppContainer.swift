import Foundation
import Combine

/// Root dependency container & observable app state shared across all iOS SwiftUI views.
@MainActor
public final class AppContainer: ObservableObject {
    public let httpClient: RommHttpClient
    public let storage: RommStorage
    public let tokenStore: ClientTokenStoreProtocol
    public let authRepository: AuthRepository
    public let contentCache: ContentCache
    public let firmwareRepository: FirmwareRepository
    public let saveSyncCoordinator: SaveSyncCoordinator
    public private(set) var downloadQueue: RomDownloadQueueManager!
    private var downloadQueueCancellable: AnyCancellable?

    @Published public var phase: AppPhase = .checkingSession
    @Published public var session: SessionRecord?
    @Published public var theme: RommTheme
    @Published public var showStreamableGames: Bool
    @Published public var enableHeavyInterpreterCores: Bool
    @Published public var videoOptions: EmulationVideoOptions
    @Published public var streamingConfig: StreamingConfig = StreamingConfig(enabled: false)
    @Published public var isOfflineMode: Bool = false
    @Published public var libraryRefreshToken: Int = 0

    public func notifyLibraryChanged() {
        libraryRefreshToken &+= 1
    }

    public enum AppPhase: Equatable {
        case checkingSession
        case onboarding
        case authenticated
    }

    public init(
        storage: RommStorage? = nil,
        tokenStore: ClientTokenStoreProtocol = KeychainTokenStore(),
        httpClient: RommHttpClient = RommHttpClient()
    ) {
        let resolvedStorage: RommStorage
        if let storage {
            resolvedStorage = storage
        } else {
            do {
                resolvedStorage = try RommStorage()
            } catch {
                // Fallback to temp directory if app support fails unexpectedly.
                let fallbackPaths = AppPaths(baseDirectory: FileManager.default.temporaryDirectory.appendingPathComponent("RomMulusFallback", isDirectory: true))
                resolvedStorage = try! RommStorage(paths: fallbackPaths)
            }
        }
        self.httpClient = httpClient
        self.storage = resolvedStorage
        self.tokenStore = tokenStore
        self.authRepository = AuthRepository(client: httpClient, storage: resolvedStorage, tokenStore: tokenStore)
        self.contentCache = ContentCache(storage: resolvedStorage, client: httpClient)
        self.firmwareRepository = FirmwareRepository(storage: resolvedStorage, client: httpClient)
        self.saveSyncCoordinator = SaveSyncCoordinator(storage: resolvedStorage, client: httpClient)

        self.theme = resolvedStorage.theme
        self.showStreamableGames = resolvedStorage.showStreamableGames
        self.enableHeavyInterpreterCores = resolvedStorage.enableHeavyInterpreterCores
        self.videoOptions = resolvedStorage.videoOptions

        let cache = self.contentCache
        self.downloadQueue = RomDownloadQueueManager { [weak self] romId, onProgress in
            guard let self else { return .cancelled }
            let origin = await MainActor.run { self.origin }
            let includeHeavy = await MainActor.run { self.enableHeavyInterpreterCores }
            let result = await cache.ensureStaged(
                origin: origin,
                romId: romId,
                includeHeavyCores: includeHeavy,
                onProgress: onProgress
            )
            switch result {
            case .success:
                return .downloaded
            case .failure(.cancelled):
                return .cancelled
            case .failure(let err):
                return .failed("\(err)")
            }
        }
        self.downloadQueueCancellable = self.downloadQueue.objectWillChange.sink { [weak self] _ in
            self?.objectWillChange.send()
        }
    }

    public var origin: String {
        session?.origin ?? storage.lastServerOrigin
    }

    public func bootstrap() async {
        phase = .checkingSession
        switch await authRepository.restoreSession() {
        case .restored(let record):
            session = record
            isOfflineMode = false
            phase = .authenticated
            await postAuthWarmup(origin: record.origin)
        case .networkUnavailable(let record):
            session = record
            isOfflineMode = true
            phase = .authenticated
        case .noSession, .expired:
            session = nil
            isOfflineMode = false
            phase = .onboarding
        }
    }

    public func didSignIn(_ record: SessionRecord) async {
        session = record
        isOfflineMode = false
        phase = .authenticated
        await postAuthWarmup(origin: record.origin)
    }

    public func logout() {
        downloadQueue.cancelAll()
        authRepository.logout()
        session = nil
        streamingConfig = StreamingConfig(enabled: false)
        isOfflineMode = false
        phase = .onboarding
    }

    public func setTheme(_ newTheme: RommTheme) {
        theme = newTheme
        storage.theme = newTheme
    }

    public func setShowStreamableGames(_ enabled: Bool) {
        showStreamableGames = enabled
        storage.showStreamableGames = enabled
    }

    public func setEnableHeavyInterpreterCores(_ enabled: Bool) {
        enableHeavyInterpreterCores = enabled
        storage.enableHeavyInterpreterCores = enabled
    }

    public func setVideoOptions(_ options: EmulationVideoOptions) {
        videoOptions = options
        storage.videoOptions = options
    }

    public func refreshStreamingConfig() async {
        guard !origin.isEmpty else { return }
        if case .success(let cfg) = await RommStreamingApi.fetchConfig(client: httpClient, origin: origin) {
            streamingConfig = cfg
        }
    }

    public func isPlatformVisible(_ platformSlug: String) -> Bool {
        if CoreManifest.isNativelySupported(platformSlug: platformSlug, includeHeavyInterpreterCores: enableHeavyInterpreterCores) {
            return true
        }
        if showStreamableGames && streamingConfig.container(forPlatform: platformSlug) != nil {
            return true
        }
        return false
    }

    private func postAuthWarmup(origin: String) async {
        await refreshStreamingConfig()
        Task.detached { [saveSyncCoordinator] in
            await saveSyncCoordinator.drainPendingUploads(origin: origin)
        }
    }
}

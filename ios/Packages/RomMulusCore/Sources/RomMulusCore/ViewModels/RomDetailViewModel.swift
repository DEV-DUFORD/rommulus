import Foundation

public struct NativeLaunchRequest: Identifiable, Equatable, Sendable {
    public var id: String { "\(stagedRom.romId)::\(saveURL.path)" }
    public let stagedRom: StagedRom
    public let saveURL: URL
    public let saveSlot: String
    public let systemDirectory: URL

    public init(stagedRom: StagedRom, saveURL: URL, saveSlot: String, systemDirectory: URL) {
        self.stagedRom = stagedRom
        self.saveURL = saveURL
        self.saveSlot = saveSlot
        self.systemDirectory = systemDirectory
    }
}

public struct StreamLaunchRequest: Identifiable, Equatable, Sendable {
    public var id: String { "\(romId)::\(platform)::\(multiplayer)::\(joinContainer ?? "")" }
    public let romId: Int64
    public let romTitle: String
    public let platform: String
    public let containerConfig: StreamingContainerConfig?
    public let resumeChoice: StreamResumeChoice
    public let multiplayer: Bool
    public let joinContainer: String?
    public let joinedHostUrl: String?

    public init(
        romId: Int64,
        romTitle: String,
        platform: String,
        containerConfig: StreamingContainerConfig?,
        resumeChoice: StreamResumeChoice,
        multiplayer: Bool,
        joinContainer: String?,
        joinedHostUrl: String?
    ) {
        self.romId = romId
        self.romTitle = romTitle
        self.platform = platform
        self.containerConfig = containerConfig
        self.resumeChoice = resumeChoice
        self.multiplayer = multiplayer
        self.joinContainer = joinContainer
        self.joinedHostUrl = joinedHostUrl
    }
}

@MainActor
public final class RomDetailViewModel: ObservableObject {
    @Published public var romId: Int64
    @Published public var detail: RomDetail?
    @Published public var isLoading: Bool = false
    @Published public var errorMessage: String?

    @Published public var isCachedLocally: Bool = false
    @Published public var downloadProgress: Double?
    @Published public var isWorking: Bool = false
    @Published public var statusMessage: String?

    // Saves & Stream states
    @Published public var serverSaves: [ServerSaveInfo] = []
    @Published public var saveSummary: SaveSummaryInfo?
    @Published public var streamStates: [RommStreamStateInfo] = []
    @Published public var selectedNativeSave: NativeSaveChoice = .latest
    @Published public var selectedStreamResume: StreamResumeChoice = .latest

    // Collections
    @Published public var collections: [CollectionSummary] = []

    // Launch triggers & sheets
    @Published public var pendingNativeLaunch: NativeLaunchRequest?
    @Published public var pendingStreamLaunch: StreamLaunchRequest?
    @Published public var activeConflict: SaveConflictInfo?
    @Published public var missingBiosSystem: BiosSystem?

    private let container: AppContainer

    public init(container: AppContainer, romId: Int64) {
        self.container = container
        self.romId = romId
        self.isCachedLocally = container.contentCache.cachedRom(romId: romId) != nil
    }

    public var nativeCore: CoreDescriptor? {
        guard let slug = detail?.platformSlug else { return nil }
        return CoreManifest.core(forPlatformSlug: slug, includeHeavyInterpreterCores: container.enableHeavyInterpreterCores)
    }

    public var streamingContainer: StreamingContainerConfig? {
        guard let slug = detail?.platformSlug else { return nil }
        return container.streamingConfig.container(forPlatform: slug)
    }

    public func load() async {
        isLoading = true
        errorMessage = nil
        isCachedLocally = container.contentCache.cachedRom(romId: romId) != nil
        defer { isLoading = false }

        switch await LibraryApi.fetchRomDetail(client: container.httpClient, origin: container.origin, romId: romId) {
        case .success(let d):
            detail = d
        case .failure(.authExpired):
            container.logout()
            return
        case .failure:
            // Offline fallback from cached ROM record if available.
            if let cached = container.contentCache.cachedRom(romId: romId) {
                detail = RomDetail(
                    id: cached.romId,
                    title: cached.title,
                    platformDisplayName: cached.platformDisplayName,
                    platformSlug: cached.platformSlug,
                    coverUrl: cached.coverUrl,
                    fileSizeBytes: cached.sizeBytes
                )
            } else {
                errorMessage = "Could not load game details."
                return
            }
        }

        await refreshSavesAndStates()
    }

    public func switchVersion(to siblingId: Int64) async {
        guard siblingId != romId else { return }
        romId = siblingId
        selectedNativeSave = .latest
        selectedStreamResume = .latest
        await load()
    }

    public func refreshSavesAndStates() async {
        let origin = container.origin
        guard !origin.isEmpty else { return }

        async let savesTask = RommSyncApi.listSaves(client: container.httpClient, origin: origin, romId: romId)
        async let summaryTask = RommSyncApi.fetchSaveSummary(client: container.httpClient, origin: origin, romId: romId)
        async let statesTask = RommStreamingApi.listPickableStates(client: container.httpClient, origin: origin, romId: romId)

        let (savesRes, summaryRes, statesRes) = await (savesTask, summaryTask, statesTask)
        if case .success(let list) = savesRes {
            serverSaves = list.sorted { ($0.updatedAt ?? .distantPast) > ($1.updatedAt ?? .distantPast) }
        }
        if case .success(let sum) = summaryRes {
            saveSummary = sum
        }
        if case .success(let st) = statesRes {
            streamStates = st
        }
    }

    public func loadCollections() async {
        if case .success(let list) = await LibraryApi.fetchCollections(client: container.httpClient, origin: container.origin) {
            collections = list.filter(\.isWritable)
        }
    }

    public func toggleCollectionMembership(_ collection: CollectionSummary) async {
        let isMember = collection.romIds.contains(romId)
        let res = isMember
            ? await LibraryApi.removeRomFromCollection(client: container.httpClient, origin: container.origin, collectionId: collection.id, romId: romId)
            : await LibraryApi.addRomToCollection(client: container.httpClient, origin: container.origin, collectionId: collection.id, romId: romId)
        if case .success(let updated) = res,
           let idx = collections.firstIndex(where: { $0.id == updated.id }) {
            collections[idx] = updated
        }
    }

    public func createAndAddCollection(name: String) async {
        if case .success(let created) = await LibraryApi.createCollection(client: container.httpClient, origin: container.origin, name: name) {
            if case .success(let updated) = await LibraryApi.addRomToCollection(client: container.httpClient, origin: container.origin, collectionId: created.id, romId: romId) {
                collections.append(updated)
            } else {
                collections.append(created)
            }
        }
    }

    public func toggleSaveFavorite(_ save: ServerSaveInfo) async {
        let ok = await RommSyncApi.setSaveFavorite(client: container.httpClient, origin: container.origin, saveId: save.saveId, isFavorite: !save.isFavorite)
        if ok {
            await refreshSavesAndStates()
        }
    }

    public func downloadOnly() async {
        isWorking = true
        statusMessage = "Downloading ROM…"
        downloadProgress = 0.05
        let res = await container.contentCache.ensureStaged(
            origin: container.origin,
            romId: romId,
            includeHeavyCores: container.enableHeavyInterpreterCores
        ) { [weak self] progress in
            Task { @MainActor in self?.downloadProgress = progress }
        }
        downloadProgress = nil
        isWorking = false
        switch res {
        case .success:
            isCachedLocally = true
            showTransientConfirmation("Downloaded for offline play.")
        case .failure(let err):
            statusMessage = nil
            errorMessage = "Download failed: \(err)"
        }
    }

    public func deleteCachedRom() {
        container.contentCache.deleteCachedRom(romId: romId)
        isCachedLocally = false
        isWorking = false
        showTransientConfirmation("Removed from local cache.")
    }

    private func showTransientConfirmation(_ text: String) {
        statusMessage = text
        Task { [weak self] in
            try? await Task.sleep(nanoseconds: 3_000_000_000)
            guard let self, !self.isWorking, self.statusMessage == text else { return }
            self.statusMessage = nil
        }
    }

    public func prepareAndLaunchNative() async {
        guard let detail, let core = nativeCore else {
            errorMessage = "This system is not supported for native emulation."
            return
        }
        errorMessage = nil
        isWorking = true
        statusMessage = "Preparing BIOS & ROM…"

        // Step 1: BIOS check for PS1 / Sega CD
        if CoreManifest.requiresBios(platformSlug: detail.platformSlug) {
            let biosResult = await container.firmwareRepository.prepareSystemDirectory(origin: container.origin, platformSlug: detail.platformSlug)
            switch biosResult {
            case .ready:
                break
            case .missing:
                isWorking = false
                statusMessage = nil
                missingBiosSystem = .segacd
                return
            case .authExpired:
                isWorking = false
                container.logout()
                return
            case .error(let msg):
                isWorking = false
                statusMessage = nil
                errorMessage = msg
                return
            }
        }

        // Step 2: Stage ROM
        downloadProgress = 0.05
        let stageResult = await container.contentCache.ensureStaged(
            origin: container.origin,
            romId: romId,
            includeHeavyCores: container.enableHeavyInterpreterCores
        ) { [weak self] progress in
            Task { @MainActor in self?.downloadProgress = progress }
        }
        downloadProgress = nil
        let stagedRom: StagedRom
        switch stageResult {
        case .success(let s):
            stagedRom = s
            isCachedLocally = true
        case .failure(let err):
            isWorking = false
            statusMessage = nil
            errorMessage = "Failed to stage ROM: \(err)"
            return
        }

        // Step 3: Save sync negotiation
        statusMessage = "Syncing cloud saves…"
        let saveOutcome = await container.saveSyncCoordinator.prepareSaveForLaunch(
            origin: container.origin,
            romId: romId,
            romTitle: detail.title,
            coreId: core.coreId,
            choice: selectedNativeSave
        )
        isWorking = false
        statusMessage = nil

        switch saveOutcome {
        case .ready(let saveURL, let slot, _), .offlineFallback(let saveURL, let slot):
            pendingNativeLaunch = NativeLaunchRequest(
                stagedRom: stagedRom,
                saveURL: saveURL,
                saveSlot: slot,
                systemDirectory: container.storage.paths.systemDirectory
            )
        case .conflict(let conflict):
            activeConflict = conflict
        case .authExpired:
            container.logout()
        }
    }

    public func resolveConflict(choice: ConflictResolutionChoice) async {
        guard let conflict = activeConflict, let core = nativeCore else { return }
        activeConflict = nil
        isWorking = true
        statusMessage = "Resolving save conflict…"
        let outcome = await container.saveSyncCoordinator.resolveConflict(
            origin: container.origin,
            conflict: conflict,
            coreId: core.coreId,
            choice: choice
        )
        isWorking = false
        statusMessage = nil

        if case .ready(let saveURL, let slot, _) = outcome,
           let cached = container.contentCache.cachedRom(romId: romId) {
            let staged = StagedRom(
                romId: cached.romId,
                entryURL: URL(fileURLWithPath: cached.entryPath),
                directoryURL: URL(fileURLWithPath: cached.directoryPath),
                core: core,
                title: cached.title,
                platformSlug: cached.platformSlug,
                platformDisplayName: cached.platformDisplayName,
                coverUrl: cached.coverUrl,
                sizeBytes: cached.sizeBytes
            )
            pendingNativeLaunch = NativeLaunchRequest(
                stagedRom: staged,
                saveURL: saveURL,
                saveSlot: slot,
                systemDirectory: container.storage.paths.systemDirectory
            )
        }
    }

    public func launchStream(multiplayer: Bool = false) {
        guard let detail, let cfg = streamingContainer else { return }
        pendingStreamLaunch = StreamLaunchRequest(
            romId: detail.id,
            romTitle: detail.title,
            platform: cfg.platform,
            containerConfig: cfg,
            resumeChoice: selectedStreamResume,
            multiplayer: multiplayer,
            joinContainer: nil,
            joinedHostUrl: nil
        )
    }
}

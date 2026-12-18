import Foundation

@MainActor
public final class HomeViewModel: ObservableObject {
    @Published public var continuePlaying: [LibraryRom] = []
    @Published public var recentlyAdded: [LibraryRom] = []
    @Published public var favorites: [LibraryRom] = []
    @Published public var joinableSessions: [JoinableStreamSession] = []
    @Published public var platforms: [PlatformSummary] = []
    @Published public var isLoading: Bool = false
    @Published public var errorMessage: String?

    private let container: AppContainer

    public init(container: AppContainer) {
        self.container = container
    }

    public func load() async {
        let origin = container.origin
        guard !origin.isEmpty else { return }
        isLoading = true
        errorMessage = nil
        defer { isLoading = false }

        await container.refreshStreamingConfig()

        async let cpTask = LibraryApi.fetchRoms(client: container.httpClient, origin: origin, query: .continuePlaying, limit: 20)
        async let recentTask = LibraryApi.fetchRoms(client: container.httpClient, origin: origin, query: .recentlyAdded, limit: 20)
        async let favTask = LibraryApi.fetchRoms(client: container.httpClient, origin: origin, query: .favorites, limit: 20)
        async let platTask = LibraryApi.fetchPlatforms(client: container.httpClient, origin: origin)
        async let joinTask = RommStreamingApi.fetchJoinableSessions(client: container.httpClient, origin: origin)

        let (cpRes, recentRes, favRes, platRes, joinRes) = await (cpTask, recentTask, favTask, platTask, joinTask)

        var anySuccess = false
        var authExpired = false

        if case .success(let page) = cpRes {
            continuePlaying = filterVisible(page.roms)
            anySuccess = true
        } else if case .failure(.authExpired) = cpRes { authExpired = true }

        if case .success(let page) = recentRes {
            recentlyAdded = filterVisible(page.roms)
            anySuccess = true
        } else if case .failure(.authExpired) = recentRes { authExpired = true }

        if case .success(let page) = favRes {
            favorites = filterVisible(page.roms)
            anySuccess = true
        }

        if case .success(let list) = platRes {
            platforms = list.filter { $0.romCount > 0 && container.isPlatformVisible($0.slug) }
            anySuccess = true
        } else if case .failure(.authExpired) = platRes { authExpired = true }

        if case .success(let sessions) = joinRes {
            joinableSessions = sessions
        }

        if Task.isCancelled { return }

        if authExpired {
            container.logout()
        } else if !anySuccess {
            errorMessage = "Could not load library from server. Pull to refresh or browse Downloaded Games."
        }
    }

    private func filterVisible(_ roms: [LibraryRom]) -> [LibraryRom] {
        var seen = Set<Int64>()
        return roms.filter { rom in
            seen.insert(rom.id).inserted && container.isPlatformVisible(rom.platformSlug)
        }
    }
}

@MainActor
public final class PlatformsViewModel: ObservableObject {
    @Published public var platforms: [PlatformSummary] = []
    @Published public var isLoading: Bool = false
    @Published public var errorMessage: String?

    private let container: AppContainer

    public init(container: AppContainer) {
        self.container = container
    }

    public func load() async {
        let origin = container.origin
        guard !origin.isEmpty else { return }
        isLoading = true
        errorMessage = nil
        defer { isLoading = false }

        switch await LibraryApi.fetchPlatforms(client: container.httpClient, origin: origin) {
        case .success(let list):
            platforms = list
                .filter { $0.romCount > 0 && container.isPlatformVisible($0.slug) }
                .sorted { $0.displayName.localizedCaseInsensitiveCompare($1.displayName) == .orderedAscending }
        case .failure(.authExpired):
            container.logout()
        case .failure:
            errorMessage = "Failed to load platforms."
        }
    }
}

@MainActor
public final class CollectionsViewModel: ObservableObject {
    @Published public var collections: [CollectionSummary] = []
    @Published public var isLoading: Bool = false
    @Published public var errorMessage: String?

    private let container: AppContainer

    public init(container: AppContainer) {
        self.container = container
    }

    public func load() async {
        let origin = container.origin
        guard !origin.isEmpty else { return }
        isLoading = true
        errorMessage = nil
        defer { isLoading = false }

        switch await LibraryApi.fetchCollections(client: container.httpClient, origin: origin) {
        case .success(let list):
            collections = list.sorted { $0.name.localizedCaseInsensitiveCompare($1.name) == .orderedAscending }
        case .failure(.authExpired):
            container.logout()
        case .failure:
            errorMessage = "Failed to load collections."
        }
    }

    public func createCollection(name: String, isFavorite: Bool = false) async -> CollectionSummary? {
        let trimmed = name.trimmingCharacters(in: .whitespacesAndNewlines)
        guard !trimmed.isEmpty else { return nil }
        switch await LibraryApi.createCollection(client: container.httpClient, origin: container.origin, name: trimmed, isFavorite: isFavorite) {
        case .success(let created):
            collections.append(created)
            collections.sort { $0.name.localizedCaseInsensitiveCompare($1.name) == .orderedAscending }
            return created
        case .failure:
            errorMessage = "Failed to create collection."
            return nil
        }
    }
}

@MainActor
public final class RomGridViewModel: ObservableObject {
    public let title: String
    public let query: RomQuery

    @Published public var roms: [LibraryRom] = []
    @Published public var total: Int = 0
    @Published public var isLoading: Bool = false
    @Published public var isLoadingMore: Bool = false
    @Published public var errorMessage: String?

    private let container: AppContainer
    private let pageSize = 40
    private var nextOffset = 0
    private var hasMore: Bool { nextOffset < total }

    public init(container: AppContainer, title: String, query: RomQuery) {
        self.container = container
        self.title = title
        self.query = query
    }

    public func loadInitial() async {
        nextOffset = 0
        roms = []
        total = 0
        errorMessage = nil
        isLoading = true
        defer { isLoading = false }
        await fetchPage(offset: 0, append: false)
    }

    public func loadMoreIfNeeded(currentItem: LibraryRom) async {
        guard !isLoading, !isLoadingMore, hasMore else { return }
        guard let idx = roms.firstIndex(where: { $0.id == currentItem.id }), idx >= roms.count - 8 else { return }
        isLoadingMore = true
        defer { isLoadingMore = false }
        await fetchPage(offset: nextOffset, append: true)
    }

    private func fetchPage(offset: Int, append: Bool) async {
        switch await LibraryApi.fetchRoms(client: container.httpClient, origin: container.origin, query: query, limit: pageSize, offset: offset) {
        case .success(let page):
            total = page.total
            nextOffset = offset + page.roms.count
            let filtered = page.roms.filter { container.isPlatformVisible($0.platformSlug) }
            if append {
                let existing = Set(roms.map(\.id))
                roms.append(contentsOf: filtered.filter { !existing.contains($0.id) })
            } else {
                roms = filtered
            }
        case .failure(.authExpired):
            container.logout()
        case .failure:
            errorMessage = "Could not load games."
        }
    }
}

@MainActor
public final class SearchViewModel: ObservableObject {
    @Published public var queryText: String = ""
    @Published public var results: [LibraryRom] = []
    @Published public var isSearching: Bool = false
    @Published public var hasSearched: Bool = false
    @Published public var errorMessage: String?

    private let container: AppContainer
    private var searchTask: Task<Void, Never>?

    public init(container: AppContainer) {
        self.container = container
    }

    public func submitSearch() {
        searchTask?.cancel()
        let term = queryText.trimmingCharacters(in: .whitespacesAndNewlines)
        guard !term.isEmpty else {
            results = []
            hasSearched = false
            return
        }
        searchTask = Task { [weak self] in
            guard let self else { return }
            try? await Task.sleep(nanoseconds: 250_000_000)
            if Task.isCancelled { return }
            await performSearch(term: term)
        }
    }

    public func performSearch(term: String) async {
        isSearching = true
        errorMessage = nil
        defer {
            isSearching = false
            hasSearched = true
        }
        switch await LibraryApi.fetchRoms(client: container.httpClient, origin: container.origin, query: .search(term), limit: 50, offset: 0) {
        case .success(let page):
            results = page.roms.filter { container.isPlatformVisible($0.platformSlug) }
        case .failure(.authExpired):
            container.logout()
        case .failure:
            errorMessage = "Search failed. Check your connection."
        }
    }
}

@MainActor
public final class DownloadedGamesViewModel: ObservableObject {
    @Published public var cachedRoms: [CachedRomRecord] = []
    @Published public var totalCacheBytes: Int64 = 0

    private let container: AppContainer

    public init(container: AppContainer) {
        self.container = container
        reload()
    }

    public func reload() {
        cachedRoms = container.contentCache.allCachedRoms()
        totalCacheBytes = container.contentCache.totalCacheSizeBytes()
    }

    public func deleteRom(romId: Int64) {
        container.contentCache.deleteCachedRom(romId: romId)
        reload()
    }

    public func clearAllCache() {
        container.contentCache.clearAllCachedRoms()
        reload()
    }

    public var formattedTotalSize: String {
        ByteCountFormatter.string(fromByteCount: totalCacheBytes, countStyle: .file)
    }
}

import SwiftUI
import RomMulusCore

struct TvPlatformsView: View {
    @StateObject private var vm: PlatformsViewModel
    @EnvironmentObject private var container: AppContainer
    @Environment(\.rommPalette) private var palette

    private let columns = [GridItem(.adaptive(minimum: 260, maximum: 320), spacing: 36, alignment: .top)]

    init(container: AppContainer) {
        _vm = StateObject(wrappedValue: PlatformsViewModel(container: container))
    }

    var body: some View {
        ZStack {
            palette.backgroundGradient.ignoresSafeArea()
            ScrollView {
                if vm.isLoading && vm.platforms.isEmpty {
                    ProgressView("Loading platforms…").padding(.top, 120)
                } else {
                    LazyVGrid(columns: columns, spacing: 36) {
                        ForEach(vm.platforms) { platform in
                            NavigationLink {
                                TvRomGridView(container: container, title: platform.displayName, query: .byPlatform(platform.id))
                            } label: {
                                VStack(spacing: 12) {
                                    RommAsyncImage(urlCandidates: platform.iconUrlCandidates + [platform.logoUrl].compactMap { $0 }, contentMode: .fit) {
                                        Image(systemName: "gamecontroller.fill")
                                            .font(.system(size: 52))
                                            .foregroundStyle(palette.romm300)
                                    }
                                    .frame(width: 84, height: 84)
                                    Text(platform.displayName)
                                        .font(.headline)
                                        .foregroundStyle(palette.textPrimary)
                                        .lineLimit(2)
                                        .multilineTextAlignment(.center)
                                        .frame(height: 62, alignment: .center)
                                    Text("\(platform.romCount) games")
                                        .font(.caption)
                                        .foregroundStyle(palette.textSecondary)
                                }
                                .frame(maxWidth: .infinity, minHeight: 230, maxHeight: 230)
                                .padding(20)
                                .background(palette.cardSurface)
                            }
                            .buttonStyle(.card)
                        }
                    }
                    .padding(60)
                }
            }
        }
        .task {
            if vm.platforms.isEmpty { await vm.load() }
        }
    }
}

struct TvCollectionsView: View {
    @StateObject private var vm: CollectionsViewModel
    @EnvironmentObject private var container: AppContainer
    @Environment(\.rommPalette) private var palette

    private let columns = [GridItem(.adaptive(minimum: 240, maximum: 300), spacing: 36, alignment: .top)]

    init(container: AppContainer) {
        _vm = StateObject(wrappedValue: CollectionsViewModel(container: container))
    }

    var body: some View {
        ZStack {
            palette.backgroundGradient.ignoresSafeArea()
            ScrollView {
                if vm.isLoading && vm.collections.isEmpty {
                    ProgressView("Loading collections…").padding(.top, 120)
                } else if vm.collections.isEmpty {
                    Text(vm.errorMessage ?? "No collections yet.")
                        .foregroundStyle(palette.textSecondary)
                        .padding(.top, 120)
                } else {
                    LazyVGrid(columns: columns, spacing: 36) {
                        ForEach(vm.collections) { col in
                            NavigationLink {
                                TvRomGridView(container: container, title: col.name, query: .byCollection(col.id))
                            } label: {
                                TvGameCardView(title: col.name, subtitle: "\(col.romCount) games", coverUrl: col.coverUrl)
                            }
                            .buttonStyle(.card)
                        }
                    }
                    .padding(60)
                }
            }
        }
        .task {
            if vm.collections.isEmpty { await vm.load() }
        }
    }
}

struct TvRomGridView: View {
    @StateObject private var vm: RomGridViewModel
    @EnvironmentObject private var container: AppContainer
    @Environment(\.rommPalette) private var palette
    @State private var selectionMode = false
    @State private var selectedIds: Set<Int64> = []

    private let columns = [GridItem(.adaptive(minimum: 230, maximum: 280), spacing: 36, alignment: .top)]

    init(container: AppContainer, title: String, query: RomQuery) {
        _vm = StateObject(wrappedValue: RomGridViewModel(container: container, title: title, query: query))
    }

    private func isRomDownloadable(_ rom: LibraryRom) -> Bool {
        !container.isOfflineMode &&
            CoreManifest.isNativelySupported(platformSlug: rom.platformSlug) &&
            container.contentCache.cachedRom(romId: rom.id) == nil &&
            !container.downloadQueue.isQueuedOrDownloading(rom.id)
    }

    private func toggleSelection(_ rom: LibraryRom) {
        guard isRomDownloadable(rom) else { return }
        if selectedIds.contains(rom.id) {
            selectedIds.remove(rom.id)
        } else {
            selectedIds.insert(rom.id)
        }
    }

    private func enqueueSelected() {
        let requests = vm.roms
            .filter { selectedIds.contains($0.id) && isRomDownloadable($0) }
            .map { RomDownloadRequest(rom: $0) }
        if !requests.isEmpty {
            container.downloadQueue.enqueueAll(requests)
        }
        selectionMode = false
        selectedIds.removeAll()
    }

    var body: some View {
        ZStack {
            palette.backgroundGradient.ignoresSafeArea()
            ScrollView {
                VStack(alignment: .leading, spacing: 24) {
                    HStack(spacing: 20) {
                        VStack(alignment: .leading, spacing: 6) {
                            Text(selectionMode ? "\(vm.title) · Selection Mode" : vm.title)
                                .font(.title2.bold())
                                .foregroundStyle(palette.textPrimary)
                            if selectionMode {
                                Text("Press Select on games to toggle · \(selectedIds.count) selected")
                                    .font(.callout)
                                    .foregroundStyle(palette.romm200)
                            }
                        }
                        Spacer()
                        if selectionMode {
                            Button {
                                enqueueSelected()
                            } label: {
                                Label("Download Selected (\(selectedIds.count))", systemImage: "arrow.down.circle.fill")
                            }
                            .buttonStyle(TvActionButtonStyle(variant: .primary))
                            .disabled(selectedIds.isEmpty)

                            Button {
                                selectionMode = false
                                selectedIds.removeAll()
                            } label: {
                                Text("Done")
                            }
                            .buttonStyle(TvActionButtonStyle(variant: .secondary))
                        } else if vm.roms.contains(where: isRomDownloadable) {
                            Button {
                                selectionMode = true
                                selectedIds.removeAll()
                            } label: {
                                Label("Select Games", systemImage: "checkmark.circle")
                            }
                            .buttonStyle(TvActionButtonStyle(variant: .secondary))
                        }
                    }
                    .padding(.horizontal, 60)

                    if vm.isLoading && vm.roms.isEmpty {
                        ProgressView("Loading games…").frame(maxWidth: .infinity).padding(.top, 100)
                    } else {
                        LazyVGrid(columns: columns, spacing: 36) {
                            ForEach(vm.roms) { rom in
                                let isNative = CoreManifest.isNativelySupported(platformSlug: rom.platformSlug)
                                let isDownloaded = container.contentCache.cachedRom(romId: rom.id) != nil
                                let queueStatus = container.downloadQueue.status(for: rom.id)
                                let selectable = isRomDownloadable(rom)
                                if selectionMode {
                                    Button {
                                        toggleSelection(rom)
                                    } label: {
                                        TvGameCardView(
                                            rom: rom,
                                            isDownloaded: isDownloaded,
                                            isStreamOnly: !isNative && container.streamingConfig.container(forPlatform: rom.platformSlug) != nil,
                                            downloadStatus: queueStatus,
                                            selectionMode: true,
                                            isSelected: selectedIds.contains(rom.id),
                                            isSelectable: selectable
                                        )
                                    }
                                    .buttonStyle(.card)
                                    .onAppear {
                                        Task { await vm.loadMoreIfNeeded(currentItem: rom) }
                                    }
                                } else {
                                    NavigationLink {
                                        TvGameDetailView(container: container, romId: rom.id)
                                    } label: {
                                        TvGameCardView(
                                            rom: rom,
                                            isDownloaded: isDownloaded,
                                            isStreamOnly: !isNative && container.streamingConfig.container(forPlatform: rom.platformSlug) != nil,
                                            downloadStatus: queueStatus
                                        )
                                    }
                                    .buttonStyle(.card)
                                    .onAppear {
                                        Task { await vm.loadMoreIfNeeded(currentItem: rom) }
                                    }
                                }
                            }
                        }
                        .padding(.horizontal, 60)
                    }
                }
                .padding(.vertical, 40)
            }
        }
        .task {
            if vm.roms.isEmpty { await vm.loadInitial() }
        }
    }
}

struct TvSearchView: View {
    @StateObject private var vm: SearchViewModel
    @EnvironmentObject private var container: AppContainer
    @Environment(\.rommPalette) private var palette

    private let columns = [GridItem(.adaptive(minimum: 230, maximum: 280), spacing: 36, alignment: .top)]

    init(container: AppContainer) {
        _vm = StateObject(wrappedValue: SearchViewModel(container: container))
    }

    var body: some View {
        ZStack {
            palette.backgroundGradient.ignoresSafeArea()
            ScrollView {
                if vm.isSearching {
                    ProgressView("Searching…").padding(.top, 100)
                } else if vm.results.isEmpty {
                    Text(vm.hasSearched ? "No matching games found." : "Search your RomM library by title.")
                        .foregroundStyle(palette.textSecondary)
                        .padding(.top, 100)
                } else {
                    LazyVGrid(columns: columns, spacing: 36) {
                        ForEach(vm.results) { rom in
                            NavigationLink {
                                TvGameDetailView(container: container, romId: rom.id)
                            } label: {
                                let isNative = CoreManifest.isNativelySupported(platformSlug: rom.platformSlug)
                                TvGameCardView(
                                    rom: rom,
                                    isDownloaded: container.contentCache.cachedRom(romId: rom.id) != nil,
                                    isStreamOnly: !isNative && container.streamingConfig.container(forPlatform: rom.platformSlug) != nil,
                                    downloadStatus: container.downloadQueue.status(for: rom.id)
                                )
                            }
                            .buttonStyle(.card)
                        }
                    }
                    .padding(60)
                }
            }
        }
        .searchable(text: $vm.queryText, prompt: "Search games…")
        .onChange(of: vm.queryText) { _ in vm.submitSearch() }
    }
}

struct TvDownloadedGamesView: View {
    @StateObject private var vm: DownloadedGamesViewModel
    @EnvironmentObject private var container: AppContainer
    @Environment(\.rommPalette) private var palette
    @State private var showClearConfirmation = false

    private let columns = [GridItem(.adaptive(minimum: 230, maximum: 280), spacing: 36, alignment: .top)]

    init(container: AppContainer) {
        _vm = StateObject(wrappedValue: DownloadedGamesViewModel(container: container))
    }

    var body: some View {
        ZStack {
            palette.backgroundGradient.ignoresSafeArea()
            ScrollView {
                VStack(alignment: .leading, spacing: 30) {
                    HStack {
                        VStack(alignment: .leading, spacing: 6) {
                            Text("Downloaded Games")
                                .font(.title2.bold())
                                .foregroundStyle(palette.textPrimary)
                            Text("\(vm.cachedRoms.count) cached · \(vm.formattedTotalSize) (saves & BIOS preserved)")
                                .font(.callout)
                                .foregroundStyle(palette.textSecondary)
                        }
                        Spacer()
                        if !vm.cachedRoms.isEmpty {
                            Button(role: .destructive) { showClearConfirmation = true } label: {
                                Label("Clear Cache", systemImage: "trash")
                            }
                            .buttonStyle(.bordered)
                        }
                    }
                    .padding(.horizontal, 60)

                    if !container.downloadQueue.items.isEmpty {
                        tvActiveDownloadsPanel
                            .padding(.horizontal, 60)
                    }

                    if vm.cachedRoms.isEmpty && container.downloadQueue.items.isEmpty {
                        Text("No cached ROMs yet. Open any game and choose Play or Download, or use Select Games in any console grid.")
                            .foregroundStyle(palette.textSecondary)
                            .padding(.horizontal, 60)
                            .padding(.top, 60)
                    } else if !vm.cachedRoms.isEmpty {
                        LazyVGrid(columns: columns, spacing: 36) {
                            ForEach(vm.cachedRoms) { item in
                                NavigationLink {
                                    TvGameDetailView(container: container, romId: item.romId)
                                } label: {
                                    TvGameCardView(
                                        title: item.title,
                                        subtitle: "\(item.platformDisplayName) · \(ByteCountFormatter.string(fromByteCount: item.sizeBytes, countStyle: .file))",
                                        coverUrl: item.coverUrl,
                                        isDownloaded: true
                                    )
                                }
                                .buttonStyle(.card)
                            }
                        }
                        .padding(.horizontal, 60)
                    }
                }
                .padding(.vertical, 40)
            }
        }
        .onAppear { vm.reload() }
        .onChange(of: container.downloadQueue.completedVersion) { _ in
            vm.reload()
        }
        .alert("Clear ROM Cache?", isPresented: $showClearConfirmation) {
            Button("Clear Cache", role: .destructive) { vm.clearAllCache() }
            Button("Cancel", role: .cancel) {}
        } message: {
            Text("Removes all cached ROM files (\(vm.formattedTotalSize)). Cloud & local saves and BIOS files are preserved.")
        }
    }

    private var tvActiveDownloadsPanel: some View {
        VStack(alignment: .leading, spacing: 18) {
            HStack {
                let active = container.downloadQueue.activeCount
                Text(active > 0 ? "Active Downloads (\(active))" : "Download Issues (\(container.downloadQueue.items.count))")
                    .font(.headline)
                    .foregroundStyle(palette.romm200)
                Spacer()
                if active > 0 {
                    Button(role: .destructive) {
                        container.downloadQueue.cancelAll()
                    } label: {
                        Text("Cancel All")
                    }
                    .buttonStyle(TvActionButtonStyle(variant: .destructive))
                }
            }

            ForEach(container.downloadQueue.items) { item in
                VStack(alignment: .leading, spacing: 10) {
                    HStack(spacing: 16) {
                        VStack(alignment: .leading, spacing: 4) {
                            Text(item.request.title)
                                .font(.callout.weight(.semibold))
                                .foregroundStyle(palette.textPrimary)
                            switch item.status {
                            case .queued:
                                Text("\(item.request.platformDisplayName) · Queued")
                                    .font(.caption)
                                    .foregroundStyle(palette.textSecondary)
                            case .downloading(let progress):
                                Text("\(item.request.platformDisplayName) · \(Int((min(max(progress, 0), 1) * 100).rounded()))%")
                                    .font(.caption)
                                    .foregroundStyle(palette.romm300)
                            case .failed(let message):
                                Text("Failed: \(message)")
                                    .font(.caption)
                                    .foregroundStyle(.red)
                            }
                        }
                        Spacer()
                        if case .failed = item.status {
                            Button("Retry") {
                                container.downloadQueue.enqueue(item.request)
                            }
                            .buttonStyle(TvActionButtonStyle(variant: .secondary))
                        }
                        Button {
                            container.downloadQueue.cancel(item.request.romId)
                        } label: {
                            Text(item.status == .queued ? "Remove" : "Cancel")
                        }
                        .buttonStyle(TvActionButtonStyle(variant: .secondary))
                    }
                    if case .downloading(let progress) = item.status {
                        ProgressView(value: min(max(progress, 0.0), 1.0))
                            .tint(palette.romm400)
                    }
                }
            }
        }
        .padding(24)
        .background(palette.cardSurface)
        .overlay(RoundedRectangle(cornerRadius: 18).stroke(palette.romm500.opacity(0.6), lineWidth: 1.5))
        .clipShape(RoundedRectangle(cornerRadius: 18))
    }
}

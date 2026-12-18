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

    private let columns = [GridItem(.adaptive(minimum: 230, maximum: 280), spacing: 36, alignment: .top)]

    init(container: AppContainer, title: String, query: RomQuery) {
        _vm = StateObject(wrappedValue: RomGridViewModel(container: container, title: title, query: query))
    }

    var body: some View {
        ZStack {
            palette.backgroundGradient.ignoresSafeArea()
            ScrollView {
                VStack(alignment: .leading, spacing: 24) {
                    Text(vm.title)
                        .font(.title2.bold())
                        .foregroundStyle(palette.textPrimary)
                        .padding(.horizontal, 60)

                    if vm.isLoading && vm.roms.isEmpty {
                        ProgressView("Loading games…").frame(maxWidth: .infinity).padding(.top, 100)
                    } else {
                        LazyVGrid(columns: columns, spacing: 36) {
                            ForEach(vm.roms) { rom in
                                NavigationLink {
                                    TvGameDetailView(container: container, romId: rom.id)
                                } label: {
                                    let isNative = CoreManifest.isNativelySupported(platformSlug: rom.platformSlug)
                                    TvGameCardView(
                                        rom: rom,
                                        isDownloaded: container.contentCache.cachedRom(romId: rom.id) != nil,
                                        isStreamOnly: !isNative && container.streamingConfig.container(forPlatform: rom.platformSlug) != nil
                                    )
                                }
                                .buttonStyle(.card)
                                .onAppear {
                                    Task { await vm.loadMoreIfNeeded(currentItem: rom) }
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
                                    isStreamOnly: !isNative && container.streamingConfig.container(forPlatform: rom.platformSlug) != nil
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

                    if vm.cachedRoms.isEmpty {
                        Text("No cached ROMs yet. Open any game and choose Play or Download.")
                            .foregroundStyle(palette.textSecondary)
                            .padding(.horizontal, 60)
                            .padding(.top, 60)
                    } else {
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
        .alert("Clear ROM Cache?", isPresented: $showClearConfirmation) {
            Button("Clear Cache", role: .destructive) { vm.clearAllCache() }
            Button("Cancel", role: .cancel) {}
        } message: {
            Text("Removes all cached ROM files (\(vm.formattedTotalSize)). Cloud & local saves and BIOS files are preserved.")
        }
    }
}

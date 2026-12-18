import SwiftUI
import RomMulusCore

struct HomeView: View {
    @StateObject private var vm: HomeViewModel
    @EnvironmentObject private var container: AppContainer
    @EnvironmentObject private var gamepadNavigator: AppGamepadNavigator
    @Environment(\.rommPalette) private var palette
    let onJoinSession: (JoinableStreamSession) -> Void
    let onNavigate: (AppNavRoute) -> Void

    private let screenId = "tab.\(AppTab.home.rawValue)"

    init(
        container: AppContainer,
        onJoinSession: @escaping (JoinableStreamSession) -> Void,
        onNavigate: @escaping (AppNavRoute) -> Void = { _ in }
    ) {
        _vm = StateObject(wrappedValue: HomeViewModel(container: container))
        self.onJoinSession = onJoinSession
        self.onNavigate = onNavigate
    }

    var body: some View {
        ZStack {
            palette.backgroundGradient.ignoresSafeArea()
            ScrollViewReader { proxy in
                ScrollView {
                    VStack(alignment: .leading, spacing: 24) {
                        if container.isOfflineMode {
                            offlineBanner
                        }
                        if let error = vm.errorMessage {
                            errorBanner(error)
                        }

                        if !vm.joinableSessions.isEmpty {
                            liveMultiplayerShelf
                                .id("shelf-live")
                        }
                        if !vm.continuePlaying.isEmpty {
                            romShelf(title: "Continue Playing", shelfKey: "continue", roms: vm.continuePlaying)
                                .id("shelf-continue")
                        }
                        if !vm.recentlyAdded.isEmpty {
                            romShelf(title: "Recently Added", shelfKey: "recent", roms: vm.recentlyAdded)
                                .id("shelf-recent")
                        }
                        if !vm.favorites.isEmpty {
                            romShelf(title: "Favorites", shelfKey: "fav", roms: vm.favorites)
                                .id("shelf-fav")
                        }
                        if !vm.platforms.isEmpty {
                            platformsQuickShelf
                                .id("shelf-platforms")
                        }

                        if vm.isLoading && vm.recentlyAdded.isEmpty && vm.continuePlaying.isEmpty {
                            HStack {
                                Spacer()
                                ProgressView("Loading library…")
                                    .tint(palette.romm400)
                                    .foregroundStyle(palette.textSecondary)
                                Spacer()
                            }
                            .padding(.vertical, 60)
                        }
                    }
                    .padding(.vertical, 16)
                }
                .refreshable {
                    // Run in an unstructured task so SwiftUI scroll bounce cannot cancel mid-flight requests.
                    await Task { await vm.load() }.value
                }
                .onChange(of: gamepadNavigator.focusedId) { targetId in
                    guard gamepadNavigator.isActive,
                          gamepadNavigator.activeScreenId == screenId,
                          let targetId else { return }
                    let shelfId: String?
                    if targetId.hasPrefix("join-") { shelfId = "shelf-live" }
                    else if targetId.hasPrefix("continue-") { shelfId = "shelf-continue" }
                    else if targetId.hasPrefix("recent-") { shelfId = "shelf-recent" }
                    else if targetId.hasPrefix("fav-") { shelfId = "shelf-fav" }
                    else if targetId.hasPrefix("home-plat-") { shelfId = "shelf-platforms" }
                    else { shelfId = nil }
                    if let shelfId {
                        withAnimation(.easeOut(duration: 0.12)) {
                            proxy.scrollTo(shelfId, anchor: .center)
                        }
                    }
                }
            }
        }
        .navigationTitle("RomMulus")
        .task {
            if vm.recentlyAdded.isEmpty && vm.continuePlaying.isEmpty {
                await vm.load()
            }
        }
        .onChange(of: container.libraryRefreshToken) { _ in
            Task { await vm.load() }
        }
        .onChange(of: container.showStreamableGames) { _ in
            Task { await vm.load() }
        }
        .onChange(of: container.enableHeavyInterpreterCores) { _ in
            Task { await vm.load() }
        }
    }

    private var offlineBanner: some View {
        HStack(spacing: 10) {
            Image(systemName: "wifi.slash")
                .foregroundStyle(.orange)
            Text("Offline mode — browse your Downloaded Games to play cached titles.")
                .font(.caption)
                .foregroundStyle(palette.textPrimary)
        }
        .padding(12)
        .frame(maxWidth: .infinity, alignment: .leading)
        .background(Color.orange.opacity(0.16))
        .clipShape(RoundedRectangle(cornerRadius: 12))
        .padding(.horizontal)
    }

    private func errorBanner(_ message: String) -> some View {
        HStack(spacing: 10) {
            Image(systemName: "exclamationmark.triangle.fill")
                .foregroundStyle(.orange)
            Text(message)
                .font(.caption)
                .foregroundStyle(palette.textPrimary)
        }
        .padding(12)
        .frame(maxWidth: .infinity, alignment: .leading)
        .background(palette.cardSurface)
        .clipShape(RoundedRectangle(cornerRadius: 12))
        .padding(.horizontal)
    }

    private var liveMultiplayerShelf: some View {
        VStack(alignment: .leading, spacing: 10) {
            HStack(spacing: 8) {
                Circle().fill(Color.green).frame(width: 9, height: 9)
                Text("Live Multiplayer")
                    .font(.title3.bold())
                    .foregroundStyle(palette.textPrimary)
            }
            .padding(.horizontal)

            ScrollViewReader { hProxy in
                ScrollView(.horizontal, showsIndicators: false) {
                    HStack(spacing: 14) {
                        ForEach(vm.joinableSessions) { session in
                            Button {
                                onJoinSession(session)
                            } label: {
                                VStack(alignment: .leading, spacing: 6) {
                                    GameCardView(
                                        title: session.romName ?? session.label ?? session.platform.uppercased(),
                                        subtitle: "Host: \(session.hostUsername ?? "Player") · \(session.platformDisplayName ?? session.platform.uppercased())",
                                        coverUrl: session.coverUrl,
                                        isDownloaded: false,
                                        isStreamOnly: true
                                    )
                                    Label("Join Session", systemImage: "person.2.fill")
                                        .font(.caption2.weight(.bold))
                                        .foregroundStyle(.white)
                                        .padding(.horizontal, 10)
                                        .padding(.vertical, 5)
                                        .background(Color.green.opacity(0.85))
                                        .clipShape(Capsule())
                                }
                                .frame(width: 148)
                            }
                            .buttonStyle(.plain)
                            .gamepadFocusable(id: "join-\(session.id)", screenId: screenId) {
                                onJoinSession(session)
                            }
                        }
                    }
                    .padding(.horizontal)
                    .padding(.vertical, 10)
                }
                .onAppear {
                    gamepadNavigator.registerScrollHandler(screenId: screenId, key: "shelf-live") { targetId in
                        guard targetId.hasPrefix("join-") else { return }
                        withAnimation(.easeOut(duration: 0.18)) { hProxy.scrollTo(targetId, anchor: .center) }
                    }
                }
            }
        }
    }

    private func romShelf(title: String, shelfKey: String, roms: [LibraryRom]) -> some View {
        VStack(alignment: .leading, spacing: 4) {
            Text(title)
                .font(.title3.bold())
                .foregroundStyle(palette.textPrimary)
                .padding(.horizontal)

            ScrollViewReader { hProxy in
                ScrollView(.horizontal, showsIndicators: false) {
                    HStack(alignment: .top, spacing: 14) {
                        ForEach(roms) { rom in
                            Button {
                                onNavigate(.gameDetail(romId: rom.id))
                            } label: {
                                let isNative = CoreManifest.isNativelySupported(
                                    platformSlug: rom.platformSlug,
                                    includeHeavyInterpreterCores: container.enableHeavyInterpreterCores
                                )
                                GameCardView(
                                    rom: rom,
                                    isDownloaded: container.contentCache.cachedRom(romId: rom.id) != nil,
                                    isStreamOnly: !isNative && container.streamingConfig.container(forPlatform: rom.platformSlug) != nil
                                )
                                .frame(width: 132)
                            }
                            .buttonStyle(.plain)
                            .gamepadFocusable(id: "\(shelfKey)-\(rom.id)", screenId: screenId) {
                                onNavigate(.gameDetail(romId: rom.id))
                            }
                        }
                    }
                    .padding(.horizontal)
                    .padding(.vertical, 10)
                }
                .onAppear {
                    gamepadNavigator.registerScrollHandler(screenId: screenId, key: "shelf-\(shelfKey)") { targetId in
                        guard targetId.hasPrefix("\(shelfKey)-") else { return }
                        withAnimation(.easeOut(duration: 0.18)) { hProxy.scrollTo(targetId, anchor: .center) }
                    }
                }
            }
        }
    }

    private var platformsQuickShelf: some View {
        VStack(alignment: .leading, spacing: 4) {
            Text("Platforms")
                .font(.title3.bold())
                .foregroundStyle(palette.textPrimary)
                .padding(.horizontal)

            ScrollViewReader { hProxy in
                ScrollView(.horizontal, showsIndicators: false) {
                    HStack(spacing: 12) {
                        ForEach(vm.platforms) { platform in
                            Button {
                                onNavigate(.romGridPlatform(platformId: platform.id, title: platform.displayName))
                            } label: {
                                VStack(spacing: 8) {
                                    RommAsyncImage(urlCandidates: platform.iconUrlCandidates + [platform.logoUrl].compactMap { $0 }, contentMode: .fit) {
                                        Image(systemName: "gamecontroller.fill")
                                            .font(.title2)
                                            .foregroundStyle(palette.romm300)
                                    }
                                    .frame(width: 44, height: 44)
                                    Text(platform.displayName)
                                        .font(.caption.weight(.semibold))
                                        .foregroundStyle(palette.textPrimary)
                                        .lineLimit(1)
                                    Text("\(platform.romCount) games")
                                        .font(.caption2)
                                        .foregroundStyle(palette.textSecondary)
                                }
                                .frame(width: 124, height: 108)
                                .padding(.horizontal, 8)
                                .background(palette.cardSurface)
                                .overlay(RoundedRectangle(cornerRadius: 14).stroke(palette.cardBorder, lineWidth: 1))
                                .clipShape(RoundedRectangle(cornerRadius: 14))
                            }
                            .buttonStyle(.plain)
                            .gamepadFocusable(id: "home-plat-\(platform.id)", screenId: screenId) {
                                onNavigate(.romGridPlatform(platformId: platform.id, title: platform.displayName))
                            }
                        }
                    }
                    .padding(.horizontal)
                    .padding(.vertical, 10)
                }
                .onAppear {
                    gamepadNavigator.registerScrollHandler(screenId: screenId, key: "shelf-platforms") { targetId in
                        guard targetId.hasPrefix("home-plat-") else { return }
                        withAnimation(.easeOut(duration: 0.18)) { hProxy.scrollTo(targetId, anchor: .center) }
                    }
                }
            }
        }
    }
}

import SwiftUI
import RomMulusCore

struct TvHomeView: View {
    @StateObject private var vm: HomeViewModel
    @EnvironmentObject private var container: AppContainer
    @Environment(\.rommPalette) private var palette
    let onJoinSession: (JoinableStreamSession) -> Void

    init(container: AppContainer, onJoinSession: @escaping (JoinableStreamSession) -> Void) {
        _vm = StateObject(wrappedValue: HomeViewModel(container: container))
        self.onJoinSession = onJoinSession
    }

    var body: some View {
        ZStack {
            palette.backgroundGradient.ignoresSafeArea()
            ScrollView {
                LazyVStack(alignment: .leading, spacing: 44) {
                    if let error = vm.errorMessage {
                        Label(error, systemImage: "exclamationmark.triangle.fill")
                            .foregroundStyle(.orange)
                            .padding(.horizontal, 60)
                    }

                    if !vm.joinableSessions.isEmpty {
                        liveMultiplayerShelf
                    }
                    if !vm.continuePlaying.isEmpty {
                        romShelf(title: "Continue Playing", roms: vm.continuePlaying)
                    }
                    if !vm.recentlyAdded.isEmpty {
                        romShelf(title: "Recently Added", roms: vm.recentlyAdded)
                    }
                    if !vm.favorites.isEmpty {
                        romShelf(title: "Favorites", roms: vm.favorites)
                    }
                    if !vm.platforms.isEmpty {
                        platformsShelf
                    }

                    if vm.isLoading && vm.recentlyAdded.isEmpty && vm.continuePlaying.isEmpty {
                        HStack {
                            Spacer()
                            ProgressView("Loading library…")
                            Spacer()
                        }
                        .padding(.vertical, 120)
                    }
                }
                .padding(.vertical, 40)
            }
        }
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
    }

    private var liveMultiplayerShelf: some View {
        VStack(alignment: .leading, spacing: 18) {
            HStack(spacing: 12) {
                Circle().fill(Color.green).frame(width: 14, height: 14)
                Text("Live Multiplayer")
                    .font(.title3.bold())
                    .foregroundStyle(palette.textPrimary)
            }
            .padding(.horizontal, 60)

            ScrollView(.horizontal, showsIndicators: false) {
                LazyHStack(spacing: 36) {
                    ForEach(vm.joinableSessions) { session in
                        Button {
                            onJoinSession(session)
                        } label: {
                            TvGameCardView(
                                title: session.romName ?? session.label ?? session.platform.uppercased(),
                                subtitle: "Join \(session.hostUsername ?? "Host") · \(session.platformDisplayName ?? session.platform.uppercased())",
                                coverUrl: session.coverUrl,
                                isDownloaded: false,
                                isStreamOnly: true
                            )
                            .frame(width: 240)
                        }
                        .buttonStyle(.card)
                    }
                }
                .padding(.horizontal, 60)
                .padding(.vertical, 20)
            }
        }
    }

    private func romShelf(title: String, roms: [LibraryRom]) -> some View {
        TvFocusableRomShelf(title: title, roms: roms)
    }

    private var platformsShelf: some View {
        VStack(alignment: .leading, spacing: 18) {
            Text("Platforms")
                .font(.title3.bold())
                .foregroundStyle(palette.textPrimary)
                .padding(.horizontal, 60)

            ScrollView(.horizontal, showsIndicators: false) {
                LazyHStack(spacing: 30) {
                    ForEach(vm.platforms) { platform in
                        NavigationLink {
                            TvRomGridView(container: container, title: platform.displayName, query: .byPlatform(platform.id))
                        } label: {
                            VStack(spacing: 14) {
                                RommAsyncImage(urlCandidates: platform.iconUrlCandidates + [platform.logoUrl].compactMap { $0 }, contentMode: .fit) {
                                    Image(systemName: "gamecontroller.fill")
                                        .font(.system(size: 44))
                                        .foregroundStyle(palette.romm300)
                                }
                                .frame(width: 72, height: 72)
                                Text(platform.displayName)
                                    .font(.callout.bold())
                                    .foregroundStyle(palette.textPrimary)
                                    .lineLimit(1)
                                Text("\(platform.romCount) games")
                                    .font(.caption)
                                    .foregroundStyle(palette.textSecondary)
                            }
                            .frame(width: 220, height: 180)
                            .padding(16)
                            .background(palette.cardSurface)
                        }
                        .buttonStyle(.card)
                    }
                }
                .padding(.horizontal, 60)
                .padding(.vertical, 20)
            }
        }
        .focusSection()
    }
}

/// Horizontal tvOS shelf using native Apple TV geometric focus movement.
private struct TvFocusableRomShelf: View {
    let title: String
    let roms: [LibraryRom]

    @EnvironmentObject private var container: AppContainer
    @Environment(\.rommPalette) private var palette

    var body: some View {
        VStack(alignment: .leading, spacing: 18) {
            Text(title)
                .font(.title3.bold())
                .foregroundStyle(palette.textPrimary)
                .padding(.horizontal, 60)

            ScrollView(.horizontal, showsIndicators: false) {
                LazyHStack(spacing: 36) {
                    ForEach(roms) { rom in
                        NavigationLink {
                            TvGameDetailView(container: container, romId: rom.id)
                        } label: {
                            let isNative = CoreManifest.isNativelySupported(platformSlug: rom.platformSlug)
                            TvGameCardView(
                                rom: rom,
                                isDownloaded: container.contentCache.cachedRom(romId: rom.id) != nil,
                                isStreamOnly: !isNative && container.streamingConfig.container(forPlatform: rom.platformSlug) != nil
                            )
                            .frame(width: 230)
                        }
                        .buttonStyle(.card)
                    }
                }
                .padding(.horizontal, 60)
                .padding(.vertical, 20)
            }
        }
        .focusSection()
    }
}

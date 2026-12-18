import SwiftUI
import RomMulusCore

struct RomGridView: View {
    @StateObject private var vm: RomGridViewModel
    @EnvironmentObject private var container: AppContainer
    @EnvironmentObject private var gamepadNavigator: AppGamepadNavigator
    @Environment(\.dismiss) private var dismiss
    @Environment(\.rommPalette) private var palette
    @State private var pushedRomId: Int64?
    @State private var screenId = "romgrid-\(UUID().uuidString)"
    private let onNavigate: ((AppNavRoute) -> Void)?
    private let columns = [GridItem(.adaptive(minimum: 110, maximum: 165), spacing: 14, alignment: .top)]

    init(
        container: AppContainer,
        title: String,
        query: RomQuery,
        onNavigate: ((AppNavRoute) -> Void)? = nil
    ) {
        _vm = StateObject(wrappedValue: RomGridViewModel(container: container, title: title, query: query))
        self.onNavigate = onNavigate
    }

    private func openGame(_ romId: Int64) {
        if let onNavigate {
            onNavigate(.gameDetail(romId: romId))
        } else {
            pushedRomId = romId
        }
    }

    var body: some View {
        ZStack {
            palette.backgroundGradient.ignoresSafeArea()
            ScrollViewReader { proxy in
                ScrollView {
                    if vm.isLoading && vm.roms.isEmpty {
                        ProgressView("Loading games…")
                            .tint(palette.romm400)
                            .padding(.top, 80)
                    } else if vm.roms.isEmpty {
                        VStack(spacing: 10) {
                            Image(systemName: "tray")
                                .font(.system(size: 40))
                                .foregroundStyle(palette.textSecondary)
                            Text(vm.errorMessage ?? "No games found.")
                                .foregroundStyle(palette.textSecondary)
                        }
                        .padding(.top, 80)
                    } else {
                        LazyVGrid(columns: columns, alignment: .center, spacing: 16) {
                            ForEach(vm.roms) { rom in
                                Button {
                                    openGame(rom.id)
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
                                }
                                .buttonStyle(.plain)
                                .gamepadFocusable(id: "grid-\(rom.id)", screenId: screenId) {
                                    openGame(rom.id)
                                }
                                .onAppear {
                                    Task { await vm.loadMoreIfNeeded(currentItem: rom) }
                                }
                            }
                        }
                        .padding(16)

                        if vm.isLoadingMore {
                            ProgressView()
                                .tint(palette.romm400)
                                .padding(.bottom, 24)
                        }
                    }
                }
                .refreshable { await Task { await vm.loadInitial() }.value }
                .onAppear {
                    gamepadNavigator.pushScreen(screenId) { dismiss() }
                    gamepadNavigator.registerScrollHandler(screenId: screenId) { targetId in
                        withAnimation(.easeOut(duration: 0.18)) {
                            proxy.scrollTo(targetId, anchor: .center)
                        }
                    }
                }
                .onDisappear {
                    gamepadNavigator.popScreen(screenId)
                }
            }
        }
        .navigationTitle(vm.title)
        .navigationDestination(isPresented: Binding(
            get: { pushedRomId != nil },
            set: { if !$0 { pushedRomId = nil } }
        )) {
            if let romId = pushedRomId {
                GameDetailView(container: container, romId: romId)
            }
        }
        .task {
            if vm.roms.isEmpty { await vm.loadInitial() }
        }
    }
}

import SwiftUI
import RomMulusCore

struct SearchView: View {
    @StateObject private var vm: SearchViewModel
    @EnvironmentObject private var container: AppContainer
    @EnvironmentObject private var gamepadNavigator: AppGamepadNavigator
    @Environment(\.rommPalette) private var palette
    let onNavigate: (AppNavRoute) -> Void

    private let screenId = "tab.\(AppTab.search.rawValue)"
    private let columns = [GridItem(.adaptive(minimum: 120, maximum: 180), spacing: 14)]

    init(container: AppContainer, onNavigate: @escaping (AppNavRoute) -> Void = { _ in }) {
        _vm = StateObject(wrappedValue: SearchViewModel(container: container))
        self.onNavigate = onNavigate
    }

    var body: some View {
        ZStack {
            palette.backgroundGradient.ignoresSafeArea()
            ScrollViewReader { proxy in
                ScrollView {
                    if vm.isSearching {
                        ProgressView("Searching…")
                            .tint(palette.romm400)
                            .padding(.top, 80)
                    } else if vm.results.isEmpty {
                        VStack(spacing: 10) {
                            Image(systemName: "magnifyingglass")
                                .font(.system(size: 40))
                                .foregroundStyle(palette.textSecondary)
                            Text(vm.hasSearched ? "No matching games found." : "Search your RomM library by title.")
                                .foregroundStyle(palette.textSecondary)
                        }
                        .padding(.top, 80)
                    } else {
                        LazyVGrid(columns: columns, spacing: 16) {
                            ForEach(vm.results) { rom in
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
                                }
                                .buttonStyle(.plain)
                                .gamepadFocusable(id: "search-\(rom.id)", screenId: screenId) {
                                    onNavigate(.gameDetail(romId: rom.id))
                                }
                            }
                        }
                        .padding(16)
                    }
                }
                .onAppear {
                    gamepadNavigator.registerScrollHandler(screenId: screenId) { targetId in
                        withAnimation(.easeOut(duration: 0.18)) {
                            proxy.scrollTo(targetId, anchor: .center)
                        }
                    }
                }
            }
        }
        .navigationTitle("Search")
        .searchable(text: $vm.queryText, prompt: "Search games…")
        .onChange(of: vm.queryText) { _ in
            vm.submitSearch()
        }
        .onSubmit(of: .search) {
            let term = vm.queryText.trimmingCharacters(in: .whitespacesAndNewlines)
            if !term.isEmpty {
                Task { await vm.performSearch(term: term) }
            }
        }
    }
}

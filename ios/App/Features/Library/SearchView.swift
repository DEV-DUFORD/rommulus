import SwiftUI
import RomMulusCore

struct SearchView: View {
    @StateObject private var vm: SearchViewModel
    @EnvironmentObject private var container: AppContainer
    @EnvironmentObject private var gamepadNavigator: AppGamepadNavigator
    @Environment(\.rommPalette) private var palette
    @State private var selectionMode = false
    @State private var selectedIds: Set<Int64> = []
    let onNavigate: (AppNavRoute) -> Void

    private let screenId = "tab.\(AppTab.search.rawValue)"
    private let columns = [GridItem(.adaptive(minimum: 120, maximum: 180), spacing: 14)]

    init(container: AppContainer, onNavigate: @escaping (AppNavRoute) -> Void = { _ in }) {
        _vm = StateObject(wrappedValue: SearchViewModel(container: container))
        self.onNavigate = onNavigate
    }

    private func isRomDownloadable(_ rom: LibraryRom) -> Bool {
        !container.isOfflineMode &&
            CoreManifest.isNativelySupported(
                platformSlug: rom.platformSlug,
                includeHeavyInterpreterCores: container.enableHeavyInterpreterCores
            ) &&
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
        let requests = vm.results
            .filter { selectedIds.contains($0.id) && isRomDownloadable($0) }
            .map { RomDownloadRequest(rom: $0) }
        if !requests.isEmpty {
            container.downloadQueue.enqueueAll(requests)
        }
        selectionMode = false
        selectedIds.removeAll()
    }

    var body: some View {
        ZStack(alignment: .bottom) {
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
                                let isNative = CoreManifest.isNativelySupported(
                                    platformSlug: rom.platformSlug,
                                    includeHeavyInterpreterCores: container.enableHeavyInterpreterCores
                                )
                                let isDownloaded = container.contentCache.cachedRom(romId: rom.id) != nil
                                let queueStatus = container.downloadQueue.status(for: rom.id)
                                let selectable = isRomDownloadable(rom)
                                Button {
                                    if selectionMode {
                                        toggleSelection(rom)
                                    } else {
                                        onNavigate(.gameDetail(romId: rom.id))
                                    }
                                } label: {
                                    GameCardView(
                                        rom: rom,
                                        isDownloaded: isDownloaded,
                                        isStreamOnly: !isNative && container.streamingConfig.container(forPlatform: rom.platformSlug) != nil,
                                        downloadStatus: queueStatus,
                                        selectionMode: selectionMode,
                                        isSelected: selectedIds.contains(rom.id),
                                        isSelectable: selectable
                                    )
                                }
                                .buttonStyle(.plain)
                                .contextMenu {
                                    if selectable {
                                        Button {
                                            container.downloadQueue.enqueue(RomDownloadRequest(rom: rom))
                                        } label: {
                                            Label("Download for Offline", systemImage: "arrow.down.circle")
                                        }
                                        Button {
                                            selectionMode = true
                                            selectedIds.insert(rom.id)
                                        } label: {
                                            Label("Select Multiple Games…", systemImage: "checkmark.circle")
                                        }
                                    } else if container.downloadQueue.isQueuedOrDownloading(rom.id) {
                                        Button(role: .destructive) {
                                            container.downloadQueue.cancel(rom.id)
                                        } label: {
                                            Label("Cancel Download", systemImage: "xmark.circle")
                                        }
                                    }
                                }
                                .gamepadFocusable(id: "search-\(rom.id)", screenId: screenId) {
                                    if selectionMode {
                                        toggleSelection(rom)
                                    } else {
                                        onNavigate(.gameDetail(romId: rom.id))
                                    }
                                }
                            }
                        }
                        .padding(16)
                        .padding(.bottom, selectionMode ? 84 : 0)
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

            if selectionMode {
                HStack(spacing: 12) {
                    Text(selectedIds.count == 1 ? "1 game selected" : "\(selectedIds.count) games selected")
                        .font(.subheadline.weight(.semibold))
                        .foregroundStyle(palette.textPrimary)
                    Spacer()
                    Button("Cancel") {
                        selectionMode = false
                        selectedIds.removeAll()
                    }
                    .buttonStyle(.bordered)
                    .buttonBorderShape(.capsule)
                    Button {
                        enqueueSelected()
                    } label: {
                        Label("Download (\(selectedIds.count))", systemImage: "arrow.down.circle.fill")
                            .font(.subheadline.weight(.semibold))
                    }
                    .buttonStyle(.borderedProminent)
                    .buttonBorderShape(.capsule)
                    .tint(palette.romm500)
                    .disabled(selectedIds.isEmpty)
                }
                .padding(.horizontal, 16)
                .padding(.vertical, 12)
                .background(palette.stageLo.opacity(0.96))
                .overlay(RoundedRectangle(cornerRadius: 16).stroke(palette.romm400, lineWidth: 1))
                .clipShape(RoundedRectangle(cornerRadius: 16))
                .padding(.horizontal, 16)
                .padding(.bottom, 12)
            }
        }
        .navigationTitle("Search")
        .toolbar {
            if selectionMode {
                ToolbarItem(placement: .topBarLeading) {
                    Button("Cancel") {
                        selectionMode = false
                        selectedIds.removeAll()
                    }
                }
            } else if vm.results.contains(where: isRomDownloadable) {
                ToolbarItem(placement: .topBarLeading) {
                    Button("Select") {
                        selectionMode = true
                        selectedIds.removeAll()
                    }
                }
            }
        }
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

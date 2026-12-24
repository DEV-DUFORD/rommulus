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
    @State private var selectionMode = false
    @State private var selectedIds: Set<Int64> = []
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
        let requests = vm.roms
            .filter { selectedIds.contains($0.id) && isRomDownloadable($0) }
            .map { RomDownloadRequest(rom: $0) }
        if !requests.isEmpty {
            container.downloadQueue.enqueueAll(requests)
        }
        selectionMode = false
        selectedIds.removeAll()
    }

    private var hasDownloadableRoms: Bool {
        vm.roms.contains(where: isRomDownloadable)
    }

    var body: some View {
        ZStack(alignment: .bottom) {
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
                                        openGame(rom.id)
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
                                .gamepadFocusable(id: "grid-\(rom.id)", screenId: screenId) {
                                    if selectionMode {
                                        toggleSelection(rom)
                                    } else {
                                        openGame(rom.id)
                                    }
                                }
                                .onAppear {
                                    Task { await vm.loadMoreIfNeeded(currentItem: rom) }
                                }
                            }
                        }
                        .padding(16)
                        .padding(.bottom, selectionMode ? 84 : 0)

                        if vm.isLoadingMore {
                            ProgressView()
                                .tint(palette.romm400)
                                .padding(.bottom, 24)
                        }
                    }
                }
                .refreshable { await Task { await vm.loadInitial() }.value }
                .onAppear {
                    gamepadNavigator.pushScreen(screenId) {
                        if selectionMode {
                            selectionMode = false
                            selectedIds.removeAll()
                        } else {
                            dismiss()
                        }
                    }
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

            if selectionMode {
                HStack(spacing: 12) {
                    VStack(alignment: .leading, spacing: 2) {
                        Text(selectedIds.count == 1 ? "1 game selected" : "\(selectedIds.count) games selected")
                            .font(.subheadline.weight(.semibold))
                            .foregroundStyle(palette.textPrimary)
                        Text("Tap cards to toggle")
                            .font(.caption2)
                            .foregroundStyle(palette.romm200)
                    }
                    Spacer()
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
        .navigationTitle(vm.title)
        .toolbar {
            ToolbarItem(placement: .topBarTrailing) {
                if selectionMode {
                    Button("Cancel") {
                        selectionMode = false
                        selectedIds.removeAll()
                    }
                } else if hasDownloadableRoms {
                    Button("Select") {
                        selectionMode = true
                        selectedIds.removeAll()
                    }
                }
            }
        }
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

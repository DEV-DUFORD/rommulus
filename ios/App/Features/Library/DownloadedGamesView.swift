import SwiftUI
import RomMulusCore

struct DownloadedGamesView: View {
    @StateObject private var vm: DownloadedGamesViewModel
    @EnvironmentObject private var container: AppContainer
    @EnvironmentObject private var gamepadNavigator: AppGamepadNavigator
    @Environment(\.rommPalette) private var palette
    @State private var showClearConfirmation = false
    let onNavigate: (AppNavRoute) -> Void

    private let screenId = "tab.\(AppTab.downloaded.rawValue)"
    private let columns = [GridItem(.adaptive(minimum: 120, maximum: 180), spacing: 14)]

    init(container: AppContainer, onNavigate: @escaping (AppNavRoute) -> Void = { _ in }) {
        _vm = StateObject(wrappedValue: DownloadedGamesViewModel(container: container))
        self.onNavigate = onNavigate
    }

    var body: some View {
        ZStack {
            palette.backgroundGradient.ignoresSafeArea()
            ScrollViewReader { proxy in
                ScrollView {
                    VStack(alignment: .leading, spacing: 16) {
                        // Cache summary header
                        HStack {
                            VStack(alignment: .leading, spacing: 2) {
                                Text("Cached ROMs")
                                    .font(.headline)
                                    .foregroundStyle(palette.textPrimary)
                                Text("\(vm.cachedRoms.count) games · \(vm.formattedTotalSize) (saves & BIOS preserved)")
                                    .font(.caption)
                                    .foregroundStyle(palette.textSecondary)
                            }
                            Spacer()
                            if !vm.cachedRoms.isEmpty {
                                Button(role: .destructive) {
                                    showClearConfirmation = true
                                } label: {
                                    Label("Clear Cache", systemImage: "trash")
                                        .font(.caption.weight(.semibold))
                                }
                                .buttonStyle(.bordered)
                                .buttonBorderShape(.capsule)
                                .gamepadFocusable(id: "dl-clear", screenId: screenId, shape: .capsule) {
                                    showClearConfirmation = true
                                }
                            }
                        }
                        .padding(14)
                        .background(palette.cardSurface)
                        .overlay(RoundedRectangle(cornerRadius: 14).stroke(palette.cardBorder, lineWidth: 1))
                        .clipShape(RoundedRectangle(cornerRadius: 14))
                        .padding(.horizontal, 16)

                        if vm.cachedRoms.isEmpty {
                            VStack(spacing: 10) {
                                Image(systemName: "arrow.down.circle")
                                    .font(.system(size: 42))
                                    .foregroundStyle(palette.textSecondary)
                                Text("No games downloaded yet.")
                                    .foregroundStyle(palette.textSecondary)
                                Text("Open any game and tap Play or Download to cache it for offline play.")
                                    .font(.caption)
                                    .foregroundStyle(palette.textSecondary)
                                    .multilineTextAlignment(.center)
                            }
                            .frame(maxWidth: .infinity)
                            .padding(.top, 60)
                            .padding(.horizontal, 32)
                        } else {
                            LazyVGrid(columns: columns, spacing: 16) {
                                ForEach(vm.cachedRoms) { item in
                                    Button {
                                        onNavigate(.gameDetail(romId: item.romId))
                                    } label: {
                                        GameCardView(
                                            title: item.title,
                                            subtitle: "\(item.platformDisplayName) · \(ByteCountFormatter.string(fromByteCount: item.sizeBytes, countStyle: .file))",
                                            coverUrl: item.coverUrl,
                                            isDownloaded: true
                                        )
                                    }
                                    .buttonStyle(.plain)
                                    .gamepadFocusable(id: "dl-\(item.romId)", screenId: screenId) {
                                        onNavigate(.gameDetail(romId: item.romId))
                                    }
                                    .contextMenu {
                                        Button(role: .destructive) {
                                            vm.deleteRom(romId: item.romId)
                                        } label: {
                                            Label("Remove from Cache", systemImage: "trash")
                                        }
                                    }
                                }
                            }
                            .padding(.horizontal, 16)
                        }
                    }
                    .padding(.vertical, 16)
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
        .navigationTitle("Downloaded")
        .onAppear { vm.reload() }
        .alert("Clear ROM Cache?", isPresented: $showClearConfirmation) {
            Button("Clear Cache", role: .destructive) { vm.clearAllCache() }
            Button("Cancel", role: .cancel) {}
        } message: {
            Text("This removes all cached ROM files (\(vm.formattedTotalSize)). All game saves, save states, and BIOS files will be preserved.")
        }
    }
}

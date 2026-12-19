import SwiftUI
import RomMulusCore

struct PlatformsView: View {
    @StateObject private var vm: PlatformsViewModel
    @EnvironmentObject private var container: AppContainer
    @EnvironmentObject private var gamepadNavigator: AppGamepadNavigator
    @Environment(\.rommPalette) private var palette
    let onNavigate: (AppNavRoute) -> Void

    private let screenId = "tab.\(AppTab.platforms.rawValue)"
    private let columns = [GridItem(.adaptive(minimum: 150, maximum: 220), spacing: 14)]

    init(container: AppContainer, onNavigate: @escaping (AppNavRoute) -> Void = { _ in }) {
        _vm = StateObject(wrappedValue: PlatformsViewModel(container: container))
        self.onNavigate = onNavigate
    }

    var body: some View {
        ZStack {
            palette.backgroundGradient.ignoresSafeArea()
            ScrollViewReader { proxy in
                ScrollView {
                    if vm.isLoading && vm.platforms.isEmpty {
                        ProgressView("Loading platforms…")
                            .tint(palette.romm400)
                            .padding(.top, 80)
                    } else if vm.platforms.isEmpty {
                        VStack(spacing: 10) {
                            Image(systemName: "gamecontroller")
                                .font(.system(size: 42))
                                .foregroundStyle(palette.textSecondary)
                            Text(vm.errorMessage ?? "No supported platforms found.")
                                .foregroundStyle(palette.textSecondary)
                        }
                        .padding(.top, 80)
                    } else {
                        LazyVGrid(columns: columns, spacing: 14) {
                            ForEach(vm.platforms) { platform in
                                Button {
                                    onNavigate(.romGridPlatform(platformId: platform.id, title: platform.displayName))
                                } label: {
                                    platformTile(platform)
                                }
                                .buttonStyle(.plain)
                                .gamepadFocusable(id: "plat-\(platform.id)", screenId: screenId, cornerRadius: 16) {
                                    onNavigate(.romGridPlatform(platformId: platform.id, title: platform.displayName))
                                }
                            }
                        }
                        .padding(16)
                    }
                }
                .refreshable { await Task { await vm.load() }.value }
                .onAppear {
                    gamepadNavigator.registerScrollHandler(screenId: screenId) { targetId in
                        withAnimation(.easeOut(duration: 0.18)) {
                            proxy.scrollTo(targetId, anchor: .center)
                        }
                    }
                }
            }
        }
        .navigationTitle("Platforms")
        .task {
            if vm.platforms.isEmpty { await vm.load() }
        }
        .onChange(of: container.showStreamableGames) { _ in
            Task { await vm.load() }
        }
    }

    private func platformTile(_ platform: PlatformSummary) -> some View {
        let isNative = CoreManifest.isNativelySupported(
            platformSlug: platform.slug,
            includeHeavyInterpreterCores: container.enableHeavyInterpreterCores
        )
        let isStream = container.streamingConfig.container(forPlatform: platform.slug) != nil
        return VStack(spacing: 10) {
            RommAsyncImage(urlCandidates: platform.iconUrlCandidates + [platform.logoUrl].compactMap { $0 }, contentMode: .fit) {
                Image(systemName: "gamecontroller.fill")
                    .font(.system(size: 30))
                    .foregroundStyle(palette.romm300)
            }
            .frame(width: 54, height: 54)

            Text(platform.displayName)
                .font(.subheadline.weight(.semibold))
                .foregroundStyle(palette.textPrimary)
                .lineLimit(2)
                .multilineTextAlignment(.center)

            HStack(spacing: 6) {
                Text("\(platform.romCount) games")
                    .font(.caption2)
                    .foregroundStyle(palette.textSecondary)
                if !isNative && isStream {
                    Text("STREAM")
                        .font(.system(size: 9, weight: .bold))
                        .padding(.horizontal, 6)
                        .padding(.vertical, 2)
                        .background(Color.indigo.opacity(0.85))
                        .foregroundStyle(.white)
                        .clipShape(Capsule())
                }
            }
        }
        .frame(maxWidth: .infinity, minHeight: 132)
        .padding(12)
        .background(palette.cardSurface)
        .overlay(RoundedRectangle(cornerRadius: 16).stroke(palette.cardBorder, lineWidth: 1))
        .clipShape(RoundedRectangle(cornerRadius: 16))
    }
}

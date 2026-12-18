import SwiftUI
import RomMulusCore

/// Presents full-screen native emulation and remote streaming sessions in a root-level `ZStack`
/// instead of `.fullScreenCover` so tvOS's modal presentation controller never intercepts the
/// Apple TV Remote Back/Menu button to forcibly close the game.
@MainActor
final class TvSessionPresenter: ObservableObject {
    @Published var activeNativeLaunch: NativeLaunchRequest?
    @Published var activeStreamLaunch: StreamLaunchRequest?
    private var onNativeDismiss: (() -> Void)?

    var isPresentingSession: Bool {
        activeNativeLaunch != nil || activeStreamLaunch != nil
    }

    func launchNative(_ request: NativeLaunchRequest, onDismiss: @escaping () -> Void = {}) {
        onNativeDismiss = onDismiss
        activeStreamLaunch = nil
        activeNativeLaunch = request
    }

    func launchStream(_ request: StreamLaunchRequest) {
        activeNativeLaunch = nil
        activeStreamLaunch = request
    }

    func closeNative() {
        let cb = onNativeDismiss
        onNativeDismiss = nil
        activeNativeLaunch = nil
        cb?()
    }

    func closeStream() {
        activeStreamLaunch = nil
    }
}

struct TvRootNavigationView: View {
    @EnvironmentObject private var container: AppContainer
    @Environment(\.rommPalette) private var palette
    @StateObject private var sessionPresenter = TvSessionPresenter()

    var body: some View {
        ZStack {
            Group {
                switch container.phase {
                case .checkingSession:
                    ZStack {
                        palette.backgroundGradient.ignoresSafeArea()
                        VStack(spacing: 24) {
                            Image(systemName: "gamecontroller.fill")
                                .font(.system(size: 88))
                                .foregroundStyle(palette.romm400)
                            Text("RomMulus")
                                .font(.largeTitle.bold())
                                .foregroundStyle(palette.textPrimary)
                            ProgressView()
                        }
                    }
                case .onboarding:
                    TvOnboardingView(container: container)
                case .authenticated:
                    NavigationStack {
                        TabView {
                            TvHomeView(container: container, onJoinSession: startJoinedSession)
                                .tabItem { Label("Home", systemImage: "house.fill") }

                            TvPlatformsView(container: container)
                                .tabItem { Label("Platforms", systemImage: "gamecontroller.fill") }

                            TvCollectionsView(container: container)
                                .tabItem { Label("Collections", systemImage: "rectangle.stack.fill") }

                            TvDownloadedGamesView(container: container)
                                .tabItem { Label("Downloaded", systemImage: "arrow.down.circle.fill") }

                            TvSearchView(container: container)
                                .tabItem { Label("Search", systemImage: "magnifyingglass") }

                            TvSettingsView(container: container)
                                .tabItem { Label("Settings", systemImage: "gearshape.fill") }
                        }
                    }
                }
            }
            .disabled(sessionPresenter.isPresentingSession)
            .allowsHitTesting(!sessionPresenter.isPresentingSession)
            .accessibilityHidden(sessionPresenter.isPresentingSession)

            if let nativeReq = sessionPresenter.activeNativeLaunch {
                TvEmulationView(
                    container: container,
                    launchRequest: nativeReq,
                    onClose: { sessionPresenter.closeNative() }
                )
                .id(nativeReq.id)
                .ignoresSafeArea()
                .zIndex(10)
            } else if let streamReq = sessionPresenter.activeStreamLaunch {
                TvStreamingView(
                    container: container,
                    launchRequest: streamReq,
                    onClose: { sessionPresenter.closeStream() }
                )
                .id(streamReq.id)
                .ignoresSafeArea()
                .zIndex(10)
            }
        }
        .environmentObject(sessionPresenter)
    }

    private func startJoinedSession(_ session: JoinableStreamSession) {
        sessionPresenter.launchStream(
            StreamLaunchRequest(
                romId: session.romId ?? 0,
                romTitle: session.romName ?? session.label ?? session.platform.uppercased(),
                platform: session.platform,
                containerConfig: container.streamingConfig.container(forPlatform: session.platform),
                resumeChoice: .latest,
                multiplayer: true,
                joinContainer: session.container,
                joinedHostUrl: nil
            )
        )
    }
}

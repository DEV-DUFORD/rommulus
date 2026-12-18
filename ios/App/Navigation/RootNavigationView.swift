import SwiftUI
import RomMulusCore

enum AppTab: String, CaseIterable, Identifiable {
    case home = "Home"
    case platforms = "Platforms"
    case collections = "Collections"
    case downloaded = "Downloaded"
    case search = "Search"
    case settings = "Settings"

    var id: String { rawValue }

    var iconName: String {
        switch self {
        case .home: return "house.fill"
        case .platforms: return "gamecontroller.fill"
        case .collections: return "rectangle.stack.fill"
        case .downloaded: return "arrow.down.circle.fill"
        case .search: return "magnifyingglass"
        case .settings: return "gearshape.fill"
        }
    }
}

struct RootNavigationView: View {
    @EnvironmentObject private var container: AppContainer
    @Environment(\.rommPalette) private var palette
    @Environment(\.horizontalSizeClass) private var horizontalSizeClass

    @State private var selectedTab: AppTab = .home
    @State private var activeJoinStream: StreamLaunchRequest?
    @StateObject private var gamepadNavigator = AppGamepadNavigator()
    @State private var tabPaths: [AppTab: [AppNavRoute]] = [:]
    @State private var joinStreamSuspendToken = UUID()

    private func pathBinding(for tab: AppTab) -> Binding<[AppNavRoute]> {
        Binding(
            get: { tabPaths[tab] ?? [] },
            set: { tabPaths[tab] = $0 }
        )
    }

    private func pushRoute(_ route: AppNavRoute) {
        var arr = tabPaths[selectedTab] ?? []
        arr.append(route)
        tabPaths[selectedTab] = arr
    }

    private func popCurrentRoute() -> Bool {
        guard var arr = tabPaths[selectedTab], !arr.isEmpty else { return false }
        arr.removeLast()
        tabPaths[selectedTab] = arr
        return true
    }

    var body: some View {
        Group {
            switch container.phase {
            case .checkingSession:
                ZStack {
                    palette.backgroundGradient.ignoresSafeArea()
                    VStack(spacing: 16) {
                        Image(systemName: "gamecontroller.fill")
                            .font(.system(size: 56))
                            .foregroundStyle(palette.romm400)
                        Text("RomMulus")
                            .font(.largeTitle.bold())
                            .foregroundStyle(palette.textPrimary)
                        ProgressView()
                            .tint(palette.romm400)
                    }
                }
            case .onboarding:
                OnboardingView(container: container)
            case .authenticated:
                authenticatedShell
            }
        }
        .environmentObject(gamepadNavigator)
        .fullScreenCover(item: $activeJoinStream) { request in
            StreamingView(container: container, launchRequest: request)
                .environmentObject(gamepadNavigator)
        }
        .onChange(of: selectedTab) { tab in
            gamepadNavigator.activeTab = tab
        }
        .onChange(of: activeJoinStream) { req in
            if req != nil {
                gamepadNavigator.suspend(token: joinStreamSuspendToken)
            } else {
                gamepadNavigator.resume(token: joinStreamSuspendToken)
            }
        }
        .onAppear {
            configureGamepadNavigator()
            gamepadNavigator.start()
        }
        .onDisappear {
            gamepadNavigator.stop()
        }
    }

    private func configureGamepadNavigator() {
        gamepadNavigator.activeTab = selectedTab
        let primaryTabs: [AppTab] = [.home, .platforms, .collections, .downloaded, .search]
        gamepadNavigator.onSwitchTab = { delta in
            guard container.phase == .authenticated, activeJoinStream == nil else { return }
            guard let idx = primaryTabs.firstIndex(of: selectedTab) else {
                selectedTab = .home
                return
            }
            selectedTab = primaryTabs[(idx + delta + primaryTabs.count) % primaryTabs.count]
        }
        gamepadNavigator.onOpenSettings = {
            guard container.phase == .authenticated, activeJoinStream == nil else { return }
            if horizontalSizeClass == .regular {
                selectedTab = .settings
            } else if tabPaths[selectedTab]?.last != .settings {
                pushRoute(.settings)
            }
        }
        gamepadNavigator.onGlobalBack = {
            popCurrentRoute()
        }
    }

    @ViewBuilder
    private func destinationView(for route: AppNavRoute) -> some View {
        switch route {
        case .gameDetail(let romId):
            GameDetailView(container: container, romId: romId)
        case .romGridPlatform(let platformId, let title):
            RomGridView(container: container, title: title, query: .byPlatform(platformId))
        case .romGridCollection(let collectionId, let title):
            RomGridView(container: container, title: title, query: .byCollection(collectionId))
        case .settings:
            SettingsView(container: container)
        }
    }

    @ViewBuilder
    private var authenticatedShell: some View {
        if horizontalSizeClass == .regular {
            // iPad / wide layout: NavigationSplitView sidebar
            NavigationSplitView {
                List(AppTab.allCases, selection: Binding<AppTab?>(
                    get: { selectedTab },
                    set: { if let value = $0 { selectedTab = value } }
                )) { tab in
                    Label(tab.rawValue, systemImage: tab.iconName)
                        .tag(tab)
                }
                .navigationTitle("RomMulus")
                .listStyle(.sidebar)
            } detail: {
                NavigationStack(path: pathBinding(for: selectedTab)) {
                    tabContent(selectedTab)
                        .navigationDestination(for: AppNavRoute.self) { destinationView(for: $0) }
                }
            }
        } else {
            // iPhone layout: TabView with primary tabs + Settings toolbar button
            TabView(selection: $selectedTab) {
                NavigationStack(path: pathBinding(for: .home)) {
                    HomeView(container: container, onJoinSession: startJoinedSession, onNavigate: pushRoute)
                        .toolbar { settingsToolbarItem }
                        .navigationDestination(for: AppNavRoute.self) { destinationView(for: $0) }
                }
                .tabItem { Label(AppTab.home.rawValue, systemImage: AppTab.home.iconName) }
                .tag(AppTab.home)

                NavigationStack(path: pathBinding(for: .platforms)) {
                    PlatformsView(container: container, onNavigate: pushRoute)
                        .toolbar { settingsToolbarItem }
                        .navigationDestination(for: AppNavRoute.self) { destinationView(for: $0) }
                }
                .tabItem { Label(AppTab.platforms.rawValue, systemImage: AppTab.platforms.iconName) }
                .tag(AppTab.platforms)

                NavigationStack(path: pathBinding(for: .collections)) {
                    CollectionsView(container: container, onNavigate: pushRoute)
                        .toolbar { settingsToolbarItem }
                        .navigationDestination(for: AppNavRoute.self) { destinationView(for: $0) }
                }
                .tabItem { Label(AppTab.collections.rawValue, systemImage: AppTab.collections.iconName) }
                .tag(AppTab.collections)

                NavigationStack(path: pathBinding(for: .downloaded)) {
                    DownloadedGamesView(container: container, onNavigate: pushRoute)
                        .toolbar { settingsToolbarItem }
                        .navigationDestination(for: AppNavRoute.self) { destinationView(for: $0) }
                }
                .tabItem { Label(AppTab.downloaded.rawValue, systemImage: AppTab.downloaded.iconName) }
                .tag(AppTab.downloaded)

                NavigationStack(path: pathBinding(for: .search)) {
                    SearchView(container: container, onNavigate: pushRoute)
                        .toolbar { settingsToolbarItem }
                        .navigationDestination(for: AppNavRoute.self) { destinationView(for: $0) }
                }
                .tabItem { Label(AppTab.search.rawValue, systemImage: AppTab.search.iconName) }
                .tag(AppTab.search)
            }
        }
    }

    @ToolbarContentBuilder
    private var settingsToolbarItem: some ToolbarContent {
        ToolbarItem(placement: .topBarTrailing) {
            Button {
                pushRoute(.settings)
            } label: {
                Image(systemName: "gearshape.fill")
                    .foregroundStyle(palette.romm300)
            }
            .accessibilityLabel("Settings")
        }
    }

    @ViewBuilder
    private func tabContent(_ tab: AppTab) -> some View {
        switch tab {
        case .home:
            HomeView(container: container, onJoinSession: startJoinedSession, onNavigate: pushRoute)
        case .platforms:
            PlatformsView(container: container, onNavigate: pushRoute)
        case .collections:
            CollectionsView(container: container, onNavigate: pushRoute)
        case .downloaded:
            DownloadedGamesView(container: container, onNavigate: pushRoute)
        case .search:
            SearchView(container: container, onNavigate: pushRoute)
        case .settings:
            SettingsView(container: container)
        }
    }

    private func startJoinedSession(_ session: JoinableStreamSession) {
        activeJoinStream = StreamLaunchRequest(
            romId: session.romId ?? 0,
            romTitle: session.romName ?? session.label ?? session.platform.uppercased(),
            platform: session.platform,
            containerConfig: container.streamingConfig.container(forPlatform: session.platform),
            resumeChoice: .latest,
            multiplayer: true,
            joinContainer: session.container,
            joinedHostUrl: nil
        )
    }
}

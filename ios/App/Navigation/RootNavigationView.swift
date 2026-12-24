import SwiftUI
import UIKit
import GameController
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

    // Use hardware idiom (constant across rotation and Split View resizing) rather than
    // horizontalSizeClass, which flips .compact <-> .regular on Plus/Pro Max iPhones when
    // rotating to landscape and would otherwise tear down the active TabView + fullScreenCover.
    private var isPad: Bool {
        UIDevice.current.userInterfaceIdiom == .pad
    }

    @AppStorage("ios.enableWatchController") private var enableWatchController: Bool = false
    @State private var selectedTab: AppTab = .home
    @State private var columnVisibility: NavigationSplitViewVisibility = .automatic
    @State private var activeJoinStream: StreamLaunchRequest?
    @StateObject private var gamepadNavigator = AppGamepadNavigator()
    @StateObject private var watchHost = WatchControllerHost(
        hostName: UIDevice.current.name,
        hostPlatform: UIDevice.current.userInterfaceIdiom == .pad ? "iPadOS" : "iOS"
    )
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
        if isPad && columnVisibility != .detailOnly {
            withAnimation(.easeInOut(duration: 0.22)) {
                columnVisibility = .detailOnly
            }
        }
    }

    private func selectSidebarTab(_ tab: AppTab) {
        if selectedTab == tab {
            tabPaths[tab] = []
        } else {
            selectedTab = tab
        }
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
        .environmentObject(watchHost)
        .watchPairBanner(watchHost)
        .fullScreenCover(item: $activeJoinStream) { request in
            StreamingView(container: container, launchRequest: request)
                .environmentObject(gamepadNavigator)
                .environmentObject(watchHost)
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
            syncWatchAvailablePorts()
            if enableWatchController {
                watchHost.startAdvertising()
            }
        }
        .onChange(of: enableWatchController) { enabled in
            if enabled {
                syncWatchAvailablePorts()
                watchHost.startAdvertising()
            } else {
                watchHost.stopAdvertising()
            }
        }
        .onReceive(NotificationCenter.default.publisher(for: .GCControllerDidConnect)) { _ in
            syncWatchAvailablePorts()
        }
        .onReceive(NotificationCenter.default.publisher(for: .GCControllerDidDisconnect)) { _ in
            syncWatchAvailablePorts()
        }
        .onDisappear {
            gamepadNavigator.stop()
            watchHost.stopAdvertising()
        }
    }

    private func syncWatchAvailablePorts() {
        let physicalCount = GCController.controllers().filter { controller in
            guard controller.extendedGamepad != nil else { return false }
            let vendor = (controller.vendorName ?? "").lowercased()
            return !vendor.contains("keyboard") && !vendor.contains("virtual")
        }.count
        watchHost.updatePhysicalControllerCount(physicalCount)
    }

    private func configureGamepadNavigator() {
        gamepadNavigator.activeTab = selectedTab
        let tabs: [AppTab] = isPad
            ? AppTab.allCases
            : [.home, .platforms, .collections, .downloaded, .search]
        gamepadNavigator.onSwitchTab = { delta in
            guard container.phase == .authenticated, activeJoinStream == nil else { return }
            guard let idx = tabs.firstIndex(of: selectedTab) else {
                selectedTab = .home
                return
            }
            selectedTab = tabs[(idx + delta + tabs.count) % tabs.count]
        }
        gamepadNavigator.onOpenSettings = {
            guard container.phase == .authenticated, activeJoinStream == nil else { return }
            if isPad {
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
            RomGridView(container: container, title: title, query: .byPlatform(platformId), onNavigate: pushRoute)
        case .romGridCollection(let collectionId, let title):
            RomGridView(container: container, title: title, query: .byCollection(collectionId), onNavigate: pushRoute)
        case .settings:
            SettingsView(container: container, isRootTab: false, onNavigate: pushRoute)
        case .biosConfiguration:
            BiosConfigurationView(container: container)
        case .controllerSettings:
            ControllerSettingsView(container: container)
        case .saveQuarantine:
            SaveQuarantineView(container: container)
        case .licenses:
            LicensesView()
        }
    }

    @ViewBuilder
    private var authenticatedShell: some View {
        if isPad {
            // iPad / wide layout: NavigationSplitView with tap-only themed sidebar so UIKit's
            // List(selection:) focus engine never steals controller D-Pad input, and auto-collapsing
            // to .detailOnly whenever the user drills into a game or grid.
            NavigationSplitView(columnVisibility: $columnVisibility) {
                ipadSidebar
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
                .badge(container.downloadQueue.activeCount)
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

    private var ipadSidebar: some View {
        ScrollView {
            VStack(alignment: .leading, spacing: 4) {
                ForEach(AppTab.allCases) { tab in
                    let isSelected = selectedTab == tab
                    HStack(spacing: 12) {
                        Image(systemName: tab.iconName)
                            .font(.body.weight(.semibold))
                            .foregroundStyle(isSelected ? palette.romm300 : palette.textSecondary)
                            .frame(width: 24)
                        Text(tab.rawValue)
                            .font(.body.weight(isSelected ? .semibold : .regular))
                            .foregroundStyle(isSelected ? palette.textPrimary : palette.textSecondary)
                        Spacer(minLength: 0)
                        if tab == .downloaded && container.downloadQueue.activeCount > 0 {
                            Text("\(container.downloadQueue.activeCount)")
                                .font(.caption2.bold())
                                .foregroundStyle(.white)
                                .padding(.horizontal, 7)
                                .padding(.vertical, 2)
                                .background(palette.romm500)
                                .clipShape(Capsule())
                        }
                    }
                    .padding(.horizontal, 12)
                    .padding(.vertical, 10)
                    .background(
                        RoundedRectangle(cornerRadius: 10, style: .continuous)
                            .fill(isSelected ? palette.romm500.opacity(0.24) : Color.clear)
                    )
                    .contentShape(RoundedRectangle(cornerRadius: 10, style: .continuous))
                    .onTapGesture {
                        selectSidebarTab(tab)
                    }
                    .accessibilityElement(children: .combine)
                    .accessibilityAddTraits(isSelected ? [.isButton, .isSelected] : .isButton)
                }
            }
            .padding(.horizontal, 12)
            .padding(.top, 8)
        }
        .background(palette.stageLo.ignoresSafeArea())
        .navigationTitle("RomMulus")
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
            SettingsView(container: container, isRootTab: true, onNavigate: pushRoute)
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

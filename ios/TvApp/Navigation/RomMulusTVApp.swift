import SwiftUI
import RomMulusCore

@main
struct RomMulusTVApp: App {
    @StateObject private var container = AppContainer()

    var body: some Scene {
        WindowGroup {
            let palette = RommPalette.forTheme(container.theme)
            TvRootNavigationView()
                .environmentObject(container)
                .environment(\.rommPalette, palette)
                .preferredColorScheme(palette.colorScheme)
                .tint(palette.romm400)
                .task {
                    await container.bootstrap()
                }
        }
    }
}

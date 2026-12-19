import SwiftUI
import RomMulusCore

@main
struct RomMulusApp: App {
    @StateObject private var container = AppContainer()

    var body: some Scene {
        WindowGroup {
            let palette = RommPalette.forTheme(container.theme)
            RootNavigationView()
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

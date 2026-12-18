import SwiftUI
import WatchKit
import RomMulusWatchProtocol

@main
struct RomMulusWatchApp: App {
    @StateObject private var client = WatchControllerClient(
        watchName: WKInterfaceDevice.current().name,
        watchModel: WKInterfaceDevice.current().model
    )

    var body: some Scene {
        WindowGroup {
            WatchRootView()
                .environmentObject(client)
        }
    }
}

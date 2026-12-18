import SwiftUI
import WatchKit
import RomMulusWatchProtocol

enum WatchControllerOrientation: String, CaseIterable, Identifiable {
    case landscapeCrownTop = "landscape_crown_top"
    case landscapeCrownBottom = "landscape_crown_bottom"
    case portrait = "portrait"

    var id: String { rawValue }

    var displayName: String {
        switch self {
        case .landscapeCrownTop: return "Landscape (90°)"
        case .landscapeCrownBottom: return "Landscape (270°)"
        case .portrait: return "Portrait"
        }
    }

    var rotationDegrees: Double {
        switch self {
        case .landscapeCrownTop: return -90
        case .landscapeCrownBottom: return 90
        case .portrait: return 0
        }
    }

    var isLandscape: Bool {
        self != .portrait
    }
}

struct WatchRootView: View {
    @EnvironmentObject private var client: WatchControllerClient
    @Environment(\.scenePhase) private var scenePhase
    @AppStorage("watch.vibrateOnPress") private var vibrateOnPress: Bool = true
    @AppStorage("watch.floatingDPad") private var floatingDPad: Bool = false
    @AppStorage("watch.orientation") private var orientationRaw: String = WatchControllerOrientation.landscapeCrownTop.rawValue
    @State private var showSettings = false
    @State private var layoutOverride: WatchControllerLayoutKind? = nil

    private var orientation: WatchControllerOrientation {
        WatchControllerOrientation(rawValue: orientationRaw) ?? .landscapeCrownTop
    }

    private let tealAccent = Color(red: 0.25, green: 0.72, blue: 0.78)
    private let deepBg = Color(red: 0.03, green: 0.08, blue: 0.11)

    var body: some View {
        ZStack {
            deepBg.ignoresSafeArea()

            switch client.state {
            case .disconnected:
                disconnectedView
            case .searching(let count):
                searchingView(discoveredHosts: count)
            case .reconnecting(let hostName, _):
                reconnectingView(hostName: hostName)
            case .connected(let hostName, let hostPlatform):
                if let activeGame = client.activeGame {
                    WatchGameControllerView(
                        game: activeGame,
                        activeLayout: layoutOverride ?? activeGame.layoutKind,
                        vibrateOnPress: vibrateOnPress,
                        floatingDPad: floatingDPad,
                        orientation: orientation,
                        onOpenSettings: { showSettings = true }
                    )
                } else {
                    connectedIdleView(hostName: hostName, hostPlatform: hostPlatform)
                }
            }
        }
        .sheet(isPresented: $showSettings) {
            WatchSettingsView(
                vibrateOnPress: $vibrateOnPress,
                floatingDPad: $floatingDPad,
                orientationRaw: $orientationRaw,
                layoutOverride: $layoutOverride
            )
            .environmentObject(client)
        }
        .onChange(of: client.activeGame) { _, _ in
            // Always open each newly launched game with its console-default layout.
            layoutOverride = nil
        }
        .onChange(of: scenePhase) { _, phase in
            if phase != .active {
                client.releaseAllInputs()
            }
        }
    }

    private var disconnectedView: some View {
        ScrollView {
            VStack(spacing: 8) {
                HStack {
                    Spacer()
                    Button {
                        showSettings = true
                    } label: {
                        Image(systemName: "gearshape.fill")
                            .font(.caption)
                            .foregroundStyle(.secondary)
                    }
                    .buttonStyle(.plain)
                }

                Image(systemName: "gamecontroller.fill")
                    .font(.system(size: 28, weight: .semibold))
                    .foregroundStyle(tealAccent)

                Text("RomMulus")
                    .font(.headline)
                    .foregroundStyle(.white)

                Button {
                    if vibrateOnPress { WKInterfaceDevice.current().play(.click) }
                    client.startConnecting()
                } label: {
                    Label("Connect", systemImage: "antenna.radiowaves.left.and.right")
                        .font(.footnote.weight(.semibold))
                        .frame(maxWidth: .infinity)
                }
                .buttonStyle(.borderedProminent)
                .tint(tealAccent)

                if let status = client.statusMessage {
                    Text(status)
                        .font(.caption2)
                        .foregroundStyle(.orange)
                        .multilineTextAlignment(.center)
                        .lineLimit(2)
                        .minimumScaleFactor(0.8)
                } else {
                    Text("Enable Apple Watch Controller in RomMulus Settings on iPhone or iPad.")
                        .font(.system(size: 10))
                        .foregroundStyle(.secondary)
                        .multilineTextAlignment(.center)
                        .fixedSize(horizontal: false, vertical: true)
                }
            }
            .padding(.horizontal, 8)
            .padding(.bottom, 6)
        }
    }

    private func searchingView(discoveredHosts: Int) -> some View {
        ScrollView {
            VStack(spacing: 8) {
                ProgressView()
                    .tint(tealAccent)
                    .scaleEffect(1.05)

                Text(discoveredHosts == 0 ? "Searching Bluetooth…" : "Approve on Device")
                    .font(.footnote.weight(.semibold))
                    .foregroundStyle(.white)
                    .multilineTextAlignment(.center)

                Text(
                    client.statusMessage ?? (
                        discoveredHosts == 0
                            ? "Turn on Apple Watch Controller in RomMulus Settings on your iPhone or iPad."
                            : "Sent pairing prompt to \(discoveredHosts) nearby RomMulus \(discoveredHosts == 1 ? "app" : "apps")."
                    )
                )
                .font(.caption2)
                .foregroundStyle(client.statusMessage != nil ? .orange : .secondary)
                .multilineTextAlignment(.center)
                .fixedSize(horizontal: false, vertical: true)

                Button(role: .cancel) {
                    if vibrateOnPress { WKInterfaceDevice.current().play(.click) }
                    client.disconnect()
                } label: {
                    Text("Cancel")
                        .font(.footnote.weight(.semibold))
                        .frame(maxWidth: .infinity)
                }
                .buttonStyle(.bordered)
            }
            .padding(.horizontal, 8)
            .padding(.vertical, 4)
        }
    }

    private func reconnectingView(hostName: String) -> some View {
        VStack(spacing: 10) {
            ProgressView()
                .tint(tealAccent)
                .scaleEffect(1.05)

            Text("Reconnecting…")
                .font(.footnote.weight(.semibold))
                .foregroundStyle(.white)

            Text(hostName)
                .font(.caption2)
                .foregroundStyle(.secondary)
                .lineLimit(1)

            Button(role: .cancel) {
                if vibrateOnPress { WKInterfaceDevice.current().play(.click) }
                client.disconnect()
            } label: {
                Text("Cancel")
                    .font(.footnote.weight(.semibold))
                    .frame(maxWidth: .infinity)
            }
            .buttonStyle(.bordered)
        }
        .padding(.horizontal, 10)
    }

    private func connectedIdleView(hostName: String, hostPlatform: String) -> some View {
        VStack(spacing: 8) {
            HStack {
                HStack(spacing: 4) {
                    Circle()
                        .fill(Color.green)
                        .frame(width: 7, height: 7)
                    Text("Synced")
                        .font(.caption2.weight(.semibold))
                        .foregroundStyle(.green)
                }
                Spacer()
                Button {
                    showSettings = true
                } label: {
                    Image(systemName: "gearshape.fill")
                        .font(.caption)
                        .foregroundStyle(.secondary)
                }
                .buttonStyle(.plain)
            }

            Spacer(minLength: 2)

            Image(systemName: hostIcon(for: hostPlatform))
                .font(.system(size: 28))
                .foregroundStyle(tealAccent)

            Text(hostName)
                .font(.footnote.weight(.bold))
                .foregroundStyle(.white)
                .lineLimit(1)
                .minimumScaleFactor(0.8)

            Text("Launch a game to show controls.")
                .font(.caption2)
                .foregroundStyle(.secondary)
                .multilineTextAlignment(.center)
                .lineLimit(2)

            Spacer(minLength: 2)

            Button {
                showSettings = true
            } label: {
                Label("Settings", systemImage: "slider.horizontal.3")
                    .font(.caption2.weight(.semibold))
                    .frame(maxWidth: .infinity)
            }
            .buttonStyle(.bordered)
        }
        .padding(.horizontal, 10)
        .padding(.vertical, 4)
    }

    private func hostIcon(for platform: String) -> String {
        switch platform.lowercased() {
        case "apple tv", "tvos": return "appletv.fill"
        case "ipados", "ipad": return "ipad.landscape"
        case "macos", "mac": return "desktopcomputer"
        default: return "iphone"
        }
    }
}

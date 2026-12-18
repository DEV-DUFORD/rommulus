import SwiftUI
import RomMulusCore

struct SettingsView: View {
    @EnvironmentObject private var container: AppContainer
    @EnvironmentObject private var gamepadNavigator: AppGamepadNavigator
    @Environment(\.dismiss) private var dismiss
    @Environment(\.rommPalette) private var palette
    @Environment(\.openURL) private var openURL
    @State private var showLogoutConfirmation = false
    @State private var screenId = "settings-\(UUID().uuidString)"

    init(container: AppContainer) {}

    var body: some View {
        Form {
            Section("Server & Account") {
                if let session = container.session {
                    LabeledContent("Server", value: session.origin)
                    LabeledContent("User", value: session.username)
                    if let ver = session.serverVersion {
                        LabeledContent("RomM Version", value: ver)
                    }
                }
                Button(role: .destructive) {
                    showLogoutConfirmation = true
                } label: {
                    Label("Log Out", systemImage: "rectangle.portrait.and.arrow.right")
                }
            }

            Section("Appearance") {
                Picker("Theme", selection: Binding(
                    get: { container.theme },
                    set: { container.setTheme($0) }
                )) {
                    ForEach(RommTheme.allCases) { theme in
                        Text(theme.displayName).tag(theme)
                    }
                }
            }

            Section("Library & Emulation") {
                Toggle("Show Streamable Games", isOn: Binding(
                    get: { container.showStreamableGames },
                    set: { container.setShowStreamableGames($0) }
                ))

                Text("Classic 8/16-bit consoles and handhelds run natively on-device via 11 vendored libretro cores. PlayStation, N64, GameCube, PS2, Wii, 3DS, PSP, Dreamcast, and other modern systems stream via RomM Container Streaming.")
                    .font(.caption)
                    .foregroundStyle(.secondary)
            }

            Section("Default Video Options") {
                Toggle("Sharp Pixel Filter", isOn: Binding(
                    get: { container.videoOptions.sharpFilter },
                    set: { var opts = container.videoOptions; opts.sharpFilter = $0; container.setVideoOptions(opts) }
                ))
                Toggle("Integer Scaling", isOn: Binding(
                    get: { container.videoOptions.integerScaling },
                    set: { var opts = container.videoOptions; opts.integerScaling = $0; container.setVideoOptions(opts) }
                ))
                Toggle("CRT Scanlines", isOn: Binding(
                    get: { container.videoOptions.scanlinesEnabled },
                    set: { var opts = container.videoOptions; opts.scanlinesEnabled = $0; container.setVideoOptions(opts) }
                ))
                Picker("On-Screen Controls", selection: Binding(
                    get: { container.videoOptions.touchControlsVisibility },
                    set: {
                        var opts = container.videoOptions
                        opts.touchControlsVisibility = $0
                        opts.showTouchControlsWhenGamepadConnected = ($0 == .alwaysOn)
                        container.setVideoOptions(opts)
                    }
                )) {
                    ForEach(TouchControlsVisibility.allCases) { mode in
                        Text(mode.displayName).tag(mode)
                    }
                }
                if TouchHaptics.supportsDeviceHaptics {
                    Toggle("Vibrate on Touch Press", isOn: Binding(
                        get: { container.videoOptions.touchHapticsEnabled },
                        set: { var opts = container.videoOptions; opts.touchHapticsEnabled = $0; container.setVideoOptions(opts) }
                    ))
                }
            }

            Section("Configuration") {
                NavigationLink {
                    BiosConfigurationView(container: container)
                } label: {
                    Label("BIOS Configuration", systemImage: "cpu")
                }

                NavigationLink {
                    ControllerSettingsView(container: container)
                } label: {
                    Label("Controllers & Pause Shortcut", systemImage: "gamecontroller")
                }

                NavigationLink {
                    SaveQuarantineView(container: container)
                } label: {
                    Label("Save Quarantine Backups", systemImage: "shield.lefthalf.filled")
                }
            }

            Section("About & Legal") {
                NavigationLink {
                    LicensesView()
                } label: {
                    Label("View Open-Source Licenses", systemImage: "doc.text")
                }

                Button {
                    if let url = URL(string: "https://dev-duford.github.io/rommulus/privacy/") {
                        openURL(url)
                    }
                } label: {
                    Label("Privacy Notice", systemImage: "hand.raised")
                }

                LabeledContent("Version", value: "0.5.1 (iOS)")
            }
        }
        .navigationTitle("Settings")
        .onAppear {
            gamepadNavigator.pushScreen(screenId) { dismiss() }
        }
        .onDisappear {
            gamepadNavigator.popScreen(screenId)
        }
        .alert("Log Out?", isPresented: $showLogoutConfirmation) {
            Button("Log Out", role: .destructive) { container.logout() }
            Button("Cancel", role: .cancel) {}
        } message: {
            Text("This clears your saved credentials on this device. Your cached ROMs and local saves remain intact.")
        }
    }
}

import SwiftUI
import RomMulusCore

struct TvSettingsView: View {
    @EnvironmentObject private var container: AppContainer
    @Environment(\.rommPalette) private var palette
    @State private var showLogoutConfirmation = false

    init(container: AppContainer) {}

    var body: some View {
        ZStack {
            palette.backgroundGradient.ignoresSafeArea()
            ScrollView {
                VStack(alignment: .leading, spacing: 36) {
                    // Server & Account — Log Out sits at the top row so pressing Up always returns cleanly to the Tab Bar
                    VStack(alignment: .leading, spacing: 16) {
                        HStack(alignment: .center, spacing: 24) {
                            VStack(alignment: .leading, spacing: 6) {
                                Text("Server & Account")
                                    .font(.title3.bold())
                                    .foregroundStyle(palette.textPrimary)
                                if let session = container.session {
                                    let verText = session.serverVersion.map { " · RomM \($0)" } ?? ""
                                    Text("\(session.username) @ \(session.origin)\(verText)")
                                        .font(.callout)
                                        .foregroundStyle(palette.textSecondary)
                                }
                            }
                            Spacer()
                            Button(role: .destructive) {
                                showLogoutConfirmation = true
                            } label: {
                                Label("Log Out", systemImage: "rectangle.portrait.and.arrow.right")
                            }
                            .buttonStyle(TvActionButtonStyle(variant: .destructive))
                        }
                    }

                    // Appearance
                    VStack(alignment: .leading, spacing: 16) {
                        Text("Appearance")
                            .font(.title3.bold())
                            .foregroundStyle(palette.textPrimary)
                        HStack(spacing: 18) {
                            ForEach(RommTheme.allCases) { theme in
                                Button(theme.displayName) {
                                    container.setTheme(theme)
                                }
                                .buttonStyle(TvActionButtonStyle(variant: container.theme == theme ? .primary : .secondary))
                            }
                        }
                    }

                    // Library & Video
                    VStack(alignment: .leading, spacing: 14) {
                        Text("Library & Video")
                            .font(.title3.bold())
                            .foregroundStyle(palette.textPrimary)

                        settingsToggleRow(
                            title: "Show Streamable Games",
                            isOn: Binding(
                                get: { container.showStreamableGames },
                                set: { container.setShowStreamableGames($0) }
                            )
                        )
                        settingsToggleRow(
                            title: "Sharp Pixel Filter (Nearest Neighbor)",
                            isOn: Binding(
                                get: { container.videoOptions.sharpFilter },
                                set: { var opts = container.videoOptions; opts.sharpFilter = $0; container.setVideoOptions(opts) }
                            )
                        )
                        settingsToggleRow(
                            title: "Integer Scaling",
                            isOn: Binding(
                                get: { container.videoOptions.integerScaling },
                                set: { var opts = container.videoOptions; opts.integerScaling = $0; container.setVideoOptions(opts) }
                            )
                        )
                        settingsToggleRow(
                            title: "CRT Scanlines",
                            isOn: Binding(
                                get: { container.videoOptions.scanlinesEnabled },
                                set: { var opts = container.videoOptions; opts.scanlinesEnabled = $0; container.setVideoOptions(opts) }
                            )
                        )
                    }

                    // Configuration
                    VStack(alignment: .leading, spacing: 14) {
                        Text("Configuration")
                            .font(.title3.bold())
                            .foregroundStyle(palette.textPrimary)

                        settingsNavRow(title: "Sega CD BIOS Configuration", icon: "cpu") {
                            TvBiosConfigurationView(container: container)
                        }
                        settingsNavRow(title: "Controllers & Pause Shortcut", icon: "gamecontroller.fill") {
                            TvControllerSettingsView(container: container)
                        }
                        settingsNavRow(title: "Save Quarantine Backups", icon: "externaldrive.badge.timemachine") {
                            TvSaveQuarantineView(container: container)
                        }
                        settingsNavRow(title: "View Open-Source Licenses", icon: "doc.text") {
                            TvLicensesView()
                        }
                    }

                    let appVersion = (Bundle.main.object(forInfoDictionaryKey: "CFBundleShortVersionString") as? String) ?? "0.5.1"
                    Text("RomMulus v\(appVersion) (Apple TV)")
                        .font(.caption)
                        .foregroundStyle(palette.textSecondary)
                        .padding(.top, 8)
                }
                .frame(maxWidth: 1120, alignment: .leading)
                .padding(.horizontal, 80)
                .padding(.vertical, 48)
                .frame(maxWidth: .infinity)
            }
        }
        .alert("Log Out?", isPresented: $showLogoutConfirmation) {
            Button("Log Out", role: .destructive) { container.logout() }
            Button("Cancel", role: .cancel) {}
        } message: {
            Text("Clears saved credentials on this Apple TV. Cached ROMs and saves remain intact.")
        }
    }

    private func settingsToggleRow(title: String, isOn: Binding<Bool>) -> some View {
        Button {
            isOn.wrappedValue.toggle()
        } label: {
            HStack {
                Text(title)
                Spacer()
                Text(isOn.wrappedValue ? "ON" : "OFF")
                    .font(.callout.bold())
                    .padding(.horizontal, 14)
                    .padding(.vertical, 4)
                    .background(isOn.wrappedValue ? palette.romm500 : Color.white.opacity(0.18))
                    .foregroundStyle(.white)
                    .clipShape(Capsule())
            }
            .frame(maxWidth: .infinity)
        }
        .buttonStyle(TvActionButtonStyle(variant: .secondary))
    }

    private func settingsNavRow<Dest: View>(title: String, icon: String, @ViewBuilder destination: () -> Dest) -> some View {
        NavigationLink(destination: destination) {
            HStack {
                Label(title, systemImage: icon)
                Spacer()
                Image(systemName: "chevron.right")
                    .font(.callout.bold())
            }
            .frame(maxWidth: .infinity)
        }
        .buttonStyle(TvActionButtonStyle(variant: .secondary))
    }
}

private struct TvBiosConfigurationView: View {
    @StateObject private var vm: BiosConfigurationViewModel

    init(container: AppContainer) {
        _vm = StateObject(wrappedValue: BiosConfigurationViewModel(container: container, initialSystem: .segacd))
    }

    var body: some View {
        Form {
            Section("Current Sega CD BIOS") {
                if let current = vm.currentSelection {
                    Label(current.fileName, systemImage: "checkmark.circle.fill")
                } else {
                    Text("Auto-selects from your RomM server on launch.")
                }
            }
            Section("RomM Server Firmware") {
                if vm.isLoading {
                    ProgressView("Loading firmware…")
                } else if vm.entries.isEmpty {
                    Text(vm.errorMessage ?? "No Sega CD firmware found on server.")
                } else {
                    ForEach(vm.entries) { entry in
                        Button {
                            Task { await vm.selectServerFirmware(entry.firmware) }
                        } label: {
                            HStack {
                                Text(entry.firmware.fileName)
                                if let region = entry.regionLabel {
                                    Text("(\(region))").foregroundStyle(.secondary)
                                }
                                Spacer()
                                if entry.isSelected { Image(systemName: "checkmark") }
                            }
                        }
                    }
                }
            }
        }
        .task { await vm.load() }
    }
}

private struct TvControllerSettingsView: View {
    @StateObject private var vm: ControllerSettingsViewModel
    @StateObject private var gamepadManager = PhysicalGamepadManager()

    init(container: AppContainer) {
        _vm = StateObject(wrappedValue: ControllerSettingsViewModel(container: container))
    }

    private var consoleControls: [ConsoleControlEntry] {
        CoreControllerCatalog.controls(forCoreId: vm.selectedCoreId)
    }

    var body: some View {
        Form {
            Section("Connected Controllers") {
                if gamepadManager.connectedControllers.isEmpty {
                    Text("Pair any PlayStation, Xbox, Nintendo Switch Pro, or MFi Bluetooth gamepad in Apple TV Settings.")
                } else {
                    ForEach(Array(gamepadManager.connectedControllers.enumerated()), id: \.offset) { idx, ctrl in
                        LabeledContent("Port \(idx + 1)", value: ctrl.vendorName ?? "Game Controller")
                    }
                }
            }
            Section("Pause Shortcut (Hold Together)") {
                LabeledContent("Active Shortcut", value: vm.pauseShortcut.summaryLabel)
                Picker("Primary", selection: Binding(
                    get: { vm.pauseShortcut.primary },
                    set: { var s = vm.pauseShortcut; s.primary = $0; vm.updatePauseShortcut(s) }
                )) {
                    Text("None").tag(Optional<GamepadButtonCode>.none)
                    ForEach(GamepadButtonCode.allCases, id: \.self) { code in
                        Text(code.displayLabel).tag(Optional(code))
                    }
                }
                Picker("Secondary", selection: Binding(
                    get: { vm.pauseShortcut.secondary },
                    set: { var s = vm.pauseShortcut; s.secondary = $0; vm.updatePauseShortcut(s) }
                )) {
                    Text("None").tag(Optional<GamepadButtonCode>.none)
                    ForEach(GamepadButtonCode.allCases, id: \.self) { code in
                        Text(code.displayLabel).tag(Optional(code))
                    }
                }
                Button("Reset to Default (L3 + R3)") { vm.updatePauseShortcut(.default) }
            }
            Section("Per-Console Button Mapping") {
                Picker("Console Core", selection: Binding(
                    get: { vm.selectedCoreId },
                    set: { vm.selectCore($0) }
                )) {
                    ForEach(CoreManifest.allIOSCores) { core in
                        Text(core.displayName).tag(core.coreId)
                    }
                }
                ForEach(consoleControls) { entry in
                    Picker(entry.label, selection: Binding(
                        get: { vm.mapping.bindings[entry.controlId] ?? entry.defaultButton },
                        set: { vm.setBinding(control: entry.controlId, button: $0) }
                    )) {
                        ForEach(GamepadButtonCode.allCases, id: \.self) { btn in
                            Text(btn.displayLabel).tag(btn)
                        }
                    }
                }
                Button("Reset Core Defaults", role: .destructive) { vm.resetCurrentCore() }
            }
        }
    }
}

private struct TvSaveQuarantineView: View {
    @StateObject private var vm: SaveQuarantineViewModel

    init(container: AppContainer) {
        _vm = StateObject(wrappedValue: SaveQuarantineViewModel(container: container))
    }

    var body: some View {
        List {
            if vm.files.isEmpty {
                Text("No quarantined save backups.")
            } else {
                ForEach(vm.files, id: \.path) { url in
                    HStack {
                        Text(url.lastPathComponent)
                        Spacer()
                        Button("Delete", role: .destructive) { vm.delete(url) }
                    }
                }
            }
        }
        .onAppear { vm.reload() }
    }
}

private struct TvLicensesView: View {
    private var libretroNotices: String {
        guard let url = Bundle.main.url(forResource: "libretro", withExtension: "txt"),
              let text = try? String(contentsOf: url, encoding: .utf8) else {
            return "GPL-3.0 & vendored libretro core notices."
        }
        return text
    }

    var body: some View {
        ScrollView {
            VStack(alignment: .leading, spacing: 20) {
                Text("RomMulus — GNU General Public License v3.0").font(.title3.bold())
                Text("Open-source client for RomM (https://github.com/DEV-DUFORD/rommulus).")
                    .foregroundStyle(.secondary)
                Divider()
                Text("Vendored Libretro Cores & WebRTC").font(.headline)
                Text(libretroNotices).font(.caption2.monospaced())
            }
            .padding(60)
        }
    }
}

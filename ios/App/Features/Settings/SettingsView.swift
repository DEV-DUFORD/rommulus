import SwiftUI
import UIKit
import RomMulusCore

struct SettingsView: View {
    @EnvironmentObject private var container: AppContainer
    @EnvironmentObject private var gamepadNavigator: AppGamepadNavigator
    @Environment(\.dismiss) private var dismiss
    @Environment(\.rommPalette) private var palette
    @Environment(\.openURL) private var openURL
    @AppStorage("ios.enableWatchController") private var enableWatchController: Bool = false
    @State private var showLogoutConfirmation = false
    @State private var pushedScreenId = "settings-\(UUID().uuidString)"

    private let isRootTab: Bool
    private let onNavigate: (AppNavRoute) -> Void

    init(
        container: AppContainer,
        isRootTab: Bool = false,
        onNavigate: @escaping (AppNavRoute) -> Void = { _ in }
    ) {
        self.isRootTab = isRootTab
        self.onNavigate = onNavigate
    }

    private var activeScreenId: String {
        isRootTab ? "tab.\(AppTab.settings.rawValue)" : pushedScreenId
    }

    private var appVersionDisplay: String {
        let version = (Bundle.main.object(forInfoDictionaryKey: "CFBundleShortVersionString") as? String) ?? "0.5.1"
        let platformName: String
        switch UIDevice.current.userInterfaceIdiom {
        case .pad: platformName = "iPadOS"
        case .mac: platformName = "macOS"
        default: platformName = "iOS"
        }
        return "\(version) (\(platformName))"
    }

    private func cycleTheme() {
        let all = RommTheme.allCases
        guard let idx = all.firstIndex(of: container.theme) else {
            if let first = all.first { container.setTheme(first) }
            return
        }
        container.setTheme(all[(idx + 1) % all.count])
    }

    private func cycleTouchVisibility() {
        let all = TouchControlsVisibility.allCases
        let current = container.videoOptions.touchControlsVisibility
        let next = all[((all.firstIndex(of: current) ?? 0) + 1) % all.count]
        var opts = container.videoOptions
        opts.touchControlsVisibility = next
        opts.showTouchControlsWhenGamepadConnected = (next == .alwaysOn)
        container.setVideoOptions(opts)
    }

    var body: some View {
        ZStack {
            palette.backgroundGradient.ignoresSafeArea()
            ScrollViewReader { proxy in
                ScrollView {
                    VStack(alignment: .leading, spacing: 20) {
                        settingsSection("Server & Account") {
                            if let session = container.session {
                                infoCard {
                                    infoRow("Server", value: session.origin)
                                    sectionDivider
                                    infoRow("User", value: session.username)
                                    if let ver = session.serverVersion {
                                        sectionDivider
                                        infoRow("RomM Version", value: ver)
                                    }
                                }
                            }
                            actionRow(
                                id: "settings-logout",
                                title: "Log Out",
                                icon: "rectangle.portrait.and.arrow.right",
                                tint: .red,
                                trailingText: nil,
                                showChevron: false
                            ) {
                                showLogoutConfirmation = true
                            }
                        }

                        settingsSection("Appearance") {
                            actionRow(
                                id: "settings-theme",
                                title: "Theme",
                                icon: "paintpalette.fill",
                                tint: palette.romm300,
                                trailingText: container.theme.displayName,
                                showChevron: false
                            ) {
                                cycleTheme()
                            }
                        }

                        settingsSection("Library & Emulation") {
                            toggleRow(
                                id: "settings-streamable",
                                title: "Show Streamable Games",
                                icon: "antenna.radiowaves.left.and.right",
                                isOn: Binding(
                                    get: { container.showStreamableGames },
                                    set: { container.setShowStreamableGames($0) }
                                )
                            )
                            Text("Classic 8/16-bit consoles and handhelds run natively on-device via 11 vendored libretro cores. PlayStation, N64, GameCube, PS2, Wii, 3DS, PSP, Dreamcast, and other modern systems stream via RomM Container Streaming.")
                                .font(.caption)
                                .foregroundStyle(palette.textSecondary)
                                .padding(.horizontal, 6)
                                .padding(.top, 2)
                        }

                        settingsSection("Default Video Options") {
                            toggleRow(
                                id: "settings-sharp",
                                title: "Sharp Pixel Filter",
                                icon: "sparkles",
                                isOn: Binding(
                                    get: { container.videoOptions.sharpFilter },
                                    set: { var opts = container.videoOptions; opts.sharpFilter = $0; container.setVideoOptions(opts) }
                                )
                            )
                            toggleRow(
                                id: "settings-integer",
                                title: "Integer Scaling",
                                icon: "aspectratio",
                                isOn: Binding(
                                    get: { container.videoOptions.integerScaling },
                                    set: { var opts = container.videoOptions; opts.integerScaling = $0; container.setVideoOptions(opts) }
                                )
                            )
                            toggleRow(
                                id: "settings-scanlines",
                                title: "CRT Scanlines",
                                icon: "tv",
                                isOn: Binding(
                                    get: { container.videoOptions.scanlinesEnabled },
                                    set: { var opts = container.videoOptions; opts.scanlinesEnabled = $0; container.setVideoOptions(opts) }
                                )
                            )
                            actionRow(
                                id: "settings-touch-vis",
                                title: "On-Screen Controls",
                                icon: "hand.tap.fill",
                                tint: palette.romm300,
                                trailingText: container.videoOptions.touchControlsVisibility.displayName,
                                showChevron: false
                            ) {
                                cycleTouchVisibility()
                            }
                            if TouchHaptics.supportsDeviceHaptics {
                                toggleRow(
                                    id: "settings-haptics",
                                    title: "Vibrate on Touch Press",
                                    icon: "iphone.radiowaves.left.and.right",
                                    isOn: Binding(
                                        get: { container.videoOptions.touchHapticsEnabled },
                                        set: { var opts = container.videoOptions; opts.touchHapticsEnabled = $0; container.setVideoOptions(opts) }
                                    )
                                )
                            }
                        }

                        settingsSection("Configuration") {
                            toggleRow(
                                id: "settings-watch-controller",
                                title: "Apple Watch Controller",
                                icon: "applewatch.radiowaves.left.and.right",
                                isOn: $enableWatchController
                            )
                            Text("Allow the RomMulus Apple Watch companion app to connect directly over Bluetooth as a remote controller.")
                                .font(.caption)
                                .foregroundStyle(palette.textSecondary)
                                .padding(.horizontal, 6)
                                .padding(.bottom, 2)
                            actionRow(
                                id: "settings-bios",
                                title: "BIOS Configuration",
                                icon: "cpu",
                                tint: palette.romm300,
                                trailingText: nil,
                                showChevron: true
                            ) {
                                onNavigate(.biosConfiguration)
                            }
                            actionRow(
                                id: "settings-controllers",
                                title: "Controllers & Pause Shortcut",
                                icon: "gamecontroller",
                                tint: palette.romm300,
                                trailingText: nil,
                                showChevron: true
                            ) {
                                onNavigate(.controllerSettings)
                            }
                            actionRow(
                                id: "settings-quarantine",
                                title: "Save Quarantine Backups",
                                icon: "shield.lefthalf.filled",
                                tint: palette.romm300,
                                trailingText: nil,
                                showChevron: true
                            ) {
                                onNavigate(.saveQuarantine)
                            }
                        }

                        settingsSection("About & Legal") {
                            actionRow(
                                id: "settings-licenses",
                                title: "View Open-Source Licenses",
                                icon: "doc.text",
                                tint: palette.romm300,
                                trailingText: nil,
                                showChevron: true
                            ) {
                                onNavigate(.licenses)
                            }
                            actionRow(
                                id: "settings-privacy",
                                title: "Privacy Notice",
                                icon: "hand.raised",
                                tint: palette.romm300,
                                trailingText: nil,
                                showChevron: true
                            ) {
                                if let url = URL(string: "https://dev-duford.github.io/rommulus/privacy/") {
                                    openURL(url)
                                }
                            }
                            infoCard {
                                infoRow("Version", value: appVersionDisplay)
                            }
                        }
                    }
                    .frame(maxWidth: 720)
                    .frame(maxWidth: .infinity)
                    .padding(.horizontal, 16)
                    .padding(.vertical, 16)
                }
                .onAppear {
                    gamepadNavigator.registerScrollHandler(screenId: activeScreenId) { targetId in
                        withAnimation(.easeOut(duration: 0.18)) {
                            proxy.scrollTo(targetId, anchor: .center)
                        }
                    }
                }
            }
        }
        .navigationTitle("Settings")
        .onAppear {
            if !isRootTab {
                gamepadNavigator.pushScreen(pushedScreenId) { dismiss() }
            }
        }
        .onDisappear {
            if !isRootTab {
                gamepadNavigator.popScreen(pushedScreenId)
            }
        }
        .alert("Log Out?", isPresented: $showLogoutConfirmation) {
            Button("Log Out", role: .destructive) { container.logout() }
            Button("Cancel", role: .cancel) {}
        } message: {
            Text("This clears your saved credentials on this device. Your cached ROMs and local saves remain intact.")
        }
    }

    private var sectionDivider: some View {
        Divider()
            .overlay(palette.cardBorder.opacity(0.65))
            .padding(.leading, 14)
    }

    @ViewBuilder
    private func settingsSection<Content: View>(_ title: String, @ViewBuilder content: () -> Content) -> some View {
        VStack(alignment: .leading, spacing: 8) {
            Text(title.uppercased())
                .font(.caption.weight(.semibold))
                .foregroundStyle(palette.textSecondary)
                .padding(.horizontal, 6)
            VStack(spacing: 8) {
                content()
            }
        }
    }

    @ViewBuilder
    private func infoCard<Content: View>(@ViewBuilder content: () -> Content) -> some View {
        VStack(spacing: 0) {
            content()
        }
        .background(
            RoundedRectangle(cornerRadius: 12, style: .continuous)
                .fill(palette.cardSurface)
        )
        .overlay(
            RoundedRectangle(cornerRadius: 12, style: .continuous)
                .stroke(palette.cardBorder, lineWidth: 1)
        )
    }

    private func infoRow(_ label: String, value: String) -> some View {
        HStack {
            Text(label)
                .font(.body)
                .foregroundStyle(palette.textPrimary)
            Spacer(minLength: 12)
            Text(value)
                .font(.subheadline)
                .foregroundStyle(palette.textSecondary)
                .lineLimit(1)
                .truncationMode(.middle)
        }
        .padding(.horizontal, 14)
        .padding(.vertical, 12)
    }

    private func toggleRow(id: String, title: String, icon: String, isOn: Binding<Bool>) -> some View {
        Button {
            isOn.wrappedValue.toggle()
        } label: {
            HStack(spacing: 12) {
                Image(systemName: icon)
                    .foregroundStyle(palette.romm300)
                    .frame(width: 22)
                Text(title)
                    .font(.body)
                    .foregroundStyle(palette.textPrimary)
                Spacer(minLength: 12)
                Toggle("", isOn: isOn)
                    .labelsHidden()
                    .tint(palette.romm500)
            }
            .padding(.horizontal, 14)
            .padding(.vertical, 10)
            .background(
                RoundedRectangle(cornerRadius: 12, style: .continuous)
                    .fill(palette.cardSurface)
            )
            .overlay(
                RoundedRectangle(cornerRadius: 12, style: .continuous)
                    .stroke(palette.cardBorder, lineWidth: 1)
            )
            .contentShape(RoundedRectangle(cornerRadius: 12, style: .continuous))
        }
        .buttonStyle(.plain)
        .gamepadFocusable(id: id, screenId: activeScreenId, cornerRadius: 12) {
            isOn.wrappedValue.toggle()
        }
    }

    private func actionRow(
        id: String,
        title: String,
        icon: String,
        tint: Color,
        trailingText: String?,
        showChevron: Bool,
        action: @escaping () -> Void
    ) -> some View {
        Button(action: action) {
            HStack(spacing: 12) {
                Image(systemName: icon)
                    .foregroundStyle(tint)
                    .frame(width: 22)
                Text(title)
                    .font(.body)
                    .foregroundStyle(tint == .red ? Color.red : palette.textPrimary)
                Spacer(minLength: 12)
                if let trailingText {
                    Text(trailingText)
                        .font(.subheadline.weight(.medium))
                        .foregroundStyle(palette.romm300)
                }
                if showChevron {
                    Image(systemName: "chevron.right")
                        .font(.caption.weight(.semibold))
                        .foregroundStyle(palette.textSecondary)
                }
            }
            .padding(.horizontal, 14)
            .padding(.vertical, 12)
            .background(
                RoundedRectangle(cornerRadius: 12, style: .continuous)
                    .fill(palette.cardSurface)
            )
            .overlay(
                RoundedRectangle(cornerRadius: 12, style: .continuous)
                    .stroke(palette.cardBorder, lineWidth: 1)
            )
            .contentShape(RoundedRectangle(cornerRadius: 12, style: .continuous))
        }
        .buttonStyle(.plain)
        .gamepadFocusable(id: id, screenId: activeScreenId, cornerRadius: 12, action: action)
    }
}

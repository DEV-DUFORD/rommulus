import SwiftUI
import WatchKit
import RomMulusWatchProtocol

struct WatchSettingsView: View {
    @EnvironmentObject private var client: WatchControllerClient
    @Environment(\.dismiss) private var dismiss
    @Binding var vibrateOnPress: Bool
    @Binding var floatingDPad: Bool
    @Binding var orientationRaw: String
    @Binding var layoutOverride: WatchControllerLayoutKind?

    private var currentOrientation: WatchControllerOrientation {
        WatchControllerOrientation(rawValue: orientationRaw) ?? .landscapeCrownTop
    }

    var body: some View {
        NavigationStack {
            List {
                Section("Controller") {
                    if let activeGame = client.activeGame {
                        NavigationLink {
                            WatchLayoutPickerView(
                                defaultLayout: activeGame.layoutKind,
                                vibrateOnPress: vibrateOnPress,
                                layoutOverride: $layoutOverride
                            )
                        } label: {
                            VStack(alignment: .leading, spacing: 2) {
                                Text("Layout")
                                    .font(.footnote)
                                Text(
                                    layoutOverride?.displayName
                                        ?? "Auto (\(activeGame.layoutKind.displayBadge))"
                                )
                                .font(.caption2)
                                .foregroundStyle(.teal)
                                .fixedSize(horizontal: false, vertical: true)
                            }
                        }
                    }

                    Toggle(isOn: $vibrateOnPress) {
                        Text("Vibrate on Press")
                            .font(.footnote)
                            .fixedSize(horizontal: false, vertical: true)
                    }
                    .onChange(of: vibrateOnPress) { _, enabled in
                        if enabled {
                            WKInterfaceDevice.current().play(.click)
                        }
                    }

                    Toggle(isOn: $floatingDPad) {
                        Text("Floating D-Pad")
                            .font(.footnote)
                            .fixedSize(horizontal: false, vertical: true)
                    }
                    .onChange(of: floatingDPad) { _, _ in
                        if vibrateOnPress {
                            WKInterfaceDevice.current().play(.click)
                        }
                    }

                    Button {
                        if vibrateOnPress { WKInterfaceDevice.current().play(.click) }
                        let all = WatchControllerOrientation.allCases
                        let nextIdx = ((all.firstIndex(of: currentOrientation) ?? 0) + 1) % all.count
                        orientationRaw = all[nextIdx].rawValue
                    } label: {
                        VStack(alignment: .leading, spacing: 2) {
                            Text("Orientation")
                                .font(.footnote)
                            Text(currentOrientation.displayName)
                                .font(.caption2)
                                .foregroundStyle(.teal)
                                .fixedSize(horizontal: false, vertical: true)
                        }
                    }
                }

                if case .connected(let hostName, let hostPlatform) = client.state {
                    Section("Connection") {
                        VStack(alignment: .leading, spacing: 2) {
                            Text(hostName)
                                .font(.footnote.weight(.semibold))
                                .fixedSize(horizontal: false, vertical: true)
                            Text(hostPlatform)
                                .font(.caption2)
                                .foregroundStyle(.secondary)
                        }

                        if client.availablePorts > 1 {
                            Button {
                                if vibrateOnPress { WKInterfaceDevice.current().play(.click) }
                                let next = (client.assignedPort % client.availablePorts) + 1
                                client.setAssignedPort(next)
                            } label: {
                                VStack(alignment: .leading, spacing: 2) {
                                    Text("Player Port")
                                        .font(.footnote)
                                    Text("Player \(client.assignedPort) of \(client.availablePorts)")
                                        .font(.caption2)
                                        .foregroundStyle(.teal)
                                        .fixedSize(horizontal: false, vertical: true)
                                }
                            }
                        } else {
                            HStack {
                                Text("Player Port")
                                    .font(.footnote)
                                Spacer()
                                Text("P1")
                                    .font(.caption2.weight(.semibold))
                                    .foregroundStyle(.secondary)
                            }
                        }

                        Button(role: .destructive) {
                            if vibrateOnPress { WKInterfaceDevice.current().play(.click) }
                            client.disconnect()
                            dismiss()
                        } label: {
                            Label("Disconnect", systemImage: "xmark.circle.fill")
                        }
                    }
                }

                Section("Tips") {
                    NavigationLink {
                        WatchOffWristTipView(vibrateOnPress: vibrateOnPress, onDismiss: nil)
                    } label: {
                        Label {
                            Text("Off-Wrist Tip")
                                .font(.footnote)
                                .fixedSize(horizontal: false, vertical: true)
                        } icon: {
                            Image(systemName: "applewatch")
                                .foregroundStyle(.teal)
                        }
                    }
                }
            }
            .navigationTitle("Settings")
        }
    }
}

/// Readable, Digital-Crown-scrollable tip explaining how to disable Wrist Detection for
/// uninterrupted off-wrist handheld play by the straps.
struct WatchOffWristTipView: View {
    let vibrateOnPress: Bool
    let onDismiss: (() -> Void)?

    private let tealAccent = Color(red: 0.25, green: 0.72, blue: 0.78)

    var body: some View {
        ScrollView {
            VStack(alignment: .leading, spacing: 10) {
                HStack(spacing: 6) {
                    Image(systemName: "applewatch")
                        .font(.body.weight(.semibold))
                        .foregroundStyle(tealAccent)
                    Text("Off-Wrist Tip")
                        .font(.headline)
                        .foregroundStyle(.white)
                }

                Text("Holding your Watch by the straps? Turn off Wrist Detection so it won't auto-lock:")
                    .font(.caption2)
                    .foregroundStyle(.secondary)
                    .fixedSize(horizontal: false, vertical: true)

                VStack(alignment: .leading, spacing: 6) {
                    stepRow("1.", "Open Watch Settings")
                    stepRow("2.", "Tap Passcode")
                    stepRow("3.", "Turn Wrist Detection OFF")
                }
                .padding(8)
                .frame(maxWidth: .infinity, alignment: .leading)
                .background(
                    RoundedRectangle(cornerRadius: 10, style: .continuous)
                        .fill(Color.white.opacity(0.08))
                )

                Text("Also set Display & Brightness → Wake Duration → 70 Seconds.")
                    .font(.caption2)
                    .foregroundStyle(.secondary)
                    .fixedSize(horizontal: false, vertical: true)

                if let onDismiss {
                    Button {
                        if vibrateOnPress { WKInterfaceDevice.current().play(.click) }
                        onDismiss()
                    } label: {
                        Text("Got It")
                            .font(.footnote.weight(.semibold))
                            .frame(maxWidth: .infinity)
                    }
                    .buttonStyle(.borderedProminent)
                    .tint(tealAccent)
                    .padding(.top, 2)
                }
            }
            .padding(.horizontal, 6)
            .padding(.vertical, 6)
        }
        .navigationTitle("Off-Wrist Tip")
    }

    private func stepRow(_ num: String, _ text: String) -> some View {
        HStack(alignment: .top, spacing: 6) {
            Text(num)
                .font(.caption2.bold())
                .foregroundStyle(tealAccent)
            Text(text)
                .font(.caption2.weight(.medium))
                .foregroundStyle(.white)
                .fixedSize(horizontal: false, vertical: true)
        }
    }
}

private struct WatchLayoutPickerView: View {
    @Environment(\.dismiss) private var dismiss
    let defaultLayout: WatchControllerLayoutKind
    let vibrateOnPress: Bool
    @Binding var layoutOverride: WatchControllerLayoutKind?

    var body: some View {
        List {
            Button {
                if vibrateOnPress { WKInterfaceDevice.current().play(.click) }
                layoutOverride = nil
                dismiss()
            } label: {
                HStack {
                    VStack(alignment: .leading, spacing: 2) {
                        Text("Auto (Default)")
                            .font(.footnote.weight(.semibold))
                            .fixedSize(horizontal: false, vertical: true)
                        Text(defaultLayout.displayName)
                            .font(.caption2)
                            .foregroundStyle(.secondary)
                            .fixedSize(horizontal: false, vertical: true)
                    }
                    Spacer()
                    if layoutOverride == nil {
                        Image(systemName: "checkmark")
                            .font(.caption.bold())
                            .foregroundStyle(.teal)
                    }
                }
            }

            ForEach(WatchControllerLayoutKind.allCases) { kind in
                Button {
                    if vibrateOnPress { WKInterfaceDevice.current().play(.click) }
                    layoutOverride = kind
                    dismiss()
                } label: {
                    HStack {
                        Text(kind.displayName)
                            .font(.footnote)
                            .fixedSize(horizontal: false, vertical: true)
                        Spacer()
                        if layoutOverride == kind {
                            Image(systemName: "checkmark")
                                .font(.caption.bold())
                                .foregroundStyle(.teal)
                        }
                    }
                }
            }
        }
        .navigationTitle("Layout")
    }
}

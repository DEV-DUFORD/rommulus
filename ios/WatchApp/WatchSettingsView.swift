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
                            }
                        }
                    }

                    Toggle("Vibrate on Press", isOn: $vibrateOnPress)
                        .onChange(of: vibrateOnPress) { _, enabled in
                            if enabled {
                                WKInterfaceDevice.current().play(.click)
                            }
                        }

                    Toggle("Floating D-Pad", isOn: $floatingDPad)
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
                        }
                    }
                }

                if case .connected(let hostName, let hostPlatform) = client.state {
                    Section("Connection") {
                        VStack(alignment: .leading, spacing: 2) {
                            Text(hostName)
                                .font(.footnote.weight(.semibold))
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
            }
            .navigationTitle("Settings")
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
                        Text(defaultLayout.displayName)
                            .font(.caption2)
                            .foregroundStyle(.secondary)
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

import SwiftUI
import RomMulusCore

struct ControllerSettingsView: View {
    @StateObject private var vm: ControllerSettingsViewModel
    @StateObject private var gamepadManager = PhysicalGamepadManager()
    @EnvironmentObject private var gamepadNavigator: AppGamepadNavigator
    @Environment(\.dismiss) private var dismiss
    @State private var screenId = "ctrl-settings-\(UUID().uuidString)"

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
                    Text("No physical controller detected. Connect any MFi, PlayStation, Xbox, Backbone, or Switch controller via Bluetooth or USB-C.")
                        .font(.footnote)
                        .foregroundStyle(.secondary)
                } else {
                    ForEach(Array(gamepadManager.connectedControllers.enumerated()), id: \.offset) { idx, ctrl in
                        LabeledContent("Port \(idx + 1)", value: ctrl.vendorName ?? "Game Controller")
                    }
                }
            }

            Section("In-Game & Stream Pause Menu Shortcut") {
                Picker("Primary Button", selection: Binding(
                    get: { vm.pauseShortcut.primary },
                    set: {
                        var copy = vm.pauseShortcut
                        copy.primary = $0
                        vm.updatePauseShortcut(copy)
                    }
                )) {
                    Text("None").tag(Optional<GamepadButtonCode>.none)
                    ForEach(GamepadButtonCode.allCases, id: \.self) { code in
                        Text(code.displayLabel).tag(Optional(code))
                    }
                }

                Picker("Secondary Button (Hold Together)", selection: Binding(
                    get: { vm.pauseShortcut.secondary },
                    set: {
                        var copy = vm.pauseShortcut
                        copy.secondary = $0
                        vm.updatePauseShortcut(copy)
                    }
                )) {
                    Text("None").tag(Optional<GamepadButtonCode>.none)
                    ForEach(GamepadButtonCode.allCases, id: \.self) { code in
                        Text(code.displayLabel).tag(Optional(code))
                    }
                }

                LabeledContent("Active Shortcut", value: vm.pauseShortcut.summaryLabel)

                Button("Reset Shortcut to Default (L3 + R3)") {
                    vm.updatePauseShortcut(.default)
                }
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
                        ForEach(GamepadButtonCode.allCases, id: \.self) { button in
                            Text(button.displayLabel).tag(button)
                        }
                    }
                }

                Button("Reset \(vm.selectedCoreId) to Defaults", role: .destructive) {
                    vm.resetCurrentCore()
                }
            }
        }
        .navigationTitle("Controllers")
        .onAppear {
            gamepadNavigator.pushScreen(screenId) { dismiss() }
        }
        .onDisappear {
            gamepadNavigator.popScreen(screenId)
        }
    }
}

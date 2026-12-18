import SwiftUI
import UniformTypeIdentifiers
import RomMulusCore

struct BiosConfigurationView: View {
    @StateObject private var vm: BiosConfigurationViewModel
    @EnvironmentObject private var gamepadNavigator: AppGamepadNavigator
    @Environment(\.dismiss) private var dismiss
    @State private var showFileImporter = false
    @State private var screenId = "bios-\(UUID().uuidString)"

    init(container: AppContainer, initialSystem: BiosSystem = .segacd) {
        _vm = StateObject(wrappedValue: BiosConfigurationViewModel(container: container, initialSystem: initialSystem))
    }

    var body: some View {
        Form {
            Section("System") {
                Picker("System", selection: $vm.selectedSystem) {
                    ForEach(BiosSystem.allCases) { sys in
                        Text(sys.displayName).tag(sys)
                    }
                }
                .pickerStyle(.segmented)
                .onChange(of: vm.selectedSystem) { _ in
                    Task { await vm.load() }
                }
            }

            Section("Current Selection") {
                if let current = vm.currentSelection {
                    Label(current.fileName, systemImage: "checkmark.circle.fill")
                        .foregroundStyle(.green)
                } else {
                    Text("None selected (auto-selects from server on launch if available).")
                        .font(.footnote)
                        .foregroundStyle(.secondary)
                }

                Button {
                    showFileImporter = true
                } label: {
                    Label("Import BIOS File from Files…", systemImage: "folder.badge.plus")
                }
            }

            if let status = vm.statusMessage {
                Section {
                    Text(status).font(.footnote).foregroundStyle(.green)
                }
            }
            if let error = vm.errorMessage {
                Section {
                    Text(error).font(.footnote).foregroundStyle(.orange)
                }
            }

            Section("RomM Server Firmware") {
                if vm.isLoading {
                    ProgressView("Fetching firmware catalog…")
                } else if vm.entries.isEmpty {
                    Text("No matching firmware found on your RomM server for \(vm.selectedSystem.displayName).")
                        .font(.footnote)
                        .foregroundStyle(.secondary)
                } else {
                    ForEach(vm.entries) { entry in
                        Button {
                            Task { await vm.selectServerFirmware(entry.firmware) }
                        } label: {
                            HStack {
                                VStack(alignment: .leading, spacing: 3) {
                                    Text(entry.firmware.fileName)
                                        .font(.subheadline.weight(.medium))
                                        .foregroundStyle(.primary)
                                    HStack(spacing: 6) {
                                        if let region = entry.regionLabel {
                                            Text(region)
                                                .font(.caption2.bold())
                                                .foregroundStyle(.teal)
                                        }
                                        Text(ByteCountFormatter.string(fromByteCount: entry.firmware.sizeBytes, countStyle: .file))
                                            .font(.caption2)
                                            .foregroundStyle(.secondary)
                                    }
                                }
                                Spacer()
                                if entry.isSelected {
                                    Image(systemName: "checkmark.circle.fill").foregroundStyle(.green)
                                } else if entry.isCachedLocally {
                                    Image(systemName: "arrow.down.circle.fill").foregroundStyle(.secondary)
                                }
                            }
                        }
                    }
                }
            }
        }
        .navigationTitle("BIOS Configuration")
        .fileImporter(
            isPresented: $showFileImporter,
            allowedContentTypes: [.data, .item]
        ) { result in
            if case .success(let url) = result {
                vm.importLocalFile(url)
            }
        }
        .onAppear {
            gamepadNavigator.pushScreen(screenId) { dismiss() }
        }
        .onDisappear {
            gamepadNavigator.popScreen(screenId)
        }
        .task {
            await vm.load()
        }
    }
}

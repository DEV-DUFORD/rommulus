import SwiftUI
import RomMulusCore

struct LicensesView: View {
    @EnvironmentObject private var gamepadNavigator: AppGamepadNavigator
    @Environment(\.dismiss) private var dismiss
    @State private var screenId = "licenses-\(UUID().uuidString)"

    private var libretroNotices: String {
        guard let url = Bundle.main.url(forResource: "libretro", withExtension: "txt"),
              let text = try? String(contentsOf: url, encoding: .utf8) else {
            return "Libretro core license notices are bundled in app/src/main/assets/licenses/libretro.txt and third_party/cores/*/VENDORING.md."
        }
        return text
    }

    var body: some View {
        ScrollView {
            VStack(alignment: .leading, spacing: 16) {
                Text("RomMulus — GNU General Public License v3.0")
                    .font(.headline)
                Text("RomMulus is free, open-source software licensed under the GNU General Public License v3.0. Source code is available at https://github.com/DEV-DUFORD/rommulus.")
                    .font(.footnote)
                    .foregroundStyle(.secondary)

                Divider()

                Text("Vendored Libretro Cores")
                    .font(.headline)
                Text(libretroNotices)
                    .font(.system(.caption2, design: .monospaced))
                    .textSelection(.enabled)
            }
            .padding(16)
        }
        .navigationTitle("Licenses")
        .onAppear {
            gamepadNavigator.pushScreen(screenId) { dismiss() }
        }
        .onDisappear {
            gamepadNavigator.popScreen(screenId)
        }
    }
}

struct SaveQuarantineView: View {
    @StateObject private var vm: SaveQuarantineViewModel
    @EnvironmentObject private var gamepadNavigator: AppGamepadNavigator
    @Environment(\.dismiss) private var dismiss
    @State private var screenId = "quarantine-\(UUID().uuidString)"

    init(container: AppContainer) {
        _vm = StateObject(wrappedValue: SaveQuarantineViewModel(container: container))
    }

    var body: some View {
        List {
            if vm.files.isEmpty {
                Text("No quarantined save backups. Whenever you resolve a save conflict or start fresh over an existing save, a safety copy is stored here.")
                    .font(.footnote)
                    .foregroundStyle(.secondary)
            } else {
                ForEach(vm.files, id: \.path) { url in
                    HStack {
                        VStack(alignment: .leading, spacing: 3) {
                            Text(url.lastPathComponent)
                                .font(.footnote.monospaced())
                            if let attrs = try? FileManager.default.attributesOfItem(atPath: url.path),
                               let size = attrs[.size] as? Int64 {
                                Text(ByteCountFormatter.string(fromByteCount: size, countStyle: .file))
                                    .font(.caption2)
                                    .foregroundStyle(.secondary)
                            }
                        }
                        Spacer()
                        Button(role: .destructive) {
                            vm.delete(url)
                        } label: {
                            Image(systemName: "trash")
                        }
                    }
                }
            }
        }
        .navigationTitle("Save Quarantine")
        .onAppear {
            vm.reload()
            gamepadNavigator.pushScreen(screenId) { dismiss() }
        }
        .onDisappear {
            gamepadNavigator.popScreen(screenId)
        }
    }
}

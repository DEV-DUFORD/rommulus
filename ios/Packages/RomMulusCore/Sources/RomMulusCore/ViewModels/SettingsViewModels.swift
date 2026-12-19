import Foundation

@MainActor
public final class BiosConfigurationViewModel: ObservableObject {
    @Published public var selectedSystem: BiosSystem = .segacd
    @Published public var entries: [BiosCatalogEntry] = []
    @Published public var currentSelection: BiosSelection?
    @Published public var isLoading: Bool = false
    @Published public var statusMessage: String?
    @Published public var errorMessage: String?

    private let container: AppContainer

    public init(container: AppContainer, initialSystem: BiosSystem = .segacd) {
        self.container = container
        self.selectedSystem = initialSystem
        self.currentSelection = container.firmwareRepository.currentSelection(for: initialSystem)
    }

    public func load() async {
        isLoading = true
        errorMessage = nil
        statusMessage = nil
        currentSelection = container.firmwareRepository.currentSelection(for: selectedSystem)
        defer { isLoading = false }

        switch await container.firmwareRepository.fetchCatalog(origin: container.origin, system: selectedSystem) {
        case .success(let list):
            entries = list
        case .failure(.authExpired):
            container.logout()
        case .failure:
            entries = []
            errorMessage = "Could not fetch firmware list from server. You can still import a BIOS file locally."
        }
    }

    public func selectServerFirmware(_ firmware: FirmwareInfo) async {
        isLoading = true
        errorMessage = nil
        defer { isLoading = false }

        switch await container.firmwareRepository.downloadAndSelect(origin: container.origin, system: selectedSystem, firmware: firmware) {
        case .success:
            statusMessage = "Selected \(firmware.fileName)."
            await load()
        case .failure(.authExpired):
            container.logout()
        case .failure(let err):
            errorMessage = "Failed to download BIOS: \(err)"
        }
    }

    public func importLocalFile(_ url: URL) {
        do {
            let selection = try container.firmwareRepository.importLocalBios(system: selectedSystem, sourceURL: url)
            currentSelection = selection
            statusMessage = "Imported \(selection.fileName)."
            errorMessage = nil
        } catch {
            errorMessage = "Import failed: \(error.localizedDescription)"
        }
    }
}

@MainActor
public final class ControllerSettingsViewModel: ObservableObject {
    @Published public var selectedCoreId: String
    @Published public var mapping: CoreControllerMapping
    @Published public var pauseShortcut: StreamPauseShortcut

    private let container: AppContainer

    public init(container: AppContainer, coreId: String = "snes9x") {
        self.container = container
        self.selectedCoreId = coreId
        self.mapping = container.storage.controllerMapping(forCoreId: coreId)
        self.pauseShortcut = container.storage.streamPauseShortcut
    }

    public func selectCore(_ coreId: String) {
        selectedCoreId = coreId
        mapping = container.storage.controllerMapping(forCoreId: coreId)
    }

    public func setBinding(control: CoreControlId, button: GamepadButtonCode) {
        mapping.bindings[control] = button
        container.storage.saveControllerMapping(mapping)
    }

    public func resetCurrentCore() {
        container.storage.resetControllerMapping(forCoreId: selectedCoreId)
        mapping = container.storage.controllerMapping(forCoreId: selectedCoreId)
    }

    public func updatePauseShortcut(_ shortcut: StreamPauseShortcut) {
        pauseShortcut = shortcut
        container.storage.streamPauseShortcut = shortcut
    }
}

@MainActor
public final class SaveQuarantineViewModel: ObservableObject {
    @Published public var files: [URL] = []

    private let container: AppContainer

    public init(container: AppContainer) {
        self.container = container
        reload()
    }

    public func reload() {
        files = container.saveSyncCoordinator.quarantinedFiles()
    }

    public func delete(_ url: URL) {
        container.saveSyncCoordinator.deleteQuarantinedFile(url)
        reload()
    }
}

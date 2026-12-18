import Foundation
import CoreBluetooth

/// Runs on Apple Watch to discover all running nearby RomMulus iPhone/iPad hosts directly
/// over Bluetooth Low Energy (`CoreBluetooth`), trigger their pairing prompts, lock onto
/// whichever host accepts, and stream 4-byte RetroPad button masks at low latency.
@MainActor
public final class WatchControllerClient: NSObject, ObservableObject {
    public enum ConnectionState: Equatable {
        case disconnected
        case searching(discoveredHosts: Int)
        case reconnecting(hostName: String, hostPlatform: String)
        case connected(hostName: String, hostPlatform: String)
    }

    @Published public private(set) var state: ConnectionState = .disconnected
    @Published public private(set) var activeGame: WatchGameContext?
    @Published public private(set) var statusMessage: String?
    /// 1-based player port currently assigned to this Apple Watch (`1...availablePorts`).
    @Published public private(set) var assignedPort: Int = 1
    /// Total selectable player ports reported by the connected host (`1...4`).
    @Published public private(set) var availablePorts: Int = 1

    private let watchName: String
    private let watchModel: String
    private let bleQueue = DispatchQueue(label: "com.devduford.rommulus.watchbleclient", qos: .userInteractive)

    private var centralManager: CBCentralManager?
    private var wantScan = false
    private var userInitiatedDisconnect = false
    private var keepaliveTimer: Timer?
    private var reconnectTimeoutTask: Task<Void, Never>?
    private var lastHostName: String?
    private var lastHostPlatform: String?

    private final class CandidatePeripheral {
        let id: UUID
        let peripheral: CBPeripheral
        var inputChar: CBCharacteristic?
        var controlToHostChar: CBCharacteristic?
        var controlToWatchChar: CBCharacteristic?
        var didSendPairRequest = false

        init(peripheral: CBPeripheral) {
            self.id = peripheral.identifier
            self.peripheral = peripheral
        }
    }

    private var candidates: [UUID: CandidatePeripheral] = [:]
    private var activePeer: CandidatePeripheral?
    private var lastSentMask: UInt32 = 0

    private let serviceUUID = CBUUID(string: WatchRemoteService.bleServiceUUID)
    private let inputCharUUID = CBUUID(string: WatchRemoteService.bleInputCharUUID)
    private let controlToHostUUID = CBUUID(string: WatchRemoteService.bleControlToHostCharUUID)
    private let controlToWatchUUID = CBUUID(string: WatchRemoteService.bleControlToWatchCharUUID)

    public init(watchName: String, watchModel: String) {
        self.watchName = watchName
        self.watchModel = watchModel
        super.init()
    }

    /// Starts scanning via BLE and sends pairing prompts to every nearby running RomMulus iPhone/iPad.
    public func startConnecting() {
        userInitiatedDisconnect = false
        cancelAll()
        statusMessage = nil
        wantScan = true
        state = .searching(discoveredHosts: 0)

        if centralManager == nil {
            centralManager = CBCentralManager(delegate: self, queue: bleQueue)
        } else if centralManager?.state == .poweredOn {
            beginScan()
        }
    }

    /// Cancels scanning or disconnects from the paired host cleanly.
    public func disconnect() {
        userInitiatedDisconnect = true
        if let active = activePeer {
            sendInputMask(0, force: true)
            sendControl(.disconnect, to: active)
        }
        for cand in candidates.values {
            sendControl(.disconnect, to: cand)
        }
        cancelAll()
        statusMessage = nil
    }

    /// Streams the current RetroPad button bitmask (4 bytes via writeWithoutResponse).
    public func sendInputMask(_ mask: UInt32, force: Bool = false) {
        guard let active = activePeer, let inputChar = active.inputChar else { return }
        guard force || mask != lastSentMask else { return }
        lastSentMask = mask
        var le = mask.littleEndian
        let data = Data(bytes: &le, count: MemoryLayout<UInt32>.size)
        let writeType: CBCharacteristicWriteType =
            inputChar.properties.contains(.writeWithoutResponse) ? .withoutResponse : .withResponse
        active.peripheral.writeValue(data, for: inputChar, type: writeType)
    }

    /// Releases all held buttons immediately (e.g. when the user lowers their wrist).
    public func releaseAllInputs() {
        sendInputMask(0, force: true)
    }

    /// Sends a Pause Menu trigger to the connected host.
    public func sendPause() {
        guard let active = activePeer else { return }
        sendControl(.pausePressed, to: active)
    }

    /// Requests the host to assign this Watch to a specific 1-based player port (`1...availablePorts`).
    public func setAssignedPort(_ port: Int) {
        let clamped = min(max(1, port), availablePorts)
        assignedPort = clamped
        guard let active = activePeer else { return }
        sendControl(.setAssignedPort(port: clamped), to: active)
    }

    // MARK: - BLE Discovery & Handshake

    private func beginScan() {
        guard wantScan, let cm = centralManager, cm.state == .poweredOn else { return }
        cm.scanForPeripherals(
            withServices: [serviceUUID],
            options: [CBCentralManagerScanOptionAllowDuplicatesKey: false]
        )
    }

    private func sendControl(_ message: WatchRemoteMessage, to peer: CandidatePeripheral) {
        guard let char = peer.controlToHostChar,
              let data = try? JSONEncoder().encode(message) else { return }
        peer.peripheral.writeValue(data, for: char, type: .withResponse)
    }

    private func trySendPairRequest(for peer: CandidatePeripheral) {
        guard !peer.didSendPairRequest,
              peer.controlToHostChar != nil,
              peer.controlToWatchChar?.isNotifying == true else { return }
        peer.didSendPairRequest = true
        sendControl(.pairRequest(watchName: watchName, watchModel: watchModel), to: peer)
    }

    private func handleIncomingMessage(_ msg: WatchRemoteMessage, from peerId: UUID) {
        if let active = activePeer, active.id == peerId {
            switch msg {
            case .pairAccepted(let hostName, let hostPlatform, let game):
                reconnectTimeoutTask?.cancel()
                reconnectTimeoutTask = nil
                lastHostName = hostName
                lastHostPlatform = hostPlatform
                activeGame = game
                statusMessage = nil
                state = .connected(hostName: hostName, hostPlatform: hostPlatform)
                startKeepalive()
            case .gameContextChanged(let game):
                activeGame = game
                if game == nil {
                    lastSentMask = 0
                }
            case .portConfig(let assigned, let available):
                availablePorts = min(4, max(1, available))
                assignedPort = min(max(1, assigned), availablePorts)
            case .disconnect:
                userInitiatedDisconnect = true
                statusMessage = "Host disconnected"
                cancelAll()
            default:
                break
            }
            return
        }

        guard case .searching = state, let cand = candidates[peerId] else { return }
        switch msg {
        case .pairAccepted(let hostName, let hostPlatform, let game):
            promoteCandidate(cand, hostName: hostName, hostPlatform: hostPlatform, activeGame: game)
        case .pairRejected(let reason):
            centralManager?.cancelPeripheralConnection(cand.peripheral)
            candidates.removeValue(forKey: peerId)
            statusMessage = reason
            state = .searching(discoveredHosts: candidates.count)
        case .disconnect:
            centralManager?.cancelPeripheralConnection(cand.peripheral)
            candidates.removeValue(forKey: peerId)
            state = .searching(discoveredHosts: candidates.count)
        default:
            break
        }
    }

    private func promoteCandidate(
        _ winner: CandidatePeripheral,
        hostName: String,
        hostPlatform: String,
        activeGame: WatchGameContext?
    ) {
        wantScan = false
        centralManager?.stopScan()

        // Dismiss pairing prompts on any other discovered hosts cleanly.
        for (otherId, other) in candidates where otherId != winner.id {
            sendControl(.disconnect, to: other)
            centralManager?.cancelPeripheralConnection(other.peripheral)
        }
        candidates.removeAll()

        activePeer = winner
        lastHostName = hostName
        lastHostPlatform = hostPlatform
        lastSentMask = 0
        self.activeGame = activeGame
        statusMessage = nil
        state = .connected(hostName: hostName, hostPlatform: hostPlatform)
        startKeepalive()
    }

    private func startKeepalive() {
        keepaliveTimer?.invalidate()
        keepaliveTimer = Timer.scheduledTimer(withTimeInterval: 4.0, repeats: true) { [weak self] _ in
            Task { @MainActor [weak self] in
                guard let self, case .connected = self.state else { return }
                // Send a lightweight 4-byte writeWithoutResponse of the current mask so the BLE
                // link stays active and avoids idle supervision timeouts without waking ATT ACKs.
                self.sendInputMask(self.lastSentMask, force: true)
            }
        }
    }

    private func attemptSeamlessReconnect(_ peer: CandidatePeripheral) {
        guard let cm = centralManager, cm.state == .poweredOn else {
            statusMessage = "Disconnected from host"
            cancelAll()
            return
        }
        keepaliveTimer?.invalidate()
        keepaliveTimer = nil
        peer.didSendPairRequest = false
        peer.inputChar = nil
        peer.controlToHostChar = nil
        peer.controlToWatchChar = nil
        lastSentMask = 0
        state = .reconnecting(
            hostName: lastHostName ?? "RomMulus",
            hostPlatform: lastHostPlatform ?? "iOS"
        )
        cm.connect(peer.peripheral, options: nil)

        reconnectTimeoutTask?.cancel()
        reconnectTimeoutTask = Task { @MainActor [weak self] in
            try? await Task.sleep(nanoseconds: 15_000_000_000)
            guard !Task.isCancelled, let self, case .reconnecting = self.state else { return }
            self.statusMessage = "Connection lost"
            self.cancelAll()
        }
    }

    private func cancelAll() {
        keepaliveTimer?.invalidate()
        keepaliveTimer = nil
        reconnectTimeoutTask?.cancel()
        reconnectTimeoutTask = nil
        wantScan = false
        centralManager?.stopScan()
        for cand in candidates.values {
            centralManager?.cancelPeripheralConnection(cand.peripheral)
        }
        candidates.removeAll()
        if let active = activePeer {
            centralManager?.cancelPeripheralConnection(active.peripheral)
            activePeer = nil
        }
        lastHostName = nil
        lastHostPlatform = nil
        activeGame = nil
        assignedPort = 1
        availablePorts = 1
        lastSentMask = 0
        state = .disconnected
    }
}

extension WatchControllerClient: CBCentralManagerDelegate {
    nonisolated public func centralManagerDidUpdateState(_ central: CBCentralManager) {
        let cbState = central.state
        Task { @MainActor [weak self] in
            guard let self else { return }
            switch cbState {
            case .poweredOn:
                self.beginScan()
            case .unauthorized:
                self.statusMessage = "Bluetooth permission denied"
                self.cancelAll()
            case .poweredOff:
                self.statusMessage = "Bluetooth is turned off"
                self.cancelAll()
            case .unsupported:
                self.statusMessage = "Bluetooth unsupported"
                self.cancelAll()
            default:
                break
            }
        }
    }

    nonisolated public func centralManager(
        _ central: CBCentralManager,
        didDiscover peripheral: CBPeripheral,
        advertisementData: [String: Any],
        rssi RSSI: NSNumber
    ) {
        Task { @MainActor [weak self] in
            guard let self, case .searching = self.state else { return }
            let id = peripheral.identifier
            guard self.candidates[id] == nil else { return }
            let cand = CandidatePeripheral(peripheral: peripheral)
            self.candidates[id] = cand
            peripheral.delegate = self
            self.centralManager?.connect(peripheral, options: nil)
            self.state = .searching(discoveredHosts: self.candidates.count)
        }
    }

    nonisolated public func centralManager(_ central: CBCentralManager, didConnect peripheral: CBPeripheral) {
        Task { @MainActor [weak self] in
            guard let self else { return }
            peripheral.discoverServices([self.serviceUUID])
        }
    }

    nonisolated public func centralManager(
        _ central: CBCentralManager,
        didFailToConnect peripheral: CBPeripheral,
        error: Error?
    ) {
        let id = peripheral.identifier
        Task { @MainActor [weak self] in
            guard let self else { return }
            self.candidates.removeValue(forKey: id)
            if case .searching = self.state {
                self.state = .searching(discoveredHosts: self.candidates.count)
            }
        }
    }

    nonisolated public func centralManager(
        _ central: CBCentralManager,
        didDisconnectPeripheral peripheral: CBPeripheral,
        error: Error?
    ) {
        let id = peripheral.identifier
        Task { @MainActor [weak self] in
            guard let self else { return }
            if let active = self.activePeer, active.id == id {
                if self.userInitiatedDisconnect {
                    self.cancelAll()
                } else {
                    self.attemptSeamlessReconnect(active)
                }
                return
            }
            if self.candidates.removeValue(forKey: id) != nil {
                if case .searching = self.state {
                    self.state = .searching(discoveredHosts: self.candidates.count)
                }
            }
        }
    }
}

extension WatchControllerClient: CBPeripheralDelegate {
    nonisolated public func peripheral(_ peripheral: CBPeripheral, didDiscoverServices error: Error?) {
        guard error == nil, let services = peripheral.services else { return }
        Task { @MainActor [weak self] in
            guard let self else { return }
            for service in services where service.uuid == self.serviceUUID {
                peripheral.discoverCharacteristics(
                    [self.inputCharUUID, self.controlToHostUUID, self.controlToWatchUUID],
                    for: service
                )
            }
        }
    }

    nonisolated public func peripheral(
        _ peripheral: CBPeripheral,
        didDiscoverCharacteristicsFor service: CBService,
        error: Error?
    ) {
        guard error == nil, let chars = service.characteristics else { return }
        let id = peripheral.identifier
        Task { @MainActor [weak self] in
            guard let self, let peer = self.candidates[id] ?? (self.activePeer?.id == id ? self.activePeer : nil) else { return }
            for char in chars {
                switch char.uuid {
                case self.inputCharUUID:
                    peer.inputChar = char
                case self.controlToHostUUID:
                    peer.controlToHostChar = char
                case self.controlToWatchUUID:
                    peer.controlToWatchChar = char
                    peripheral.setNotifyValue(true, for: char)
                default:
                    break
                }
            }
            self.trySendPairRequest(for: peer)
        }
    }

    nonisolated public func peripheral(
        _ peripheral: CBPeripheral,
        didUpdateNotificationStateFor characteristic: CBCharacteristic,
        error: Error?
    ) {
        guard error == nil else { return }
        let id = peripheral.identifier
        Task { @MainActor [weak self] in
            guard let self, let peer = self.candidates[id] ?? (self.activePeer?.id == id ? self.activePeer : nil) else { return }
            if characteristic.uuid == self.controlToWatchUUID && characteristic.isNotifying {
                self.trySendPairRequest(for: peer)
            }
        }
    }

    nonisolated public func peripheral(
        _ peripheral: CBPeripheral,
        didUpdateValueFor characteristic: CBCharacteristic,
        error: Error?
    ) {
        guard error == nil, let data = characteristic.value else { return }
        let id = peripheral.identifier
        Task { @MainActor [weak self] in
            guard let self, let msg = WatchRemoteMessage.decodeLine(data) else { return }
            self.handleIncomingMessage(msg, from: id)
        }
    }
}

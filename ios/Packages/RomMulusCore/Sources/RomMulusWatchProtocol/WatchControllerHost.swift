import Foundation
import CoreBluetooth

/// Pending connection request from an Apple Watch waiting for the user to approve or decline.
public struct WatchPairRequest: Identifiable, Equatable {
    public let id: UUID
    public let watchName: String
    public let watchModel: String
}

/// Runs inside iPhone and iPad RomMulus hosts to advertise a BLE GATT controller service
/// (`CoreBluetooth`), prompt the user when an Apple Watch requests pairing, broadcast the
/// active game layout, and receive low-latency RetroPad button bitmasks.
@MainActor
public final class WatchControllerHost: NSObject, ObservableObject {
    @Published public private(set) var isAdvertising: Bool = false
    @Published public private(set) var pendingPairRequest: WatchPairRequest?
    @Published public private(set) var connectedWatchName: String?
    /// Latest RetroPad button bitmask streamed from the Watch (non-Published so 60Hz/BLE
    /// button updates never trigger SwiftUI view-tree invalidations).
    public private(set) var currentRetroPadMask: UInt32 = 0
    /// 1-based player port assigned to the connected Apple Watch (`1...availablePorts`, max 4).
    @Published public private(set) var assignedPort: Int = 1
    /// Total available player ports (`min(4, max(1, physicalControllerCount + 1))`).
    @Published public private(set) var availablePorts: Int = 1

    private let hostName: String
    private let hostPlatform: String
    private var activeGameContext: WatchGameContext?
    private var pendingPauseTrigger: Bool = false

    #if os(iOS) || os(macOS)
    private let bleQueue = DispatchQueue(label: "com.devduford.rommulus.watchblehost", qos: .userInteractive)
    private var peripheralManager: CBPeripheralManager?
    private var controlToWatchChar: CBMutableCharacteristic?
    private var shouldAdvertise = false
    private var serviceAdded = false

    private final class PendingCentral {
        let id: UUID
        let central: CBCentral
        let watchName: String
        let watchModel: String

        init(central: CBCentral, watchName: String, watchModel: String) {
            self.id = central.identifier
            self.central = central
            self.watchName = watchName
            self.watchModel = watchModel
        }
    }

    private var pendingCentrals: [UUID: PendingCentral] = [:]
    private var approvedCentralIds: Set<UUID> = []
    private var activeCentral: CBCentral?
    private var outboundQueue: [(Data, CBCentral)] = []
    #endif

    public init(hostName: String, hostPlatform: String) {
        self.hostName = hostName
        self.hostPlatform = hostPlatform
        super.init()
    }

    public var isConnected: Bool {
        connectedWatchName != nil
    }

    public func startAdvertising() {
        #if os(iOS) || os(macOS)
        shouldAdvertise = true
        if peripheralManager == nil {
            peripheralManager = CBPeripheralManager(delegate: self, queue: bleQueue)
        } else if peripheralManager?.state == .poweredOn {
            setupServiceAndAdvertiseIfNeeded()
        }
        #endif
    }

    public func stopAdvertising() {
        #if os(iOS) || os(macOS)
        shouldAdvertise = false
        disconnectWatch()
        pendingCentrals.removeAll()
        pendingPairRequest = nil
        outboundQueue.removeAll()
        peripheralManager?.stopAdvertising()
        isAdvertising = false
        #endif
    }

    /// Approves the currently displayed Watch pairing prompt.
    public func approvePendingPair() {
        #if os(iOS) || os(macOS)
        guard let req = pendingPairRequest,
              let pending = pendingCentrals.removeValue(forKey: req.id) else {
            pendingPairRequest = nil
            return
        }
        pendingPairRequest = nil

        if let existing = activeCentral, existing.identifier != pending.central.identifier {
            enqueueNotify(.disconnect, to: existing)
        }

        activeCentral = pending.central
        approvedCentralIds.insert(pending.central.identifier)
        connectedWatchName = pending.watchName
        currentRetroPadMask = 0
        peripheralManager?.setDesiredConnectionLatency(.low, for: pending.central)

        enqueueNotify(
            .pairAccepted(
                hostName: hostName,
                hostPlatform: hostPlatform,
                activeGame: activeGameContext
            ),
            to: pending.central
        )
        enqueueNotify(
            .portConfig(assignedPort: assignedPort, availablePorts: availablePorts),
            to: pending.central
        )
        advanceNextPendingPromptIfNeeded()
        #endif
    }

    /// Rejects the currently displayed Watch pairing prompt.
    public func rejectPendingPair() {
        #if os(iOS) || os(macOS)
        guard let req = pendingPairRequest,
              let pending = pendingCentrals.removeValue(forKey: req.id) else {
            pendingPairRequest = nil
            return
        }
        pendingPairRequest = nil
        enqueueNotify(.pairRejected(reason: "Declined on \(hostName)"), to: pending.central)
        advanceNextPendingPromptIfNeeded()
        #endif
    }

    /// Disconnects the currently paired Watch.
    public func disconnectWatch() {
        #if os(iOS) || os(macOS)
        if let central = activeCentral {
            approvedCentralIds.remove(central.identifier)
            enqueueNotify(.disconnect, to: central)
            activeCentral = nil
        }
        #endif
        connectedWatchName = nil
        currentRetroPadMask = 0
        pendingPauseTrigger = false
    }

    /// Updates the currently running game (or `nil` when back in menus) and pushes the layout to the Watch.
    public func setActiveGame(_ context: WatchGameContext?) {
        activeGameContext = context
        if context == nil {
            currentRetroPadMask = 0
            pendingPauseTrigger = false
        }
        #if os(iOS) || os(macOS)
        if let central = activeCentral {
            enqueueNotify(.gameContextChanged(activeGame: context), to: central)
        }
        #endif
    }

    /// Updates the number of connected physical gamepads so available ports stay `1...min(4, physical + 1)`.
    public func updatePhysicalControllerCount(_ physicalCount: Int) {
        let newAvailable = min(4, max(1, physicalCount + 1))
        let newAssigned = min(max(1, assignedPort), newAvailable)
        let changed = (newAvailable != availablePorts) || (newAssigned != assignedPort)
        guard changed else { return }
        if newAvailable != availablePorts { availablePorts = newAvailable }
        if newAssigned != assignedPort { assignedPort = newAssigned }
        #if os(iOS) || os(macOS)
        if let central = activeCentral {
            enqueueNotify(.portConfig(assignedPort: assignedPort, availablePorts: availablePorts), to: central)
        }
        #endif
    }

    /// Assigns the Watch to a 1-based player port (`1...availablePorts`).
    public func setAssignedPort(_ port: Int) {
        let clamped = min(max(1, port), availablePorts)
        if clamped != assignedPort {
            assignedPort = clamped
        }
        #if os(iOS) || os(macOS)
        if let central = activeCentral {
            enqueueNotify(.portConfig(assignedPort: assignedPort, availablePorts: availablePorts), to: central)
        }
        #endif
    }

    /// Consumes a single-shot Pause request sent from the Watch (returns true once per press).
    public func consumePauseRequest() -> Bool {
        guard pendingPauseTrigger else { return false }
        pendingPauseTrigger = false
        return true
    }

    #if os(iOS) || os(macOS)
    private func setupServiceAndAdvertiseIfNeeded() {
        guard shouldAdvertise, let pm = peripheralManager, pm.state == .poweredOn else { return }

        let serviceUUID = CBUUID(string: WatchRemoteService.bleServiceUUID)
        if !serviceAdded {
            let inputChar = CBMutableCharacteristic(
                type: CBUUID(string: WatchRemoteService.bleInputCharUUID),
                properties: [.writeWithoutResponse, .write],
                value: nil,
                permissions: [.writeable]
            )
            let controlToHostChar = CBMutableCharacteristic(
                type: CBUUID(string: WatchRemoteService.bleControlToHostCharUUID),
                properties: [.write],
                value: nil,
                permissions: [.writeable]
            )
            let controlToWatch = CBMutableCharacteristic(
                type: CBUUID(string: WatchRemoteService.bleControlToWatchCharUUID),
                properties: [.notify],
                value: nil,
                permissions: [.readable]
            )
            controlToWatchChar = controlToWatch

            let service = CBMutableService(type: serviceUUID, primary: true)
            service.characteristics = [inputChar, controlToHostChar, controlToWatch]
            pm.add(service)
            serviceAdded = true
        }

        if !pm.isAdvertising {
            pm.startAdvertising([
                CBAdvertisementDataServiceUUIDsKey: [serviceUUID],
                CBAdvertisementDataLocalNameKey: hostName,
            ])
        }
    }

    private func enqueueNotify(_ message: WatchRemoteMessage, to central: CBCentral) {
        guard let data = try? JSONEncoder().encode(message) else { return }
        outboundQueue.append((data, central))
        flushOutboundQueue()
    }

    private func flushOutboundQueue() {
        guard let pm = peripheralManager, let char = controlToWatchChar else { return }
        while !outboundQueue.isEmpty {
            let (data, central) = outboundQueue[0]
            let sent = pm.updateValue(data, for: char, onSubscribedCentrals: [central])
            if sent {
                outboundQueue.removeFirst()
            } else {
                // BLE transmit buffer full; will resume in peripheralManagerIsReady(toUpdateSubscribers:).
                break
            }
        }
    }

    private func handleControlMessage(_ msg: WatchRemoteMessage, from central: CBCentral) {
        let id = central.identifier
        if activeCentral?.identifier == id {
            switch msg {
            case .inputState(let mask):
                currentRetroPadMask = mask
            case .pausePressed:
                pendingPauseTrigger = true
            case .setAssignedPort(let port):
                setAssignedPort(port)
            case .disconnect:
                approvedCentralIds.remove(id)
                activeCentral = nil
                connectedWatchName = nil
                currentRetroPadMask = 0
                pendingPauseTrigger = false
            case .pairRequest:
                peripheralManager?.setDesiredConnectionLatency(.low, for: central)
                enqueueNotify(
                    .pairAccepted(hostName: hostName, hostPlatform: hostPlatform, activeGame: activeGameContext),
                    to: central
                )
                enqueueNotify(
                    .portConfig(assignedPort: assignedPort, availablePorts: availablePorts),
                    to: central
                )
            case .ping:
                break
            default:
                break
            }
            return
        }

        switch msg {
        case .pairRequest(let watchName, let watchModel):
            let cleanName = watchName.isEmpty ? "Apple Watch" : watchName
            let cleanModel = watchModel.isEmpty ? "Apple Watch" : watchModel
            // If this Watch was already approved in the current session and only suffered a brief
            // BLE hiccup or wrist-down sleep, restore the session seamlessly without re-prompting.
            if approvedCentralIds.contains(id) {
                activeCentral = central
                connectedWatchName = cleanName
                currentRetroPadMask = 0
                peripheralManager?.setDesiredConnectionLatency(.low, for: central)
                enqueueNotify(
                    .pairAccepted(hostName: hostName, hostPlatform: hostPlatform, activeGame: activeGameContext),
                    to: central
                )
                enqueueNotify(
                    .portConfig(assignedPort: assignedPort, availablePorts: availablePorts),
                    to: central
                )
                return
            }
            pendingCentrals[id] = PendingCentral(central: central, watchName: cleanName, watchModel: cleanModel)
            if pendingPairRequest == nil {
                pendingPairRequest = WatchPairRequest(id: id, watchName: cleanName, watchModel: cleanModel)
            }
        case .disconnect:
            approvedCentralIds.remove(id)
            handleCentralDisconnected(id: id)
        default:
            break
        }
    }

    private func handleCentralDisconnected(id: UUID) {
        outboundQueue.removeAll { $0.1.identifier == id }
        if activeCentral?.identifier == id {
            activeCentral = nil
            connectedWatchName = nil
            currentRetroPadMask = 0
            pendingPauseTrigger = false
        }
        if pendingCentrals.removeValue(forKey: id) != nil {
            if pendingPairRequest?.id == id {
                pendingPairRequest = nil
                advanceNextPendingPromptIfNeeded()
            }
        }
    }

    private func advanceNextPendingPromptIfNeeded() {
        guard pendingPairRequest == nil,
              let next = pendingCentrals.values.first else { return }
        pendingPairRequest = WatchPairRequest(id: next.id, watchName: next.watchName, watchModel: next.watchModel)
    }
    #endif
}

#if os(iOS) || os(macOS)
extension WatchControllerHost: CBPeripheralManagerDelegate {
    nonisolated public func peripheralManagerDidUpdateState(_ peripheral: CBPeripheralManager) {
        let state = peripheral.state
        Task { @MainActor [weak self] in
            guard let self else { return }
            if state == .poweredOn {
                self.setupServiceAndAdvertiseIfNeeded()
            } else {
                self.isAdvertising = false
            }
        }
    }

    nonisolated public func peripheralManagerDidStartAdvertising(_ peripheral: CBPeripheralManager, error: Error?) {
        let ok = (error == nil)
        Task { @MainActor [weak self] in
            self?.isAdvertising = ok
        }
    }

    nonisolated public func peripheralManager(
        _ peripheral: CBPeripheralManager,
        didReceiveWrite requests: [CBATTRequest]
    ) {
        let inputUUID = CBUUID(string: WatchRemoteService.bleInputCharUUID)
        let controlUUID = CBUUID(string: WatchRemoteService.bleControlToHostCharUUID)

        var inputUpdates: [(UUID, UInt32)] = []
        var controlPayloads: [(CBCentral, Data)] = []

        for req in requests {
            if req.characteristic.uuid == inputUUID, let data = req.value, data.count >= 4 {
                let mask = data.withUnsafeBytes { $0.loadUnaligned(as: UInt32.self).littleEndian }
                inputUpdates.append((req.central.identifier, mask))
            } else if req.characteristic.uuid == controlUUID, let data = req.value {
                controlPayloads.append((req.central, data))
            }
        }
        // CoreBluetooth contract: respond ONCE for the first request in the batch.
        if let first = requests.first {
            peripheral.respond(to: first, withResult: .success)
        }

        Task { @MainActor [weak self] in
            guard let self else { return }
            for (centralId, mask) in inputUpdates {
                if self.activeCentral?.identifier == centralId {
                    self.currentRetroPadMask = mask
                }
            }
            for (central, data) in controlPayloads {
                if let msg = WatchRemoteMessage.decodeLine(data) {
                    self.handleControlMessage(msg, from: central)
                }
            }
        }
    }

    nonisolated public func peripheralManager(
        _ peripheral: CBPeripheralManager,
        central: CBCentral,
        didUnsubscribeFrom characteristic: CBCharacteristic
    ) {
        let id = central.identifier
        Task { @MainActor [weak self] in
            self?.handleCentralDisconnected(id: id)
        }
    }

    nonisolated public func peripheralManagerIsReady(toUpdateSubscribers peripheral: CBPeripheralManager) {
        Task { @MainActor [weak self] in
            self?.flushOutboundQueue()
        }
    }
}
#endif

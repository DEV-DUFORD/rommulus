import XCTest
@testable import RomMulusCore
@testable import RomMulusWatchProtocol

final class WatchRemoteProtocolTests: XCTestCase {

    func testWatchMessageRoundTripsAndTitleTruncation() throws {
        let longTitle = String(repeating: "A", count: 80)
        let ctx = WatchGameContext(title: longTitle, platformSlug: "gba", layoutKind: .gba)
        XCTAssertEqual(ctx.title.count, 48, "Game title must stay bounded for single-packet BLE notifications")

        let messages: [WatchRemoteMessage] = [
            .pairRequest(watchName: "Test Watch", watchModel: "Apple Watch"),
            .pairAccepted(hostName: "Test iPad", hostPlatform: "iPadOS", activeGame: ctx),
            .gameContextChanged(activeGame: nil),
            .portConfig(assignedPort: 2, availablePorts: 3),
            .setAssignedPort(port: 2),
            .inputState(retroPadMask: WatchRetroPadBit.mask(for: WatchRetroPadBit.a) | WatchRetroPadBit.mask(for: WatchRetroPadBit.right)),
            .pausePressed,
            .disconnect,
        ]

        for msg in messages {
            let line = try XCTUnwrap(msg.encodeLine())
            let decoded = WatchRemoteMessage.decodeLine(line.dropLast())
            XCTAssertEqual(decoded, msg)
        }
    }

    func testLayoutResolutionAndRetroPadToW3CMapping() {
        XCTAssertEqual(WatchControllerLayoutKind.resolve(platformSlug: "gb", isStreaming: false), .twoButton)
        XCTAssertEqual(WatchControllerLayoutKind.resolve(platformSlug: "gba", isStreaming: false), .gba)
        XCTAssertEqual(WatchControllerLayoutKind.resolve(platformSlug: "snes", isStreaming: false), .fourButton)
        XCTAssertEqual(WatchControllerLayoutKind.resolve(platformSlug: "genesis", isStreaming: false), .sixButton)
        XCTAssertEqual(WatchControllerLayoutKind.resolve(platformSlug: "gc", isStreaming: true), .streaming)

        let mask = WatchRetroPadBit.mask(for: WatchRetroPadBit.b)
            | WatchRetroPadBit.mask(for: WatchRetroPadBit.start)
            | WatchRetroPadBit.mask(for: WatchRetroPadBit.up)
        let w3c = WatchRetroPadBit.w3cButtons(fromRetroPadMask: mask)
        XCTAssertEqual(w3c.count, 16)
        XCTAssertEqual(w3c[0], 1.0)  // RetroPad B -> W3C A
        XCTAssertEqual(w3c[9], 1.0)  // Start
        XCTAssertEqual(w3c[12], 1.0) // D-Pad Up
        XCTAssertEqual(w3c[1], 0.0)
    }

    @MainActor
    func testHostPortClampingTracksPhysicalControllers() {
        let host = WatchControllerHost(hostName: "iPad", hostPlatform: "iPadOS")
        XCTAssertEqual(host.availablePorts, 1)
        XCTAssertEqual(host.assignedPort, 1)

        host.updatePhysicalControllerCount(1)
        XCTAssertEqual(host.availablePorts, 2)
        host.setAssignedPort(2)
        XCTAssertEqual(host.assignedPort, 2)

        // Unplugging the physical controller clamps assignedPort back down to 1.
        host.updatePhysicalControllerCount(0)
        XCTAssertEqual(host.availablePorts, 1)
        XCTAssertEqual(host.assignedPort, 1)

        // Never exceeds 4 ports even with >3 physical controllers.
        host.updatePhysicalControllerCount(5)
        XCTAssertEqual(host.availablePorts, 4)
    }

    func testStreamMultiplayerHostLocalPortAssignment() {
        let host = StreamRoomParticipant(publicId: "host-1", username: "Host", permission: "controller", online: true, slots: [1])
        let joiner = StreamRoomParticipant(publicId: "guest-1", username: "Guest", permission: "participant", online: true, slots: [3])

        let (missing, script) = StreamMultiplayerRoom.assignHostLocalPortsJS(
            host: host,
            controllerCount: 3,
            participants: [host, joiner]
        )
        // Port 1 already held by host, Port 3 held by joiner -> only Port 2 should be claimed.
        XCTAssertEqual(missing, [2])
        XCTAssertTrue(script.contains("__rommAssignSlot('host-1', 2)"))
        XCTAssertFalse(script.contains("3"))

        // Multi-slot unassign uses release_slot; single-slot unassign falls back to assign_slot(..., null).
        let multiHost = StreamRoomParticipant(publicId: "host-1", username: "Host", permission: "controller", online: true, slots: [1, 2])
        XCTAssertTrue(StreamMultiplayerRoom.unassignPortJS(holder: multiHost, port: 2).contains("__rommReleaseSlot(2)"))
        XCTAssertTrue(StreamMultiplayerRoom.unassignPortJS(holder: host, port: 1).contains("null"))
    }
}

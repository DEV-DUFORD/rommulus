import XCTest
@testable import RomMulusCore

@MainActor
final class RomDownloadQueueManagerTests: XCTestCase {

    private func req(_ id: Int64) -> RomDownloadRequest {
        RomDownloadRequest(
            romId: id,
            title: "Game \(id)",
            platformDisplayName: "SNES",
            platformSlug: "snes"
        )
    }

    func testSequentialQueueAndDeduplication() async {
        let gate1 = AsyncGate()
        let gate2 = AsyncGate()
        let started = StartedRecorder()

        let queue = RomDownloadQueueManager { romId, onProgress in
            await started.record(romId)
            onProgress(0.5)
            if romId == 1 {
                await gate1.wait()
            } else {
                await gate2.wait()
            }
            return .downloaded
        }

        let added = queue.enqueueAll([req(1), req(2), req(1)])
        XCTAssertEqual(added, 2)

        await waitUntil { queue.status(for: 1) == .downloading(progress: 0.5) }
        XCTAssertEqual(queue.status(for: 2), .queued)
        XCTAssertEqual(queue.activeCount, 2)
        XCTAssertFalse(queue.enqueue(req(1)))
        XCTAssertFalse(queue.enqueue(req(2)))

        await gate1.open()
        await waitUntil { queue.completedVersion == 1 && queue.status(for: 2) == .downloading(progress: 0.5) }
        let recorded1 = await started.values()
        XCTAssertEqual(recorded1, [1, 2])

        await gate2.open()
        await waitUntil { queue.completedVersion == 2 && queue.items.isEmpty }
        XCTAssertEqual(queue.activeCount, 0)
    }

    func testCancelActiveLetsNextQueuedProceed() async {
        let gate2 = AsyncGate()
        let queue = RomDownloadQueueManager { romId, _ in
            if romId == 1 {
                while !Task.isCancelled {
                    try? await Task.sleep(nanoseconds: 10_000_000)
                }
                return .cancelled
            } else {
                await gate2.wait()
                return .downloaded
            }
        }

        queue.enqueueAll([req(1), req(2)])
        await waitUntil {
            if case .downloading = queue.status(for: 1) { return true }
            return false
        }

        queue.cancel(1)
        await waitUntil {
            if case .downloading = queue.status(for: 2) { return true }
            return false
        }
        XCTAssertNil(queue.status(for: 1))

        await gate2.open()
        await waitUntil { queue.completedVersion == 1 && queue.items.isEmpty }
    }

    func testFailedEntryCanBeRetried() async {
        let counter = AttemptCounter()
        let queue = RomDownloadQueueManager { _, _ in
            let attempt = await counter.next()
            return attempt == 1 ? .failed("Disk full") : .downloaded
        }

        queue.enqueue(req(7))
        await waitUntil { queue.status(for: 7) == .failed(message: "Disk full") }
        XCTAssertEqual(queue.activeCount, 0)

        XCTAssertTrue(queue.enqueue(req(7)))
        await waitUntil { queue.completedVersion == 1 && queue.items.isEmpty }
    }

    func testAwaitIfDownloadingOrCancelQueued() async {
        let gate1 = AsyncGate()
        let queue = RomDownloadQueueManager { romId, _ in
            if romId == 1 {
                await gate1.wait()
            }
            return .downloaded
        }

        queue.enqueueAll([req(1), req(2)])
        await waitUntil {
            if case .downloading = queue.status(for: 1) { return true }
            return false
        }

        await queue.awaitIfDownloadingOrCancelQueued(2)
        XCTAssertNil(queue.status(for: 2))

        let waitTask = Task { @MainActor in
            await queue.awaitIfDownloadingOrCancelQueued(1)
        }
        await gate1.open()
        await waitTask.value
        XCTAssertEqual(queue.completedVersion, 1)
    }

    private func waitUntil(timeoutNs: UInt64 = 3_000_000_000, condition: () -> Bool) async {
        let start = DispatchTime.now().uptimeNanoseconds
        while !condition() {
            if DispatchTime.now().uptimeNanoseconds - start > timeoutNs {
                XCTFail("Timed out waiting for queue state condition")
                return
            }
            try? await Task.sleep(nanoseconds: 10_000_000)
        }
    }
}

private actor AsyncGate {
    private var isOpen = false
    private var waiters: [CheckedContinuation<Void, Never>] = []

    func wait() async {
        if isOpen { return }
        await withCheckedContinuation { waiters.append($0) }
    }

    func open() {
        isOpen = true
        let list = waiters
        waiters.removeAll()
        for c in list { c.resume() }
    }
}

private actor StartedRecorder {
    private var ids: [Int64] = []
    func record(_ id: Int64) { ids.append(id) }
    func values() -> [Int64] { ids }
}

private actor AttemptCounter {
    private var count = 0
    func next() -> Int {
        count += 1
        return count
    }
}

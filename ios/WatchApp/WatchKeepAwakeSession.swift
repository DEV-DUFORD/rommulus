import Foundation
import WatchKit

/// Holds an active `WKExtendedRuntimeSession` while the Watch controller is connected
/// so watchOS keeps RomMulus frontmost and preserves the live BLE connection instead of
/// suspending or returning to the clock face between button presses.
@MainActor
final class WatchKeepAwakeSession: NSObject, ObservableObject {
    private var session: WKExtendedRuntimeSession?
    private var shouldBeActive = false

    func setActive(_ active: Bool) {
        shouldBeActive = active
        if active {
            startIfNeeded()
        } else {
            invalidate()
        }
    }

    private func startIfNeeded() {
        if let existing = session, existing.state == .running || existing.state == .scheduled {
            return
        }
        let next = WKExtendedRuntimeSession()
        next.delegate = self
        next.start()
        session = next
    }

    private func invalidate() {
        session?.invalidate()
        session = nil
    }
}

extension WatchKeepAwakeSession: WKExtendedRuntimeSessionDelegate {
    nonisolated func extendedRuntimeSessionDidStart(_ extendedRuntimeSession: WKExtendedRuntimeSession) {}

    nonisolated func extendedRuntimeSessionWillExpire(_ extendedRuntimeSession: WKExtendedRuntimeSession) {
        Task { @MainActor [weak self] in
            guard let self, self.shouldBeActive else { return }
            self.session = nil
            self.startIfNeeded()
        }
    }

    nonisolated func extendedRuntimeSession(
        _ extendedRuntimeSession: WKExtendedRuntimeSession,
        didInvalidateWith reason: WKExtendedRuntimeSessionInvalidationReason,
        error: Error?
    ) {
        Task { @MainActor [weak self] in
            guard let self else { return }
            if self.session === extendedRuntimeSession {
                self.session = nil
            }
        }
    }
}

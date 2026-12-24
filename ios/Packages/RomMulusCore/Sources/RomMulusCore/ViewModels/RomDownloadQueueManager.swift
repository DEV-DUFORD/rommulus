import Foundation
import Combine

/// Metadata describing a ROM queued for background offline download.
public struct RomDownloadRequest: Equatable, Identifiable, Sendable {
    public var id: Int64 { romId }
    public let romId: Int64
    public let title: String
    public let platformDisplayName: String
    public let platformSlug: String
    public let coverUrl: String?

    public init(
        romId: Int64,
        title: String,
        platformDisplayName: String,
        platformSlug: String,
        coverUrl: String? = nil
    ) {
        self.romId = romId
        self.title = title
        self.platformDisplayName = platformDisplayName
        self.platformSlug = platformSlug
        self.coverUrl = coverUrl
    }

    public init(rom: LibraryRom) {
        self.init(
            romId: rom.id,
            title: rom.title,
            platformDisplayName: rom.platformDisplayName,
            platformSlug: rom.platformSlug,
            coverUrl: rom.coverUrl
        )
    }

    public init(detail: RomDetail) {
        self.init(
            romId: detail.id,
            title: detail.title,
            platformDisplayName: detail.platformDisplayName,
            platformSlug: detail.platformSlug,
            coverUrl: detail.coverUrl
        )
    }
}

public enum RomDownloadStatus: Equatable, Sendable {
    case queued
    case downloading(progress: Double)
    case failed(message: String)

    public var percent: Int? {
        guard case .downloading(let progress) = self else { return nil }
        return Int((min(max(progress, 0.0), 1.0) * 100.0).rounded())
    }
}

public struct RomDownloadItem: Equatable, Identifiable, Sendable {
    public var id: Int64 { request.romId }
    public let request: RomDownloadRequest
    public var status: RomDownloadStatus

    public init(request: RomDownloadRequest, status: RomDownloadStatus) {
        self.request = request
        self.status = status
    }
}

public enum RomDownloadQueueOutcome: Equatable, Sendable {
    case downloaded
    case failed(String)
    case cancelled
}

/// App-scoped sequential ROM download queue shared across iOS, iPadOS, and tvOS.
@MainActor
public final class RomDownloadQueueManager: ObservableObject {
    public typealias Downloader = @Sendable (Int64, @escaping @Sendable (Double) -> Void) async -> RomDownloadQueueOutcome

    @Published public private(set) var items: [RomDownloadItem] = []
    @Published public private(set) var completedVersion: Int = 0

    private let downloader: Downloader
    private var workerTask: Task<Void, Never>?
    private var activeRomId: Int64?
    private var activeItemTask: Task<RomDownloadQueueOutcome, Never>?
    private var activeWaiters: [CheckedContinuation<Void, Never>] = []

    public init(downloader: @escaping Downloader) {
        self.downloader = downloader
    }

    public var activeCount: Int {
        items.filter { item in
            switch item.status {
            case .queued, .downloading: return true
            case .failed: return false
            }
        }.count
    }

    public func status(for romId: Int64) -> RomDownloadStatus? {
        items.first(where: { $0.request.romId == romId })?.status
    }

    public func isQueuedOrDownloading(_ romId: Int64) -> Bool {
        switch status(for: romId) {
        case .queued, .downloading: return true
        default: return false
        }
    }

    @discardableResult
    public func enqueue(_ request: RomDownloadRequest) -> Bool {
        enqueueAll([request]) > 0
    }

    @discardableResult
    public func enqueueAll(_ requests: [RomDownloadRequest]) -> Int {
        var added = 0
        for request in requests {
            if let existingIndex = items.firstIndex(where: { $0.request.romId == request.romId }) {
                if case .failed = items[existingIndex].status {
                    items.remove(at: existingIndex)
                    items.append(RomDownloadItem(request: request, status: .queued))
                    added += 1
                }
            } else {
                items.append(RomDownloadItem(request: request, status: .queued))
                added += 1
            }
        }
        if added > 0, workerTask == nil {
            startWorker()
        }
        return added
    }

    public func cancel(_ romId: Int64) {
        guard let idx = items.firstIndex(where: { $0.request.romId == romId }) else { return }
        let wasActive = (activeRomId == romId)
        items.remove(at: idx)
        if wasActive {
            activeItemTask?.cancel()
        }
    }

    public func cancelAll() {
        items.removeAll { item in
            switch item.status {
            case .queued, .downloading: return true
            case .failed: return false
            }
        }
        activeItemTask?.cancel()
    }

    public func clearFailed() {
        items.removeAll { item in
            if case .failed = item.status { return true }
            return false
        }
    }

    /// Coordinates with Play so a ROM currently downloading is never downloaded twice:
    /// - If actively downloading, awaits completion/cancellation of the in-flight item.
    /// - If waiting in the queue, removes it immediately so Play can stage it directly.
    public func awaitIfDownloadingOrCancelQueued(_ romId: Int64) async {
        if activeRomId == romId {
            await withCheckedContinuation { continuation in
                activeWaiters.append(continuation)
            }
        } else if let idx = items.firstIndex(where: { $0.request.romId == romId }) {
            if case .queued = items[idx].status {
                items.remove(at: idx)
            }
        }
    }

    private func startWorker() {
        guard workerTask == nil else { return }
        workerTask = Task { [weak self] in
            await self?.drainLoop()
        }
    }

    private func drainLoop() async {
        while let nextIndex = items.firstIndex(where: { $0.status == .queued }) {
            let romId = items[nextIndex].request.romId
            items[nextIndex].status = .downloading(progress: 0.0)
            activeRomId = romId

            let onProgress: @Sendable (Double) -> Void = { [weak self] progress in
                guard let queue = self else { return }
                Task { @MainActor in
                    queue.updateProgress(romId: romId, progress: progress)
                }
            }
            let itemTask = Task<RomDownloadQueueOutcome, Never> { [downloader] in
                await downloader(romId, onProgress)
            }
            activeItemTask = itemTask

            let outcome = await itemTask.value

            activeRomId = nil
            activeItemTask = nil

            if let idx = items.firstIndex(where: { $0.request.romId == romId }) {
                switch outcome {
                case .downloaded:
                    items.remove(at: idx)
                    completedVersion &+= 1
                case .cancelled:
                    items.remove(at: idx)
                case .failed(let message):
                    items[idx].status = .failed(message: message)
                }
            } else if case .downloaded = outcome {
                completedVersion &+= 1
            }

            let waiters = activeWaiters
            activeWaiters.removeAll()
            for waiter in waiters {
                waiter.resume()
            }
        }
        workerTask = nil
    }

    private func updateProgress(romId: Int64, progress: Double) {
        guard let idx = items.firstIndex(where: { $0.request.romId == romId }) else { return }
        guard case .downloading(let current) = items[idx].status else { return }
        let clamped = min(max(progress, 0.0), 1.0)
        if abs(clamped - current) >= 0.01 || clamped == 1.0 || current == 0.0 {
            items[idx].status = .downloading(progress: clamped)
        }
    }
}

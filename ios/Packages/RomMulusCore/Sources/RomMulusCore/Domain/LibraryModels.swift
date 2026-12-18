import Foundation

/// One entry in a `GET /api/platforms` listing.
public struct PlatformSummary: Identifiable, Equatable, Hashable, Sendable {
    public let id: Int64
    public let displayName: String
    public let romCount: Int
    public let logoUrl: String?
    public let iconUrl: String?
    public let iconUrlCandidates: [String]
    public let slug: String

    public init(
        id: Int64,
        displayName: String,
        romCount: Int,
        logoUrl: String? = nil,
        iconUrl: String? = nil,
        iconUrlCandidates: [String] = [],
        slug: String = ""
    ) {
        self.id = id
        self.displayName = displayName
        self.romCount = romCount
        self.logoUrl = logoUrl
        self.iconUrl = iconUrl
        self.iconUrlCandidates = iconUrlCandidates.isEmpty ? (iconUrl.map { [$0] } ?? []) : iconUrlCandidates
        self.slug = slug
    }
}

/// One entry in a `GET /api/roms` listing.
public struct LibraryRom: Identifiable, Equatable, Hashable, Sendable {
    public let id: Int64
    public let title: String
    public let platformDisplayName: String
    public let platformSlug: String
    public let coverUrl: String?
    public let lastPlayedIso: String?
    public let nowPlaying: Bool

    public init(
        id: Int64,
        title: String,
        platformDisplayName: String,
        platformSlug: String = "",
        coverUrl: String? = nil,
        lastPlayedIso: String? = nil,
        nowPlaying: Bool = false
    ) {
        self.id = id
        self.title = title
        self.platformDisplayName = platformDisplayName
        self.platformSlug = platformSlug
        self.coverUrl = coverUrl
        self.lastPlayedIso = lastPlayedIso
        self.nowPlaying = nowPlaying
    }
}

/// One entry in a `GET /api/collections` listing.
public struct CollectionSummary: Identifiable, Equatable, Hashable, Sendable {
    public let id: Int64
    public let name: String
    public let romCount: Int
    public let coverUrl: String?
    public let romIds: Set<Int64>
    public let isPublic: Bool
    public let isFavorite: Bool
    public let isVirtual: Bool
    public let isSmart: Bool
    public let userId: Int64
    public let ownerUsername: String

    public var isWritable: Bool {
        !isVirtual && !isSmart
    }

    public init(
        id: Int64,
        name: String,
        romCount: Int,
        coverUrl: String? = nil,
        romIds: Set<Int64> = [],
        isPublic: Bool = false,
        isFavorite: Bool = false,
        isVirtual: Bool = false,
        isSmart: Bool = false,
        userId: Int64 = 0,
        ownerUsername: String = ""
    ) {
        self.id = id
        self.name = name
        self.romCount = romCount
        self.coverUrl = coverUrl
        self.romIds = romIds
        self.isPublic = isPublic
        self.isFavorite = isFavorite
        self.isVirtual = isVirtual
        self.isSmart = isSmart
        self.userId = userId
        self.ownerUsername = ownerUsername
    }
}

public struct SiblingRomInfo: Identifiable, Equatable, Hashable, Sendable {
    public let id: Int64
    public let title: String
    public let fileName: String
    public let isMainSibling: Bool

    public init(id: Int64, title: String, fileName: String, isMainSibling: Bool) {
        self.id = id
        self.title = title
        self.fileName = fileName
        self.isMainSibling = isMainSibling
    }
}

public struct RomDetail: Identifiable, Equatable, Hashable, Sendable {
    public let id: Int64
    public let title: String
    public let platformDisplayName: String
    public let platformSlug: String
    public let summary: String?
    public let coverUrl: String?
    public let screenshotUrls: [String]
    public let genres: [String]
    public let companies: [String]
    public let gameModes: [String]
    public let playerCount: String?
    public let firstReleaseDateEpochMillis: Int64?
    public let averageRating: Float?
    public let regions: [String]
    public let languages: [String]
    public let fileSizeBytes: Int64
    public let lastPlayedIso: String?
    public let nowPlaying: Bool
    public let fileName: String
    public let siblingRoms: [SiblingRomInfo]
    public let youtubeVideoId: String?
    public let videoUrl: String?

    public var hasVideoPreview: Bool {
        (youtubeVideoId?.isEmpty == false) || (videoUrl?.isEmpty == false)
    }

    public var releaseYear: String? {
        guard let millis = firstReleaseDateEpochMillis, millis > 0 else { return nil }
        // RomM sometimes emits seconds vs millis depending on IGDB metadata; handle both.
        let seconds = millis > 10_000_000_000 ? Double(millis) / 1000.0 : Double(millis)
        let date = Date(timeIntervalSince1970: seconds)
        let year = Calendar(identifier: .gregorian).component(.year, from: date)
        return (1970...2100).contains(year) ? String(year) : nil
    }

    public init(
        id: Int64,
        title: String,
        platformDisplayName: String,
        platformSlug: String = "",
        summary: String? = nil,
        coverUrl: String? = nil,
        screenshotUrls: [String] = [],
        genres: [String] = [],
        companies: [String] = [],
        gameModes: [String] = [],
        playerCount: String? = nil,
        firstReleaseDateEpochMillis: Int64? = nil,
        averageRating: Float? = nil,
        regions: [String] = [],
        languages: [String] = [],
        fileSizeBytes: Int64 = 0,
        lastPlayedIso: String? = nil,
        nowPlaying: Bool = false,
        fileName: String = "",
        siblingRoms: [SiblingRomInfo] = [],
        youtubeVideoId: String? = nil,
        videoUrl: String? = nil
    ) {
        self.id = id
        self.title = title
        self.platformDisplayName = platformDisplayName
        self.platformSlug = platformSlug
        self.summary = summary
        self.coverUrl = coverUrl
        self.screenshotUrls = screenshotUrls
        self.genres = genres
        self.companies = companies
        self.gameModes = gameModes
        self.playerCount = playerCount
        self.firstReleaseDateEpochMillis = firstReleaseDateEpochMillis
        self.averageRating = averageRating
        self.regions = regions
        self.languages = languages
        self.fileSizeBytes = fileSizeBytes
        self.lastPlayedIso = lastPlayedIso
        self.nowPlaying = nowPlaying
        self.fileName = fileName
        self.siblingRoms = siblingRoms
        self.youtubeVideoId = youtubeVideoId
        self.videoUrl = videoUrl
    }
}

public struct RomPage: Equatable, Sendable {
    public let roms: [LibraryRom]
    public let total: Int

    public init(roms: [LibraryRom], total: Int) {
        self.roms = roms
        self.total = total
    }
}

public enum RomQuery: Equatable, Hashable, Sendable {
    case recentlyAdded
    case continuePlaying
    case favorites
    case search(String)
    case byPlatform(Int64)
    case byCollection(Int64)
}

/// One physical file backing a ROM (`RomFileSchema`).
public struct RomFileInfo: Equatable, Hashable, Sendable {
    public let fileId: Int64
    public let fileName: String
    public let sizeBytes: Int64
    public let isTopLevel: Bool
    public let sha1Hash: String
    public let md5Hash: String
    public let crcHash: String

    public init(
        fileId: Int64,
        fileName: String,
        sizeBytes: Int64,
        isTopLevel: Bool,
        sha1Hash: String = "",
        md5Hash: String = "",
        crcHash: String = ""
    ) {
        self.fileId = fileId
        self.fileName = fileName
        self.sizeBytes = sizeBytes
        self.isTopLevel = isTopLevel
        self.sha1Hash = sha1Hash
        self.md5Hash = md5Hash
        self.crcHash = crcHash
    }
}

/// Canonical ROM metadata needed to stage content (`GET /api/roms/{id}`).
public struct RomInfo: Equatable, Hashable, Sendable {
    public let romId: Int64
    public let fsName: String
    public let fsSizeBytes: Int64
    public let platformSlug: String
    public let hasMultipleFiles: Bool
    public let files: [RomFileInfo]
    public let title: String
    public let platformDisplayName: String
    public let coverUrl: String?

    public init(
        romId: Int64,
        fsName: String,
        fsSizeBytes: Int64,
        platformSlug: String,
        hasMultipleFiles: Bool,
        files: [RomFileInfo],
        title: String = "",
        platformDisplayName: String = "",
        coverUrl: String? = nil
    ) {
        self.romId = romId
        self.fsName = fsName
        self.fsSizeBytes = fsSizeBytes
        self.platformSlug = platformSlug
        self.hasMultipleFiles = hasMultipleFiles
        self.files = files
        self.title = title
        self.platformDisplayName = platformDisplayName
        self.coverUrl = coverUrl
    }
}

/// One firmware/BIOS entry from `GET /api/firmware`.
public struct FirmwareInfo: Identifiable, Equatable, Hashable, Sendable {
    public var id: Int64 { firmwareId }
    public let firmwareId: Int64
    public let fileName: String
    public let sizeBytes: Int64
    public let sha1Hash: String
    public let md5Hash: String
    public let crcHash: String
    public let isVerified: Bool
    public let missingFromFs: Bool
    public let createdAt: String?
    public let updatedAt: String?

    public init(
        firmwareId: Int64,
        fileName: String,
        sizeBytes: Int64,
        sha1Hash: String = "",
        md5Hash: String = "",
        crcHash: String = "",
        isVerified: Bool = false,
        missingFromFs: Bool = false,
        createdAt: String? = nil,
        updatedAt: String? = nil
    ) {
        self.firmwareId = firmwareId
        self.fileName = fileName
        self.sizeBytes = sizeBytes
        self.sha1Hash = sha1Hash
        self.md5Hash = md5Hash
        self.crcHash = crcHash
        self.isVerified = isVerified
        self.missingFromFs = missingFromFs
        self.createdAt = createdAt
        self.updatedAt = updatedAt
    }
}

public struct HeartbeatResponse: Equatable, Sendable {
    public let version: String?
    public let setupComplete: Bool
    public let userpassEnabled: Bool
    public let emulatorJsEnabled: Bool
    public let rawMessage: String?
    public let oidcEnabled: Bool
    public let oidcProvider: String?

    public init(
        version: String?,
        setupComplete: Bool,
        userpassEnabled: Bool,
        emulatorJsEnabled: Bool,
        rawMessage: String? = nil,
        oidcEnabled: Bool = false,
        oidcProvider: String? = nil
    ) {
        self.version = version
        self.setupComplete = setupComplete
        self.userpassEnabled = userpassEnabled
        self.emulatorJsEnabled = emulatorJsEnabled
        self.rawMessage = rawMessage
        self.oidcEnabled = oidcEnabled
        self.oidcProvider = oidcProvider
    }
}

public struct VerifiedUser: Equatable, Sendable {
    public let username: String?
    public let isAdmin: Bool
    public let oauthScopes: [String]

    public init(username: String?, isAdmin: Bool, oauthScopes: [String] = []) {
        self.username = username
        self.isAdmin = isAdmin
        self.oauthScopes = oauthScopes
    }
}

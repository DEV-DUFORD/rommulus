import Foundation

/// Runtime descriptor for a vendored libretro core on iOS.
public struct CoreDescriptor: Equatable, Hashable, Identifiable, Sendable {
    public var id: String { coreId }
    public let coreId: String
    public let displayName: String
    /// Embedded framework / dylib stem (e.g. `gambatte_core`).
    public let libraryStem: String
    public let supportedSystems: [String]
    public let supportedExtensions: [String]
    public let requiredFirmware: [String]
    public let optionalFirmware: [String]
    public let needsFullPath: Bool
    public let blockExtract: Bool
    /// Core options applied on iOS (notably forcing non-JIT interpreter modes for App Store compliance).
    public let iosCoreOptions: [String: String]
    /// True for heavier 3D cores (PS1/N64) that run in interpreter mode on App Store iOS and
    /// can be toggled off if performance is insufficient on a device.
    public let isHeavyInterpreterCore: Bool

    public init(
        coreId: String,
        displayName: String,
        libraryStem: String,
        supportedSystems: [String],
        supportedExtensions: [String],
        requiredFirmware: [String] = [],
        optionalFirmware: [String] = [],
        needsFullPath: Bool = false,
        blockExtract: Bool = false,
        iosCoreOptions: [String: String] = [:],
        isHeavyInterpreterCore: Bool = false
    ) {
        self.coreId = coreId
        self.displayName = displayName
        self.libraryStem = libraryStem
        self.supportedSystems = supportedSystems
        self.supportedExtensions = supportedExtensions
        self.requiredFirmware = requiredFirmware
        self.optionalFirmware = optionalFirmware
        self.needsFullPath = needsFullPath
        self.blockExtract = blockExtract
        self.iosCoreOptions = iosCoreOptions
        self.isHeavyInterpreterCore = isHeavyInterpreterCore
    }
}

/// Canonical registry of vendored libretro cores for RomMulus iOS (matching Android & macOS arm64 parity).
///
/// GameCube (`ngc`/`gc`) and PlayStation 2 (`ps2`) use RomM Container Streaming on iOS, matching
/// Android and macOS. PS1 (`pcsx_rearmed`) and N64 (`mupen64plus_next`) are configured in non-JIT
/// interpreter mode for App Store compliance and can be disabled via `includeHeavyInterpreterCores`.
public enum CoreManifest {

    public static let allIOSCores: [CoreDescriptor] = [
        CoreDescriptor(
            coreId: "stella",
            displayName: "Stella (Atari 2600)",
            libraryStem: "stella_core",
            supportedSystems: ["atari2600"],
            supportedExtensions: [".a26", ".bin"]
        ),
        CoreDescriptor(
            coreId: "prosystem",
            displayName: "ProSystem (Atari 7800)",
            libraryStem: "prosystem_core",
            supportedSystems: ["atari7800"],
            supportedExtensions: [".a78", ".bin", ".cdf"]
        ),
        CoreDescriptor(
            coreId: "handy",
            displayName: "Handy (Atari Lynx)",
            libraryStem: "handy_core",
            supportedSystems: ["lynx"],
            supportedExtensions: [".lnx", ".lyx", ".o"]
        ),
        CoreDescriptor(
            coreId: "gambatte",
            displayName: "Gambatte (Game Boy / Color)",
            libraryStem: "gambatte_core",
            supportedSystems: ["gb", "gbc"],
            supportedExtensions: [".gb", ".gbc"]
        ),
        CoreDescriptor(
            coreId: "mgba",
            displayName: "mGBA (Game Boy Advance)",
            libraryStem: "mgba_core",
            supportedSystems: ["gba"],
            supportedExtensions: [".gba", ".agb"]
        ),
        CoreDescriptor(
            coreId: "fceumm",
            displayName: "FCEUmm (NES / Famicom)",
            libraryStem: "fceumm_core",
            supportedSystems: ["nes", "famicom"],
            supportedExtensions: [".nes", ".unf", ".fds"]
        ),
        CoreDescriptor(
            coreId: "snes9x",
            displayName: "Snes9x (Super Nintendo)",
            libraryStem: "snes9x_core",
            supportedSystems: ["snes", "sfc"],
            supportedExtensions: [".sfc", ".smc"]
        ),
        CoreDescriptor(
            coreId: "genesis_plus_gx",
            displayName: "Genesis Plus GX (Genesis / SMS / GG / Sega CD)",
            libraryStem: "genesis_plus_gx_core",
            supportedSystems: ["genesis", "megadrive", "sms", "gamegear", "segacd"],
            supportedExtensions: [".md", ".gen", ".bin", ".sms", ".gg", ".cue", ".iso", ".chd"],
            requiredFirmware: ["bios_CD_U.bin", "bios_CD_E.bin", "bios_CD_J.bin"],
            needsFullPath: true
        ),
        CoreDescriptor(
            coreId: "beetle_pce_fast",
            displayName: "Beetle PCE Fast (TurboGrafx-16 / PC Engine)",
            libraryStem: "beetle_pce_fast_core",
            supportedSystems: ["tg16", "pce"],
            supportedExtensions: [".pce", ".cue", ".chd"],
            needsFullPath: true
        ),
        CoreDescriptor(
            coreId: "mednafen_ngp",
            displayName: "Beetle NeoPop (Neo Geo Pocket / Color)",
            libraryStem: "mednafen_ngp_core",
            supportedSystems: ["neo-geo-pocket", "neo-geo-pocket-color", "ngp", "ngpc"],
            supportedExtensions: [".ngp", ".ngc", ".ngpc", ".npc"]
        ),
        CoreDescriptor(
            coreId: "mednafen_wswan",
            displayName: "Beetle WonderSwan",
            libraryStem: "mednafen_wswan_core",
            supportedSystems: ["wonderswan", "wonderswan-color", "ws", "wsc"],
            supportedExtensions: [".ws", ".wsc", ".pc2"]
        ),
    ]

    /// Platform slug aliases normalized from RomM slugs to our core manifest slugs.
    private static let slugAliases: [String: String] = [
        "megadrive": "genesis",
        "smd": "genesis",
        "md": "genesis",
        "gg": "gamegear",
        "sega-cd": "segacd",
        "mega-cd": "segacd",
        "sfc": "snes",
        "super-nintendo": "snes",
        "famicom": "nes",
        "ps1": "psx",
        "playstation": "psx",
        "pce": "tg16",
        "turbografx16": "tg16",
        "turbografx-16": "tg16",
        "pc-engine": "tg16",
        "ngp": "neo-geo-pocket",
        "ngpc": "neo-geo-pocket-color",
        "ws": "wonderswan",
        "wsc": "wonderswan-color",
        "atari-2600": "atari2600",
        "atari-7800": "atari7800",
        "atari-lynx": "lynx",
    ]

    public static func canonicalSystemSlug(_ rawSlug: String) -> String {
        let lower = rawSlug.trimmingCharacters(in: .whitespacesAndNewlines).lowercased()
        return slugAliases[lower] ?? lower
    }

    public static func core(forId coreId: String) -> CoreDescriptor? {
        allIOSCores.first { $0.coreId == coreId }
    }

    public static func core(
        forPlatformSlug slug: String,
        includeHeavyInterpreterCores: Bool = true
    ) -> CoreDescriptor? {
        let lower = slug.trimmingCharacters(in: .whitespacesAndNewlines).lowercased()
        let canonical = canonicalSystemSlug(lower)
        guard !canonical.isEmpty else { return nil }
        return allIOSCores.first { descriptor in
            if descriptor.isHeavyInterpreterCore && !includeHeavyInterpreterCores {
                return false
            }
            return descriptor.supportedSystems.contains(lower) || descriptor.supportedSystems.contains(canonical)
        }
    }

    public static func isNativelySupported(
        platformSlug: String,
        includeHeavyInterpreterCores: Bool = true
    ) -> Bool {
        core(forPlatformSlug: platformSlug, includeHeavyInterpreterCores: includeHeavyInterpreterCores) != nil
    }

    /// Returns whether a platform slug requires BIOS files before native launch.
    public static func requiresBios(platformSlug: String) -> Bool {
        canonicalSystemSlug(platformSlug) == "segacd"
    }
}

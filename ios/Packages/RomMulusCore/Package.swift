// swift-tools-version: 5.9
import PackageDescription

let package = Package(
    name: "RomMulusCore",
    platforms: [
        .iOS(.v16),
        .tvOS(.v16),
        .macOS(.v13),
        .watchOS(.v10),
    ],
    products: [
        .library(
            name: "RomMulusCore",
            targets: ["RomMulusCore"]
        ),
        .library(
            name: "RomMulusWatchProtocol",
            targets: ["RomMulusWatchProtocol"]
        ),
    ],
    targets: [
        .target(
            name: "CSevenZip",
            dependencies: [],
            cSettings: [
                .define("_7ZIP_ST"),
            ]
        ),
        .target(
            name: "RomMulusWatchProtocol",
            dependencies: [],
            linkerSettings: [
                .linkedFramework("CoreBluetooth"),
            ]
        ),
        .target(
            name: "RomMulusCore",
            dependencies: ["CSevenZip", "RomMulusWatchProtocol"],
            linkerSettings: [
                .linkedLibrary("sqlite3"),
                .linkedLibrary("z"),
                .linkedFramework("Security"),
                .linkedFramework("CryptoKit"),
            ]
        ),
        .testTarget(
            name: "RomMulusCoreTests",
            dependencies: ["RomMulusCore", "RomMulusWatchProtocol"]
        ),
    ]
)

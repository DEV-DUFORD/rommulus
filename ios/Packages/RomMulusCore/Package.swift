// swift-tools-version: 5.9
import PackageDescription

let package = Package(
    name: "RomMulusCore",
    platforms: [
        .iOS(.v16),
        .tvOS(.v16),
        .macOS(.v13),
    ],
    products: [
        .library(
            name: "RomMulusCore",
            targets: ["RomMulusCore"]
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
            name: "RomMulusCore",
            dependencies: ["CSevenZip"],
            linkerSettings: [
                .linkedLibrary("sqlite3"),
                .linkedLibrary("z"),
                .linkedFramework("Security"),
                .linkedFramework("CryptoKit"),
            ]
        ),
        .testTarget(
            name: "RomMulusCoreTests",
            dependencies: ["RomMulusCore"]
        ),
    ]
)

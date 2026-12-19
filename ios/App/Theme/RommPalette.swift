import SwiftUI
import RomMulusCore

/// Complete color palette matching Android `RommTvPalettes` across all 6 selectable themes.
struct RommPalette: Equatable {
    let romm200: Color
    let romm300: Color
    let romm400: Color
    let romm500: Color
    let romm600: Color
    let ink: Color
    let nightHi: Color
    let nightLo: Color
    let stageHi: Color
    let stageLo: Color
    let textPrimary: Color
    let textSecondary: Color
    let isLight: Bool

    var colorScheme: ColorScheme { isLight ? .light : .dark }

    var backgroundGradient: LinearGradient {
        LinearGradient(
            colors: [nightHi, stageHi, nightLo],
            startPoint: .topLeading,
            endPoint: .bottomTrailing
        )
    }

    var cardSurface: Color {
        isLight ? Color.white.opacity(0.92) : ink.opacity(0.88)
    }

    var cardBorder: Color {
        isLight ? romm300.opacity(0.7) : romm500.opacity(0.30)
    }

    static func forTheme(_ theme: RommTheme) -> RommPalette {
        switch theme {
        case .romMulus:
            return RommPalette(
                romm200: Color(hex: 0xCDE2E5),
                romm300: Color(hex: 0xA5C8CF),
                romm400: Color(hex: 0x6FA9B3),
                romm500: Color(hex: 0x3F9099),
                romm600: Color(hex: 0x28616A),
                ink: Color(hex: 0x102427),
                nightHi: Color(hex: 0x0A1719),
                nightLo: Color(hex: 0x0F1F21),
                stageHi: Color(hex: 0x0B1A1C),
                stageLo: Color(hex: 0x1C4449),
                textPrimary: .white,
                textSecondary: Color(hex: 0xB3C6CA),
                isLight: false
            )
        case .romM:
            return RommPalette(
                romm200: Color(hex: 0xC8BDF3),
                romm300: Color(hex: 0xA494EB),
                romm400: Color(hex: 0x8B74E8),
                romm500: Color(hex: 0x7259D1),
                romm600: Color(hex: 0x5C47AD),
                ink: Color(hex: 0x201A33),
                nightHi: Color(hex: 0x0D1117),
                nightLo: Color(hex: 0x14101F),
                stageHi: Color(hex: 0x0E0B17),
                stageLo: Color(hex: 0x241A45),
                textPrimary: .white,
                textSecondary: Color(hex: 0xB6B0C6),
                isLight: false
            )
        case .crimson:
            return RommPalette(
                romm200: Color(hex: 0xF0C4C4),
                romm300: Color(hex: 0xE39A9A),
                romm400: Color(hex: 0xD16969),
                romm500: Color(hex: 0xB23A3A),
                romm600: Color(hex: 0x8E2C2C),
                ink: Color(hex: 0x2B1111),
                nightHi: Color(hex: 0x1A0A0A),
                nightLo: Color(hex: 0x221010),
                stageHi: Color(hex: 0x1B0B0B),
                stageLo: Color(hex: 0x4A1C1C),
                textPrimary: .white,
                textSecondary: Color(hex: 0xD9B3B3),
                isLight: false
            )
        case .mono:
            return RommPalette(
                romm200: Color(hex: 0xE0E0E0),
                romm300: Color(hex: 0xBDBDBD),
                romm400: Color(hex: 0x9E9E9E),
                romm500: Color(hex: 0x757575),
                romm600: Color(hex: 0x616161),
                ink: Color(hex: 0x111111),
                nightHi: Color(hex: 0x0A0A0A),
                nightLo: Color(hex: 0x141414),
                stageHi: Color(hex: 0x0B0B0B),
                stageLo: Color(hex: 0x2E2E2E),
                textPrimary: .white,
                textSecondary: Color(hex: 0xBDBDBD),
                isLight: false
            )
        case .light:
            return RommPalette(
                romm200: Color(hex: 0xD6E6F2),
                romm300: Color(hex: 0xAFCEE3),
                romm400: Color(hex: 0x5E9CC9),
                romm500: Color(hex: 0x2F7DB4),
                romm600: Color(hex: 0x1F5F8C),
                ink: Color(hex: 0x0F2434),
                nightHi: Color(hex: 0xF4F6F8),
                nightLo: Color(hex: 0xE6EBF0),
                stageHi: Color(hex: 0xFDFDFE),
                stageLo: Color(hex: 0xC9D9E6),
                textPrimary: Color(hex: 0x1A2733),
                textSecondary: Color(hex: 0x5A6B7A),
                isLight: true
            )
        case .olive:
            return RommPalette(
                romm200: Color(hex: 0xD9D6B3),
                romm300: Color(hex: 0xBDB97F),
                romm400: Color(hex: 0xA09A55),
                romm500: Color(hex: 0x7C7836),
                romm600: Color(hex: 0x5E5B29),
                ink: Color(hex: 0x1E1E10),
                nightHi: Color(hex: 0x0F100A),
                nightLo: Color(hex: 0x181910),
                stageHi: Color(hex: 0x101109),
                stageLo: Color(hex: 0x34351B),
                textPrimary: .white,
                textSecondary: Color(hex: 0xB8B89A),
                isLight: false
            )
        }
    }
}

extension Color {
    init(hex: UInt32, alpha: Double = 1.0) {
        let r = Double((hex >> 16) & 0xFF) / 255.0
        let g = Double((hex >> 8) & 0xFF) / 255.0
        let b = Double(hex & 0xFF) / 255.0
        self.init(.sRGB, red: r, green: g, blue: b, opacity: alpha)
    }
}

private struct RommPaletteKey: EnvironmentKey {
    static let defaultValue: RommPalette = .forTheme(.romMulus)
}

extension EnvironmentValues {
    var rommPalette: RommPalette {
        get { self[RommPaletteKey.self] }
        set { self[RommPaletteKey.self] = newValue }
    }
}

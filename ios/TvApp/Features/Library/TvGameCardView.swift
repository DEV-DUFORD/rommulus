import SwiftUI
import RomMulusCore

/// 10-foot focusable Apple TV game poster card with clipped aspect ratio and badges.
struct TvGameCardView: View {
    let title: String
    let subtitle: String
    let coverUrl: String?
    let isDownloaded: Bool
    let isStreamOnly: Bool

    @Environment(\.rommPalette) private var palette

    init(rom: LibraryRom, isDownloaded: Bool = false, isStreamOnly: Bool = false) {
        self.title = rom.title
        self.subtitle = rom.platformDisplayName
        self.coverUrl = rom.coverUrl
        self.isDownloaded = isDownloaded
        self.isStreamOnly = isStreamOnly
    }

    init(title: String, subtitle: String, coverUrl: String?, isDownloaded: Bool = false, isStreamOnly: Bool = false) {
        self.title = title
        self.subtitle = subtitle
        self.coverUrl = coverUrl
        self.isDownloaded = isDownloaded
        self.isStreamOnly = isStreamOnly
    }

    var body: some View {
        VStack(alignment: .leading, spacing: 10) {
            Color.clear
                .aspectRatio(0.72, contentMode: .fit)
                .overlay {
                    RommAsyncImage(urlString: coverUrl, contentMode: .fill) {
                        ZStack {
                            LinearGradient(colors: [palette.stageLo, palette.ink], startPoint: .topLeading, endPoint: .bottomTrailing)
                            Image(systemName: "gamecontroller")
                                .font(.system(size: 48))
                                .foregroundStyle(palette.romm300.opacity(0.6))
                        }
                    }
                }
                .clipped()
                .clipShape(RoundedRectangle(cornerRadius: 16))
                .overlay(alignment: .topTrailing) {
                    HStack(spacing: 6) {
                        if isDownloaded {
                            badge(icon: "arrow.down.circle.fill", color: palette.romm500)
                        }
                        if isStreamOnly {
                            badge(icon: "antenna.radiowaves.left.and.right", color: .indigo)
                        }
                    }
                    .padding(10)
                }

            Text(title)
                .font(.callout.weight(.semibold))
                .foregroundStyle(palette.textPrimary)
                .lineLimit(2)
                .frame(maxWidth: .infinity, minHeight: 78, maxHeight: 78, alignment: .topLeading)

            Text(subtitle.isEmpty ? " " : subtitle)
                .font(.caption)
                .foregroundStyle(palette.textSecondary)
                .lineLimit(1)
                .frame(maxWidth: .infinity, minHeight: 30, maxHeight: 30, alignment: .leading)
        }
        .padding(10)
    }

    private func badge(icon: String, color: Color) -> some View {
        Image(systemName: icon)
            .font(.system(size: 16, weight: .bold))
            .foregroundStyle(.white)
            .padding(8)
            .background(color.opacity(0.92))
            .clipShape(Circle())
    }
}

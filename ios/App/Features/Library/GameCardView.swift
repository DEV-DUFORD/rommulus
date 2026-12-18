import SwiftUI
import RomMulusCore

struct GameCardView: View {
    let title: String
    let subtitle: String
    let coverUrl: String?
    let isDownloaded: Bool
    let isStreamOnly: Bool

    @Environment(\.rommPalette) private var palette

    init(
        rom: LibraryRom,
        isDownloaded: Bool = false,
        isStreamOnly: Bool = false
    ) {
        self.title = rom.title
        self.subtitle = rom.platformDisplayName
        self.coverUrl = rom.coverUrl
        self.isDownloaded = isDownloaded
        self.isStreamOnly = isStreamOnly
    }

    init(
        title: String,
        subtitle: String,
        coverUrl: String?,
        isDownloaded: Bool = false,
        isStreamOnly: Bool = false
    ) {
        self.title = title
        self.subtitle = subtitle
        self.coverUrl = coverUrl
        self.isDownloaded = isDownloaded
        self.isStreamOnly = isStreamOnly
    }

    var body: some View {
        VStack(alignment: .leading, spacing: 6) {
            Color.clear
                .aspectRatio(0.72, contentMode: .fit)
                .overlay {
                    RommAsyncImage(urlString: coverUrl, contentMode: .fill) {
                        ZStack {
                            LinearGradient(
                                colors: [palette.stageLo, palette.ink],
                                startPoint: .topLeading,
                                endPoint: .bottomTrailing
                            )
                            Image(systemName: "gamecontroller")
                                .font(.system(size: 30))
                                .foregroundStyle(palette.romm300.opacity(0.6))
                        }
                    }
                }
                .clipped()
                .clipShape(RoundedRectangle(cornerRadius: 12))
                .overlay(
                    RoundedRectangle(cornerRadius: 12)
                        .stroke(palette.cardBorder, lineWidth: 1)
                )
                .overlay(alignment: .topTrailing) {
                    HStack(spacing: 4) {
                        if isDownloaded {
                            badge(icon: "arrow.down.circle.fill", color: palette.romm500)
                        }
                        if isStreamOnly {
                            badge(icon: "antenna.radiowaves.left.and.right", color: .indigo)
                        }
                    }
                    .padding(6)
                }

            Text(title)
                .font(.caption.weight(.semibold))
                .foregroundStyle(palette.textPrimary)
                .lineLimit(2)
                .multilineTextAlignment(.leading)
                .frame(maxWidth: .infinity, minHeight: 30, alignment: .topLeading)

            if !subtitle.isEmpty {
                Text(subtitle)
                    .font(.caption2)
                    .foregroundStyle(palette.textSecondary)
                    .lineLimit(1)
                    .frame(maxWidth: .infinity, alignment: .leading)
            }
        }
        .frame(maxWidth: .infinity, alignment: .topLeading)
        .contentShape(Rectangle())
    }

    private func badge(icon: String, color: Color) -> some View {
        Image(systemName: icon)
            .font(.system(size: 11, weight: .bold))
            .foregroundStyle(.white)
            .padding(5)
            .background(color.opacity(0.92))
            .clipShape(Circle())
    }
}

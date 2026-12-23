import SwiftUI
import RomMulusCore

/// 10-foot focusable Apple TV game poster card with clipped aspect ratio and badges.
struct TvGameCardView: View {
    let title: String
    let subtitle: String
    let coverUrl: String?
    let isDownloaded: Bool
    let isStreamOnly: Bool
    let downloadStatus: RomDownloadStatus?
    let selectionMode: Bool
    let isSelected: Bool
    let isSelectable: Bool

    @Environment(\.rommPalette) private var palette

    init(
        rom: LibraryRom,
        isDownloaded: Bool = false,
        isStreamOnly: Bool = false,
        downloadStatus: RomDownloadStatus? = nil,
        selectionMode: Bool = false,
        isSelected: Bool = false,
        isSelectable: Bool = true
    ) {
        self.title = rom.title
        self.subtitle = rom.platformDisplayName
        self.coverUrl = rom.coverUrl
        self.isDownloaded = isDownloaded
        self.isStreamOnly = isStreamOnly
        self.downloadStatus = downloadStatus
        self.selectionMode = selectionMode
        self.isSelected = isSelected
        self.isSelectable = isSelectable
    }

    init(
        title: String,
        subtitle: String,
        coverUrl: String?,
        isDownloaded: Bool = false,
        isStreamOnly: Bool = false,
        downloadStatus: RomDownloadStatus? = nil,
        selectionMode: Bool = false,
        isSelected: Bool = false,
        isSelectable: Bool = true
    ) {
        self.title = title
        self.subtitle = subtitle
        self.coverUrl = coverUrl
        self.isDownloaded = isDownloaded
        self.isStreamOnly = isStreamOnly
        self.downloadStatus = downloadStatus
        self.selectionMode = selectionMode
        self.isSelected = isSelected
        self.isSelectable = isSelectable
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
                .overlay(
                    RoundedRectangle(cornerRadius: 16)
                        .stroke(
                            selectionMode && isSelected ? palette.romm400 : .clear,
                            lineWidth: selectionMode && isSelected ? 4 : 0
                        )
                )
                .overlay(alignment: .topLeading) {
                    if selectionMode && isSelectable {
                        Image(systemName: isSelected ? "checkmark.circle.fill" : "circle")
                            .font(.system(size: 28, weight: .bold))
                            .foregroundStyle(isSelected ? palette.romm400 : .white.opacity(0.85))
                            .background(Circle().fill(Color.black.opacity(0.6)))
                            .padding(10)
                    }
                }
                .overlay(alignment: .topTrailing) {
                    HStack(spacing: 6) {
                        if case .downloading(let progress) = downloadStatus {
                            pillBadge("\(Int((min(max(progress, 0), 1) * 100).rounded()))%", color: palette.romm600)
                        } else if case .queued = downloadStatus {
                            pillBadge("Queued", color: Color.black.opacity(0.82))
                        } else if isDownloaded {
                            badge(icon: "arrow.down.circle.fill", color: palette.romm500)
                        }
                        if isStreamOnly {
                            badge(icon: "antenna.radiowaves.left.and.right", color: .indigo)
                        }
                    }
                    .padding(10)
                }
                .overlay(alignment: .bottom) {
                    if case .downloading(let progress) = downloadStatus {
                        ProgressView(value: min(max(progress, 0.0), 1.0))
                            .tint(palette.romm400)
                            .padding(.horizontal, 10)
                            .padding(.vertical, 10)
                            .background(
                                LinearGradient(
                                    colors: [.clear, Color.black.opacity(0.85)],
                                    startPoint: .top,
                                    endPoint: .bottom
                                )
                            )
                    }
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
        .opacity(selectionMode && !isSelectable ? 0.45 : 1.0)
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

    private func pillBadge(_ text: String, color: Color) -> some View {
        Text(text)
            .font(.system(size: 14, weight: .bold))
            .foregroundStyle(.white)
            .padding(.horizontal, 10)
            .padding(.vertical, 5)
            .background(color.opacity(0.94))
            .clipShape(Capsule())
    }
}

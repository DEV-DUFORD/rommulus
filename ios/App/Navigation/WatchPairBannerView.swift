import SwiftUI
import RomMulusCore

/// Non-blocking floating top banner shown wherever the user currently is (library, native
/// emulation, or remote streaming) when an Apple Watch requests controller pairing — never
/// dismisses or pulls the user out of an active game.
struct WatchPairBannerOverlay: ViewModifier {
    @ObservedObject var watchHost: WatchControllerHost
    @Environment(\.rommPalette) private var palette

    func body(content: Content) -> some View {
        content
            .overlay(alignment: .top) {
                if let req = watchHost.pendingPairRequest {
                    HStack(spacing: 12) {
                        Image(systemName: "applewatch.radiowaves.left.and.right")
                            .font(.title3.weight(.semibold))
                            .foregroundStyle(palette.romm300)

                        VStack(alignment: .leading, spacing: 2) {
                            Text("Apple Watch Controller")
                                .font(.subheadline.weight(.bold))
                                .foregroundStyle(.white)
                            Text("\(req.watchName) wants to connect")
                                .font(.caption)
                                .foregroundStyle(.white.opacity(0.8))
                                .lineLimit(1)
                        }

                        Spacer(minLength: 8)

                        Button("Decline") {
                            watchHost.rejectPendingPair()
                        }
                        .buttonStyle(.bordered)
                        .buttonBorderShape(.capsule)
                        .controlSize(.small)
                        .tint(.white.opacity(0.85))

                        Button("Connect") {
                            watchHost.approvePendingPair()
                        }
                        .buttonStyle(.borderedProminent)
                        .buttonBorderShape(.capsule)
                        .controlSize(.small)
                        .tint(palette.romm500)
                    }
                    .padding(.horizontal, 14)
                    .padding(.vertical, 10)
                    .frame(maxWidth: 540)
                    .background(
                        RoundedRectangle(cornerRadius: 16, style: .continuous)
                            .fill(Color(red: 0.05, green: 0.12, blue: 0.16).opacity(0.95))
                    )
                    .overlay(
                        RoundedRectangle(cornerRadius: 16, style: .continuous)
                            .stroke(palette.romm300.opacity(0.65), lineWidth: 1.25)
                    )
                    .shadow(color: .black.opacity(0.45), radius: 14, y: 6)
                    .padding(.horizontal, 14)
                    .padding(.top, 10)
                    .transition(.move(edge: .top).combined(with: .opacity))
                    .zIndex(999)
                }
            }
            .animation(.spring(response: 0.28, dampingFraction: 0.85), value: watchHost.pendingPairRequest)
    }
}

extension View {
    func watchPairBanner(_ host: WatchControllerHost) -> some View {
        modifier(WatchPairBannerOverlay(watchHost: host))
    }
}

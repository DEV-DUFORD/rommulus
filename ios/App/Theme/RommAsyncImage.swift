import SwiftUI
import UIKit
import RomMulusCore

/// Memory-cached authenticated image loader so RomM cover art, screenshots, and platform icons
/// load reliably with Bearer token / session cookie headers.
final class RommImageCache {
    static let shared = RommImageCache()
    private let cache = NSCache<NSString, UIImage>()

    private init() {
        cache.countLimit = 400
        cache.totalCostLimit = 96 * 1024 * 1024
    }

    func image(for key: String) -> UIImage? {
        cache.object(forKey: key as NSString)
    }

    func store(_ image: UIImage, for key: String) {
        let cost = Int(image.size.width * image.size.height * image.scale * image.scale * 4)
        cache.setObject(image, forKey: key as NSString, cost: cost)
    }
}

struct RommAsyncImage<Placeholder: View>: View {
    let urls: [String]
    let contentMode: ContentMode
    @ViewBuilder let placeholder: () -> Placeholder

    @EnvironmentObject private var container: AppContainer
    @State private var loadedImage: UIImage?
    @State private var attemptedKey: String = ""

    init(
        urlString: String?,
        contentMode: ContentMode = .fill,
        @ViewBuilder placeholder: @escaping () -> Placeholder
    ) {
        self.urls = urlString.map { [$0] } ?? []
        self.contentMode = contentMode
        self.placeholder = placeholder
    }

    init(
        urlCandidates: [String],
        contentMode: ContentMode = .fit,
        @ViewBuilder placeholder: @escaping () -> Placeholder
    ) {
        self.urls = urlCandidates
        self.contentMode = contentMode
        self.placeholder = placeholder
    }

    var body: some View {
        Group {
            if let image = loadedImage {
                Image(uiImage: image)
                    .resizable()
                    .aspectRatio(contentMode: contentMode)
            } else {
                placeholder()
            }
        }
        .task(id: urls.joined(separator: "|")) {
            await loadFirstAvailable()
        }
    }

    private func loadFirstAvailable() async {
        let cacheKey = urls.joined(separator: "|")
        guard !cacheKey.isEmpty else {
            loadedImage = nil
            return
        }
        if let cached = RommImageCache.shared.image(for: cacheKey) {
            loadedImage = cached
            return
        }
        if attemptedKey == cacheKey && loadedImage != nil { return }
        attemptedKey = cacheKey

        for raw in urls {
            guard let url = URL(string: raw) else { continue }
            let req = container.httpClient.prepareRequest(url: url, method: "GET")
            if let (data, http) = try? await container.httpClient.execute(req),
               (200...299).contains(http.statusCode),
               let img = UIImage(data: data) {
                RommImageCache.shared.store(img, for: cacheKey)
                loadedImage = img
                return
            }
        }
    }
}

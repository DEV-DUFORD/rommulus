import SwiftUI
import AVKit
import WebKit
import RomMulusCore

struct GameDetailView: View {
    @StateObject private var vm: RomDetailViewModel
    @EnvironmentObject private var container: AppContainer
    @EnvironmentObject private var gamepadNavigator: AppGamepadNavigator
    @EnvironmentObject private var watchHost: WatchControllerHost
    @Environment(\.dismiss) private var dismiss
    @Environment(\.rommPalette) private var palette

    @State private var showSavePicker = false
    @State private var showVersionPicker = false
    @State private var showCollectionPicker = false
    @State private var showVideoPreview = false
    @State private var showBiosSheet = false
    @State private var screenId = "detail-\(UUID().uuidString)"

    init(container: AppContainer, romId: Int64) {
        _vm = StateObject(wrappedValue: RomDetailViewModel(container: container, romId: romId))
    }

    var body: some View {
        ZStack {
            palette.backgroundGradient.ignoresSafeArea()
            if vm.isLoading && vm.detail == nil {
                ProgressView("Loading game…")
                    .tint(palette.romm400)
            } else if let detail = vm.detail {
                ScrollViewReader { proxy in
                    ScrollView {
                        VStack(alignment: .leading, spacing: 20) {
                            heroSection(detail)
                            actionButtons(detail)
                            statusAndErrors
                            metadataSection(detail)
                            if let summary = detail.summary {
                                VStack(alignment: .leading, spacing: 6) {
                                    Text("About")
                                        .font(.headline)
                                        .foregroundStyle(palette.textPrimary)
                                    Text(summary)
                                        .font(.subheadline)
                                        .foregroundStyle(palette.textSecondary)
                                }
                                .padding(.horizontal, 16)
                            }
                            if !detail.screenshotUrls.isEmpty {
                                screenshotsSection(detail.screenshotUrls)
                            }
                        }
                        .padding(.vertical, 16)
                    }
                    .onAppear {
                        gamepadNavigator.registerScrollHandler(screenId: screenId) { targetId in
                            withAnimation(.easeOut(duration: 0.18)) {
                                proxy.scrollTo(targetId, anchor: .center)
                            }
                        }
                    }
                }
            } else {
                VStack(spacing: 12) {
                    Text(vm.errorMessage ?? "Unable to load game details.")
                        .foregroundStyle(palette.textSecondary)
                    Button("Retry") { Task { await vm.load() } }
                        .buttonStyle(.borderedProminent)
                        .buttonBorderShape(.capsule)
                        .gamepadFocusable(id: "detail-retry", screenId: screenId, shape: .capsule) {
                            Task { await vm.load() }
                        }
                }
            }
        }
        .navigationTitle(vm.detail?.title ?? "Game")
        .navigationBarTitleDisplayMode(.inline)
        .onAppear {
            gamepadNavigator.pushScreen(screenId, preferredInitialIds: ["detail-play", "detail-stream"]) {
                if showSavePicker { showSavePicker = false }
                else if showVersionPicker { showVersionPicker = false }
                else if showCollectionPicker { showCollectionPicker = false }
                else if showVideoPreview { showVideoPreview = false }
                else if showBiosSheet { showBiosSheet = false }
                else { dismiss() }
            }
        }
        .onDisappear {
            gamepadNavigator.popScreen(screenId)
        }
        .task {
            if vm.detail == nil { await vm.load() }
        }
        .onChange(of: container.downloadQueue.completedVersion) { _ in
            vm.refreshCachedStatus()
        }
        .sheet(isPresented: $showSavePicker) {
            SavePickerSheet(vm: vm)
        }
        .sheet(isPresented: $showVersionPicker) {
            VersionPickerSheet(vm: vm)
        }
        .sheet(isPresented: $showCollectionPicker) {
            CollectionPickerSheet(vm: vm)
        }
        .sheet(isPresented: $showVideoPreview) {
            if let detail = vm.detail {
                VideoPreviewSheet(
                    youtubeVideoId: detail.youtubeVideoId,
                    videoUrl: detail.videoUrl,
                    title: detail.title,
                    serverOrigin: container.origin
                )
            }
        }
        .sheet(item: $vm.activeConflict) { conflict in
            SaveConflictSheet(conflict: conflict) { choice in
                Task { await vm.resolveConflict(choice: choice) }
            }
        }
        .sheet(isPresented: $showBiosSheet) {
            NavigationStack {
                BiosConfigurationView(container: container, initialSystem: vm.missingBiosSystem ?? .segacd)
                    .toolbar {
                        ToolbarItem(placement: .topBarTrailing) {
                            Button("Done") { showBiosSheet = false }
                        }
                    }
            }
        }
        .onChange(of: vm.missingBiosSystem) { sys in
            if sys != nil { showBiosSheet = true }
        }
        .fullScreenCover(item: $vm.pendingNativeLaunch) { request in
            EmulationView(container: container, launchRequest: request) {
                Task { await vm.refreshSavesAndStates() }
            }
            .environmentObject(gamepadNavigator)
            .environmentObject(watchHost)
        }
        .fullScreenCover(item: $vm.pendingStreamLaunch) { request in
            StreamingView(container: container, launchRequest: request)
                .environmentObject(gamepadNavigator)
                .environmentObject(watchHost)
        }
    }

    private func heroSection(_ detail: RomDetail) -> some View {
        HStack(alignment: .top, spacing: 16) {
            RommAsyncImage(urlString: detail.coverUrl, contentMode: .fill) {
                ZStack {
                    palette.stageLo
                    Image(systemName: "gamecontroller.fill")
                        .font(.largeTitle)
                        .foregroundStyle(palette.romm300)
                }
            }
            .frame(width: 128, height: 176)
            .clipped()
            .clipShape(RoundedRectangle(cornerRadius: 14))
            .overlay(RoundedRectangle(cornerRadius: 14).stroke(palette.cardBorder, lineWidth: 1))

            VStack(alignment: .leading, spacing: 8) {
                Text(detail.title)
                    .font(.title2.bold())
                    .foregroundStyle(palette.textPrimary)
                    .lineLimit(3)

                Text(detail.platformDisplayName)
                    .font(.subheadline.weight(.semibold))
                    .foregroundStyle(palette.romm300)

                HStack(spacing: 8) {
                    if let year = detail.releaseYear {
                        chip(year)
                    }
                    if let rating = detail.averageRating, rating > 0 {
                        chip(String(format: "★ %.0f%%", rating))
                    }
                    if detail.fileSizeBytes > 0 {
                        chip(ByteCountFormatter.string(fromByteCount: detail.fileSizeBytes, countStyle: .file))
                    }
                }

                if vm.isCachedLocally {
                    Label("Downloaded", systemImage: "checkmark.circle.fill")
                        .font(.caption.weight(.semibold))
                        .foregroundStyle(palette.romm300)
                }
            }
            Spacer(minLength: 0)
        }
        .padding(.horizontal, 16)
    }

    private func actionButtons(_ detail: RomDetail) -> some View {
        VStack(spacing: 10) {
            HStack(spacing: 10) {
                if vm.nativeCore != nil {
                    Button {
                        Task { await vm.prepareAndLaunchNative() }
                    } label: {
                        Label("Play", systemImage: "play.fill")
                            .font(.headline)
                            .frame(maxWidth: .infinity)
                            .padding(.vertical, 12)
                    }
                    .buttonStyle(.borderedProminent)
                    .buttonBorderShape(.capsule)
                    .tint(palette.romm500)
                    .disabled(vm.downloadProgress != nil)
                    .gamepadFocusable(id: "detail-play", screenId: screenId, shape: .capsule) {
                        if vm.downloadProgress == nil {
                            Task { await vm.prepareAndLaunchNative() }
                        }
                    }
                }

                if vm.streamingContainer != nil {
                    Button {
                        vm.launchStream(multiplayer: false)
                    } label: {
                        Label("Stream", systemImage: "antenna.radiowaves.left.and.right")
                            .font(.headline)
                            .frame(maxWidth: .infinity)
                            .padding(.vertical, 12)
                    }
                    .buttonStyle(.borderedProminent)
                    .buttonBorderShape(.capsule)
                    .tint(.indigo)
                    .gamepadFocusable(id: "detail-stream", screenId: screenId, shape: .capsule) {
                        vm.launchStream(multiplayer: false)
                    }
                }
            }

            // Secondary actions grid — clearly styled, full-width tactile buttons (distinct from metadata chips)
            LazyVGrid(
                columns: [
                    GridItem(.flexible(), spacing: 10),
                    GridItem(.flexible(), spacing: 10),
                ],
                spacing: 10
            ) {
                if vm.streamingContainer != nil {
                    secondaryActionButton(
                        title: "Host Multiplayer",
                        subtitle: "Live co-op room",
                        icon: "person.2.fill",
                        accent: palette.romm400
                    ) {
                        vm.launchStream(multiplayer: true)
                    }
                }

                secondaryActionButton(
                    title: vm.nativeCore != nil ? "Choose Save" : "Choose State",
                    subtitle: vm.nativeCore != nil
                        ? vm.selectedNativeSave.summaryLabel
                        : vm.selectedStreamResume.summaryLabel,
                    icon: "externaldrive.fill",
                    accent: palette.romm400
                ) {
                    showSavePicker = true
                }

                if !detail.siblingRoms.isEmpty {
                    secondaryActionButton(
                        title: "Versions",
                        subtitle: "\(detail.siblingRoms.count + 1) available",
                        icon: "opticaldisc.fill",
                        accent: palette.romm400
                    ) {
                        showVersionPicker = true
                    }
                }

                secondaryActionButton(
                    title: "Collections",
                    subtitle: "Add or organize",
                    icon: "rectangle.stack.badge.plus",
                    accent: palette.romm400
                ) {
                    Task { await vm.loadCollections() }
                    showCollectionPicker = true
                }

                if detail.hasVideoPreview {
                    secondaryActionButton(
                        title: "Video Preview",
                        subtitle: "Watch gameplay",
                        icon: "play.rectangle.fill",
                        accent: palette.romm400
                    ) {
                        showVideoPreview = true
                    }
                }

                if vm.nativeCore != nil {
                    let queueStatus = container.downloadQueue.status(for: detail.id)
                    if vm.isCachedLocally {
                        secondaryActionButton(
                            title: "Remove Cache",
                            subtitle: "Keeps cloud saves",
                            icon: "trash.fill",
                            accent: .red
                        ) {
                            vm.deleteCachedRom()
                        }
                    } else if case .downloading(let progress) = queueStatus {
                        secondaryActionButton(
                            title: "Downloading · \(Int((min(max(progress, 0), 1) * 100).rounded()))%",
                            subtitle: "Tap to cancel",
                            icon: "xmark.circle.fill",
                            accent: .orange
                        ) {
                            vm.cancelDownload()
                        }
                    } else if case .queued = queueStatus {
                        secondaryActionButton(
                            title: "Queued",
                            subtitle: "Tap to cancel",
                            icon: "clock.fill",
                            accent: palette.romm300
                        ) {
                            vm.cancelDownload()
                        }
                    } else {
                        secondaryActionButton(
                            title: "Download",
                            subtitle: "Save for offline",
                            icon: "arrow.down.circle.fill",
                            accent: palette.romm400
                        ) {
                            Task { await vm.downloadOnly() }
                        }
                    }
                }
            }
        }
        .padding(.horizontal, 16)
    }

    private func secondaryActionButton(
        title: String,
        subtitle: String,
        icon: String,
        accent: Color,
        action: @escaping () -> Void
    ) -> some View {
        Button(action: action) {
            HStack(spacing: 10) {
                Image(systemName: icon)
                    .font(.system(size: 16, weight: .semibold))
                    .foregroundStyle(accent)
                    .frame(width: 24)

                VStack(alignment: .leading, spacing: 2) {
                    Text(title)
                        .font(.subheadline.weight(.semibold))
                        .foregroundStyle(palette.textPrimary)
                        .lineLimit(1)
                    Text(subtitle)
                        .font(.caption2)
                        .foregroundStyle(palette.textSecondary)
                        .lineLimit(1)
                }

                Spacer(minLength: 0)

                Image(systemName: "chevron.right")
                    .font(.system(size: 11, weight: .bold))
                    .foregroundStyle(accent.opacity(0.75))
            }
            .padding(.horizontal, 12)
            .padding(.vertical, 11)
            .frame(maxWidth: .infinity, minHeight: 54, alignment: .leading)
            .background(
                RoundedRectangle(cornerRadius: 12, style: .continuous)
                    .fill(palette.isLight ? Color.white : palette.stageLo.opacity(0.68))
            )
            .overlay(
                RoundedRectangle(cornerRadius: 12, style: .continuous)
                    .stroke(accent.opacity(0.55), lineWidth: 1.25)
            )
            .shadow(color: Color.black.opacity(palette.isLight ? 0.08 : 0.25), radius: 3, y: 1)
        }
        .buttonStyle(RommTactileButtonStyle())
        .gamepadFocusable(id: "detail-sec-\(title)", screenId: screenId, cornerRadius: 12, action: action)
    }

    @ViewBuilder
    private var statusAndErrors: some View {
        if let progress = vm.downloadProgress {
            VStack(alignment: .leading, spacing: 6) {
                ProgressView(value: progress)
                    .tint(palette.romm400)
                Text(vm.statusMessage ?? "Downloading…")
                    .font(.caption)
                    .foregroundStyle(palette.textSecondary)
            }
            .padding(.horizontal, 16)
        } else if let status = vm.statusMessage {
            HStack(spacing: 8) {
                if vm.isWorking {
                    ProgressView().tint(palette.romm400)
                } else {
                    Image(systemName: "checkmark.circle.fill")
                        .foregroundStyle(.green)
                }
                Text(status)
                    .font(.caption)
                    .foregroundStyle(palette.textSecondary)
            }
            .padding(.horizontal, 16)
        }

        if let err = vm.errorMessage {
            Text(err)
                .font(.footnote)
                .foregroundStyle(.red)
                .padding(12)
                .frame(maxWidth: .infinity, alignment: .leading)
                .background(Color.red.opacity(0.12))
                .clipShape(RoundedRectangle(cornerRadius: 10))
                .padding(.horizontal, 16)
        }
    }

    private func metadataSection(_ detail: RomDetail) -> some View {
        VStack(alignment: .leading, spacing: 8) {
            if !detail.genres.isEmpty {
                metaRow("Genres", value: detail.genres.joined(separator: ", "))
            }
            if !detail.companies.isEmpty {
                metaRow("Developer / Publisher", value: detail.companies.joined(separator: ", "))
            }
            if !detail.regions.isEmpty {
                metaRow("Regions", value: detail.regions.joined(separator: ", "))
            }
            if let core = vm.nativeCore {
                metaRow("Native Core", value: core.displayName)
            }
            if let stream = vm.streamingContainer {
                metaRow("Streaming Container", value: stream.label)
            }
        }
        .padding(14)
        .frame(maxWidth: .infinity, alignment: .leading)
        .background(palette.cardSurface)
        .overlay(RoundedRectangle(cornerRadius: 14).stroke(palette.cardBorder, lineWidth: 1))
        .clipShape(RoundedRectangle(cornerRadius: 14))
        .padding(.horizontal, 16)
    }

    private func metaRow(_ label: String, value: String) -> some View {
        VStack(alignment: .leading, spacing: 2) {
            Text(label)
                .font(.caption2.weight(.semibold))
                .foregroundStyle(palette.textSecondary)
            Text(value)
                .font(.footnote)
                .foregroundStyle(palette.textPrimary)
        }
    }

    private func screenshotsSection(_ urls: [String]) -> some View {
        VStack(alignment: .leading, spacing: 8) {
            Text("Screenshots")
                .font(.headline)
                .foregroundStyle(palette.textPrimary)
                .padding(.horizontal, 16)

            ScrollView(.horizontal, showsIndicators: false) {
                HStack(spacing: 12) {
                    ForEach(urls, id: \.self) { url in
                        RommAsyncImage(urlString: url, contentMode: .fill) {
                            palette.stageLo
                        }
                        .frame(width: 240, height: 145)
                        .clipped()
                        .clipShape(RoundedRectangle(cornerRadius: 12))
                    }
                }
                .padding(.horizontal, 16)
            }
        }
    }

    private func chip(_ text: String) -> some View {
        Text(text)
            .font(.caption2.weight(.semibold))
            .padding(.horizontal, 8)
            .padding(.vertical, 4)
            .background(palette.stageLo.opacity(0.75))
            .foregroundStyle(palette.romm200)
            .clipShape(Capsule())
    }
}

private struct RommTactileButtonStyle: ButtonStyle {
    func makeBody(configuration: Configuration) -> some View {
        configuration.label
            .scaleEffect(configuration.isPressed ? 0.97 : 1.0)
            .opacity(configuration.isPressed ? 0.82 : 1.0)
            .animation(.easeOut(duration: 0.12), value: configuration.isPressed)
    }
}

// MARK: - Save & Stream State Picker Sheet

private struct SavePickerSheet: View {
    @ObservedObject var vm: RomDetailViewModel
    @Environment(\.dismiss) private var dismiss
    @State private var selectedSlotFilter: String = "All"

    private var availableSlots: [String] {
        var slots = ["All", "autosave", "slot-1", "slot-2", "slot-3"]
        for s in vm.serverSaves {
            if let slot = s.slot, !slot.isEmpty, !slots.contains(slot) {
                slots.append(slot)
            }
        }
        return slots
    }

    private var filteredSaves: [ServerSaveInfo] {
        if selectedSlotFilter == "All" { return vm.serverSaves }
        return vm.serverSaves.filter { ($0.slot ?? "autosave") == selectedSlotFilter }
    }

    var body: some View {
        NavigationStack {
            List {
                Section("Quick Options") {
                    Button {
                        vm.selectedNativeSave = .latest
                        vm.selectedStreamResume = .latest
                        dismiss()
                    } label: {
                        HStack {
                            Label("Latest Save", systemImage: "clock.arrow.circlepath")
                            Spacer()
                            if vm.selectedNativeSave == .latest { Image(systemName: "checkmark") }
                        }
                    }

                    Button {
                        vm.selectedNativeSave = .startFresh
                        vm.selectedStreamResume = .fresh
                        dismiss()
                    } label: {
                        HStack {
                            Label("Start Fresh (No Save)", systemImage: "sparkles")
                            Spacer()
                            if vm.selectedNativeSave == .startFresh { Image(systemName: "checkmark") }
                        }
                    }
                }

                Section("Save Slots (RomM 5.4+)") {
                    ScrollView(.horizontal, showsIndicators: false) {
                        HStack(spacing: 8) {
                            ForEach(availableSlots, id: \.self) { slot in
                                Button(slot) { selectedSlotFilter = slot }
                                    .buttonStyle(.borderedProminent)
                                    .tint(selectedSlotFilter == slot ? .accentColor : .secondary.opacity(0.35))
                                    .font(.caption)
                            }
                        }
                        .padding(.vertical, 4)
                    }

                    ForEach(SaveSlotConstants.defaultSlots, id: \.self) { slot in
                        Button {
                            vm.selectedNativeSave = .slot(slot)
                            dismiss()
                        } label: {
                            HStack {
                                Text("Use slot: \(slot)")
                                Spacer()
                                if vm.selectedNativeSave == .slot(slot) { Image(systemName: "checkmark") }
                            }
                        }
                    }
                }

                if !filteredSaves.isEmpty {
                    Section("Cloud Save Files (\(filteredSaves.count))") {
                        ForEach(filteredSaves) { save in
                            HStack {
                                Button {
                                    vm.selectedNativeSave = .serverSave(save)
                                    vm.selectedStreamResume = .save(saveId: save.saveId, label: save.fileName)
                                    dismiss()
                                } label: {
                                    VStack(alignment: .leading, spacing: 3) {
                                        Text(save.fileName).font(.subheadline.weight(.medium))
                                        Text("\(save.slot ?? "default") · \(ByteCountFormatter.string(fromByteCount: save.fileSizeBytes, countStyle: .file))")
                                            .font(.caption)
                                            .foregroundStyle(.secondary)
                                    }
                                }
                                Spacer()
                                Button {
                                    Task { await vm.toggleSaveFavorite(save) }
                                } label: {
                                    Image(systemName: save.isFavorite ? "star.fill" : "star")
                                        .foregroundStyle(save.isFavorite ? .yellow : .secondary)
                                }
                                .buttonStyle(.plain)
                            }
                        }
                    }
                }

                if !vm.streamStates.isEmpty {
                    Section("Stream Save States (\(vm.streamStates.count))") {
                        ForEach(vm.streamStates) { state in
                            Button {
                                vm.selectedStreamResume = .state(stateId: state.stateId, label: state.fileName)
                                dismiss()
                            } label: {
                                VStack(alignment: .leading, spacing: 3) {
                                    Text(state.fileName).font(.subheadline.weight(.medium))
                                    Text(state.isNative ? "Native state · \(state.emulator ?? "container")" : "Compatible state")
                                        .font(.caption)
                                        .foregroundStyle(.secondary)
                                }
                            }
                        }
                    }
                }
            }
            .navigationTitle("Choose Save / State")
            .toolbar {
                ToolbarItem(placement: .topBarTrailing) {
                    Button("Done") { dismiss() }
                }
            }
        }
    }
}

// MARK: - Version Picker Sheet

private struct VersionPickerSheet: View {
    @ObservedObject var vm: RomDetailViewModel
    @Environment(\.dismiss) private var dismiss

    var body: some View {
        NavigationStack {
            List {
                if let current = vm.detail {
                    Section("Current Version") {
                        HStack {
                            Text(current.fileName.isEmpty ? current.title : current.fileName)
                            Spacer()
                            Image(systemName: "checkmark").foregroundStyle(Color.accentColor)
                        }
                    }
                    Section("Other Versions / Discs") {
                        ForEach(current.siblingRoms) { sibling in
                            Button {
                                dismiss()
                                Task { await vm.switchVersion(to: sibling.id) }
                            } label: {
                                VStack(alignment: .leading) {
                                    Text(sibling.fileName.isEmpty ? sibling.title : sibling.fileName)
                                    if sibling.isMainSibling {
                                        Text("Main version").font(.caption).foregroundStyle(.secondary)
                                    }
                                }
                            }
                        }
                    }
                }
            }
            .navigationTitle("Choose Version")
            .toolbar {
                ToolbarItem(placement: .topBarTrailing) {
                    Button("Close") { dismiss() }
                }
            }
        }
    }
}

// MARK: - Collection Picker Sheet

private struct CollectionPickerSheet: View {
    @ObservedObject var vm: RomDetailViewModel
    @Environment(\.dismiss) private var dismiss
    @State private var newName = ""

    var body: some View {
        NavigationStack {
            List {
                Section("Add to New Collection") {
                    HStack {
                        TextField("Collection name", text: $newName)
                        Button("Create") {
                            let name = newName.trimmingCharacters(in: .whitespacesAndNewlines)
                            guard !name.isEmpty else { return }
                            newName = ""
                            Task { await vm.createAndAddCollection(name: name) }
                        }
                        .disabled(newName.trimmingCharacters(in: .whitespacesAndNewlines).isEmpty)
                    }
                }
                Section("Your Collections") {
                    ForEach(vm.collections) { col in
                        let isMember = col.romIds.contains(vm.romId)
                        Button {
                            Task { await vm.toggleCollectionMembership(col) }
                        } label: {
                            HStack {
                                Text(col.name)
                                Spacer()
                                Image(systemName: isMember ? "checkmark.circle.fill" : "circle")
                                    .foregroundStyle(isMember ? Color.accentColor : Color.secondary)
                            }
                        }
                    }
                }
            }
            .navigationTitle("Collections")
            .toolbar {
                ToolbarItem(placement: .topBarTrailing) {
                    Button("Done") { dismiss() }
                }
            }
        }
    }
}

// MARK: - Video Preview Sheet (YouTube & Direct Video)

private struct VideoPreviewSheet: View {
    let youtubeVideoId: String?
    let videoUrl: String?
    let title: String
    let serverOrigin: String
    @Environment(\.dismiss) private var dismiss
    @Environment(\.openURL) private var openURL

    var body: some View {
        NavigationStack {
            ZStack {
                Color.black.ignoresSafeArea()
                if let directStr = videoUrl, let url = URL(string: directStr) {
                    VideoPlayer(player: AVPlayer(url: url))
                        .ignoresSafeArea(edges: .bottom)
                } else if let ytId = youtubeVideoId {
                    YouTubeEmbedWebView(videoId: ytId, serverOrigin: serverOrigin)
                        .ignoresSafeArea(edges: .bottom)
                } else {
                    Text("No video preview available.").foregroundStyle(.white)
                }
            }
            .navigationTitle(title)
            .navigationBarTitleDisplayMode(.inline)
            .toolbar {
                if let ytId = youtubeVideoId,
                   let ytUrl = URL(string: "https://www.youtube.com/watch?v=\(ytId)") {
                    ToolbarItem(placement: .topBarLeading) {
                        Button("YouTube") { openURL(ytUrl) }
                    }
                }
                ToolbarItem(placement: .topBarTrailing) {
                    Button("Done") { dismiss() }
                }
            }
        }
    }
}

private struct YouTubeEmbedWebView: UIViewRepresentable {
    let videoId: String
    let serverOrigin: String

    func makeUIView(context: Context) -> WKWebView {
        let config = WKWebViewConfiguration()
        config.allowsInlineMediaPlayback = true
        config.mediaTypesRequiringUserActionForPlayback = []
        let webView = WKWebView(frame: .zero, configuration: config)
        webView.backgroundColor = .black
        webView.isOpaque = false
        webView.scrollView.isScrollEnabled = false

        // Match Android VideoPreviewDialog.kt: YouTube enforces Referer/origin identity
        // (Error 152-4 / 153) when embeds load without a non-YouTube HTTPS baseURL.
        let allowed = CharacterSet.alphanumerics.union(CharacterSet(charactersIn: "_-"))
        let sanitizedId = String(videoId.unicodeScalars.filter { allowed.contains($0) })
        let trimmedOrigin = serverOrigin.trimmingCharacters(in: .whitespacesAndNewlines)
        let appOrigin: String
        if trimmedOrigin.lowercased().hasPrefix("https://") {
            appOrigin = trimmedOrigin.hasSuffix("/") ? String(trimmedOrigin.dropLast()) : trimmedOrigin
        } else {
            appOrigin = "https://com.devduford.rommulus"
        }
        let encodedOrigin = appOrigin.addingPercentEncoding(withAllowedCharacters: .urlQueryAllowed) ?? appOrigin

        let html = """
        <!DOCTYPE html>
        <html>
        <head>
          <meta name="viewport" content="width=device-width, initial-scale=1.0, maximum-scale=1.0, user-scalable=no">
          <style>
            * { box-sizing: border-box; }
            html, body {
              margin: 0; padding: 0; width: 100vw; height: 100vh;
              background: #000; overflow: hidden; position: fixed; inset: 0;
            }
            iframe {
              position: fixed; inset: 0; width: 100vw; height: 100vh; border: 0; display: block;
            }
          </style>
        </head>
        <body>
          <iframe
            id="yt-frame"
            src="https://www.youtube.com/embed/\(sanitizedId)?autoplay=1&playsinline=1&rel=0&modestbranding=1&iv_load_policy=3&cc_load_policy=0&enablejsapi=1&origin=\(encodedOrigin)"
            referrerpolicy="strict-origin-when-cross-origin"
            allow="accelerometer; autoplay; clipboard-write; encrypted-media; gyroscope; picture-in-picture; fullscreen">
          </iframe>
        </body>
        </html>
        """
        webView.loadHTMLString(html, baseURL: URL(string: "\(appOrigin)/"))
        return webView
    }

    func updateUIView(_ uiView: WKWebView, context: Context) {}
}

// MARK: - Save Conflict Resolution Sheet

private struct SaveConflictSheet: View {
    let conflict: SaveConflictInfo
    let onResolve: (ConflictResolutionChoice) -> Void
    @Environment(\.dismiss) private var dismiss

    var body: some View {
        NavigationStack {
            VStack(alignment: .leading, spacing: 16) {
                Text("Save Conflict Detected")
                    .font(.title2.bold())
                Text("Both this device and your RomM server have newer saves for \(conflict.romTitle) (slot: \(conflict.slot)). Choose which save to keep — the other will be backed up to Save Quarantine.")
                    .font(.subheadline)
                    .foregroundStyle(.secondary)

                VStack(alignment: .leading, spacing: 6) {
                    Text("Local Save").font(.headline)
                    Text("Modified: \(conflict.localUpdatedAt.formatted())")
                    Text("Size: \(ByteCountFormatter.string(fromByteCount: conflict.localSizeBytes, countStyle: .file))")
                }
                .font(.caption)
                .padding(12)
                .frame(maxWidth: .infinity, alignment: .leading)
                .background(Color.secondary.opacity(0.15))
                .clipShape(RoundedRectangle(cornerRadius: 12))

                VStack(alignment: .leading, spacing: 6) {
                    Text("Server Save").font(.headline)
                    if let ts = conflict.serverUpdatedAt {
                        Text("Modified: \(ts.formatted())")
                    }
                    if !conflict.reason.isEmpty {
                        Text("Reason: \(conflict.reason)")
                    }
                }
                .font(.caption)
                .padding(12)
                .frame(maxWidth: .infinity, alignment: .leading)
                .background(Color.secondary.opacity(0.15))
                .clipShape(RoundedRectangle(cornerRadius: 12))

                Spacer()

                Button {
                    dismiss()
                    onResolve(.keepServer)
                } label: {
                    Text("Use Server Save (Backup Local)")
                        .frame(maxWidth: .infinity)
                        .padding(.vertical, 10)
                }
                .buttonStyle(.borderedProminent)

                Button {
                    dismiss()
                    onResolve(.keepLocal)
                } label: {
                    Text("Keep Local Save (Overwrite Server)")
                        .frame(maxWidth: .infinity)
                        .padding(.vertical, 10)
                }
                .buttonStyle(.bordered)
            }
            .padding(20)
            .toolbar {
                ToolbarItem(placement: .topBarTrailing) {
                    Button("Cancel") { dismiss() }
                }
            }
        }
    }
}

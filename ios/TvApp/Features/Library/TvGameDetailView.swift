import SwiftUI
import AVKit
import RomMulusCore

/// High-contrast 10-foot Apple TV button style with crisp legibility in both unfocused and focused states.
struct TvActionButtonStyle: ButtonStyle {
    enum Variant {
        case primary
        case stream
        case secondary
        case destructive
    }

    let variant: Variant

    func makeBody(configuration: Configuration) -> some View {
        TvActionButtonBody(configuration: configuration, variant: variant)
    }

    private struct TvActionButtonBody: View {
        let configuration: Configuration
        let variant: Variant
        @Environment(\.isFocused) private var isFocused
        @Environment(\.rommPalette) private var palette

        private var backgroundColor: Color {
            if isFocused { return .white }
            switch variant {
            case .primary: return palette.romm500
            case .stream: return .indigo
            case .secondary: return palette.stageLo.opacity(0.92)
            case .destructive: return Color.red.opacity(0.32)
            }
        }

        private var foregroundColor: Color {
            if isFocused {
                return variant == .destructive ? Color(red: 0.72, green: 0.08, blue: 0.12) : Color(red: 0.04, green: 0.14, blue: 0.17)
            }
            return .white
        }

        private var borderColor: Color {
            if isFocused { return .white }
            switch variant {
            case .primary: return palette.romm300.opacity(0.7)
            case .stream: return Color.indigo.opacity(0.85)
            case .secondary: return palette.romm300.opacity(0.6)
            case .destructive: return Color.red.opacity(0.75)
            }
        }

        var body: some View {
            configuration.label
                .font(.callout.weight(.semibold))
                .lineLimit(1)
                .foregroundStyle(foregroundColor)
                .padding(.horizontal, 26)
                .padding(.vertical, 16)
                .background(
                    RoundedRectangle(cornerRadius: 16, style: .continuous)
                        .fill(backgroundColor)
                )
                .overlay(
                    RoundedRectangle(cornerRadius: 16, style: .continuous)
                        .stroke(borderColor, lineWidth: isFocused ? 2.5 : 1.5)
                )
                .shadow(color: .black.opacity(isFocused ? 0.55 : 0.25), radius: isFocused ? 16 : 6, y: isFocused ? 8 : 3)
                .scaleEffect(configuration.isPressed ? 0.96 : (isFocused ? 1.06 : 1.0))
                .animation(.easeOut(duration: 0.14), value: isFocused)
                .animation(.easeOut(duration: 0.08), value: configuration.isPressed)
        }
    }
}

struct TvGameDetailView: View {
    @StateObject private var vm: RomDetailViewModel
    @EnvironmentObject private var container: AppContainer
    @EnvironmentObject private var sessionPresenter: TvSessionPresenter
    @Environment(\.rommPalette) private var palette

    @State private var showSavePicker = false
    @State private var showVersionPicker = false
    @State private var showCollectionPicker = false
    @State private var showVideoPreview = false

    init(container: AppContainer, romId: Int64) {
        _vm = StateObject(wrappedValue: RomDetailViewModel(container: container, romId: romId))
    }

    var body: some View {
        ZStack {
            palette.backgroundGradient.ignoresSafeArea()
            if vm.isLoading && vm.detail == nil {
                ProgressView("Loading game…")
            } else if let detail = vm.detail {
                ScrollView {
                    VStack(alignment: .leading, spacing: 44) {
                        HStack(alignment: .top, spacing: 56) {
                            Color.clear
                                .aspectRatio(0.72, contentMode: .fit)
                                .frame(width: 340)
                                .overlay {
                                    RommAsyncImage(urlString: detail.coverUrl, contentMode: .fill) {
                                        ZStack {
                                            palette.stageLo
                                            Image(systemName: "gamecontroller.fill")
                                                .font(.system(size: 72))
                                                .foregroundStyle(palette.romm300)
                                        }
                                    }
                                }
                                .clipped()
                                .clipShape(RoundedRectangle(cornerRadius: 22))
                                .shadow(radius: 16)

                            VStack(alignment: .leading, spacing: 20) {
                                Text(detail.title)
                                    .font(.largeTitle.bold())
                                    .foregroundStyle(palette.textPrimary)
                                Text(detail.platformDisplayName)
                                    .font(.title3.weight(.semibold))
                                    .foregroundStyle(palette.romm300)

                                HStack(spacing: 14) {
                                    if let year = detail.releaseYear { chip(year) }
                                    if let rating = detail.averageRating, rating > 0 { chip(String(format: "★ %.0f%%", rating)) }
                                    if detail.fileSizeBytes > 0 { chip(ByteCountFormatter.string(fromByteCount: detail.fileSizeBytes, countStyle: .file)) }
                                    if vm.isCachedLocally { chip("Downloaded") }
                                }

                                // Primary actions
                                HStack(spacing: 22) {
                                    if vm.nativeCore != nil {
                                        Button {
                                            Task { await vm.prepareAndLaunchNative() }
                                        } label: {
                                            Label("Play", systemImage: "play.fill")
                                        }
                                        .buttonStyle(TvActionButtonStyle(variant: .primary))
                                        .disabled(vm.downloadProgress != nil)
                                    }

                                    if vm.streamingContainer != nil {
                                        Button {
                                            vm.launchStream(multiplayer: false)
                                        } label: {
                                            Label("Stream", systemImage: "antenna.radiowaves.left.and.right")
                                        }
                                        .buttonStyle(TvActionButtonStyle(variant: .stream))

                                        Button {
                                            vm.launchStream(multiplayer: true)
                                        } label: {
                                            Label("Host Multiplayer", systemImage: "person.2.fill")
                                        }
                                        .buttonStyle(TvActionButtonStyle(variant: .secondary))
                                    }
                                }

                                // Secondary actions — adaptive grid so labels never squeeze or truncate on 10-foot TV
                                LazyVGrid(
                                    columns: [GridItem(.adaptive(minimum: 240, maximum: 360), spacing: 18, alignment: .leading)],
                                    alignment: .leading,
                                    spacing: 16
                                ) {
                                    Button {
                                        showSavePicker = true
                                    } label: {
                                        Label(
                                            vm.nativeCore != nil
                                                ? "Save: \(vm.selectedNativeSave.summaryLabel)"
                                                : "State: \(vm.selectedStreamResume.summaryLabel)",
                                            systemImage: "externaldrive.fill"
                                        )
                                        .frame(maxWidth: .infinity, alignment: .leading)
                                    }
                                    .buttonStyle(TvActionButtonStyle(variant: .secondary))

                                    if !detail.siblingRoms.isEmpty {
                                        Button { showVersionPicker = true } label: {
                                            Label("Versions (\(detail.siblingRoms.count + 1))", systemImage: "opticaldisc.fill")
                                                .frame(maxWidth: .infinity, alignment: .leading)
                                        }
                                        .buttonStyle(TvActionButtonStyle(variant: .secondary))
                                    }

                                    Button {
                                        Task { await vm.loadCollections() }
                                        showCollectionPicker = true
                                    } label: {
                                        Label("Collections", systemImage: "rectangle.stack.badge.plus")
                                            .frame(maxWidth: .infinity, alignment: .leading)
                                    }
                                    .buttonStyle(TvActionButtonStyle(variant: .secondary))

                                    if detail.videoUrl != nil {
                                        Button { showVideoPreview = true } label: {
                                            Label("Video Preview", systemImage: "play.rectangle.fill")
                                                .frame(maxWidth: .infinity, alignment: .leading)
                                        }
                                        .buttonStyle(TvActionButtonStyle(variant: .secondary))
                                    }

                                    if vm.nativeCore != nil {
                                        let queueStatus = container.downloadQueue.status(for: detail.id)
                                        if vm.isCachedLocally {
                                            Button(role: .destructive) { vm.deleteCachedRom() } label: {
                                                Label("Remove Cache", systemImage: "trash")
                                                    .frame(maxWidth: .infinity, alignment: .leading)
                                            }
                                            .buttonStyle(TvActionButtonStyle(variant: .destructive))
                                        } else if case .downloading(let progress) = queueStatus {
                                            Button(role: .destructive) { vm.cancelDownload() } label: {
                                                Label("Cancel (\(Int((min(max(progress, 0), 1) * 100).rounded()))%)", systemImage: "xmark.circle")
                                                    .frame(maxWidth: .infinity, alignment: .leading)
                                            }
                                            .buttonStyle(TvActionButtonStyle(variant: .destructive))
                                        } else if case .queued = queueStatus {
                                            Button(role: .destructive) { vm.cancelDownload() } label: {
                                                Label("Cancel Queue", systemImage: "clock.fill")
                                                    .frame(maxWidth: .infinity, alignment: .leading)
                                            }
                                            .buttonStyle(TvActionButtonStyle(variant: .destructive))
                                        } else {
                                            Button { Task { await vm.downloadOnly() } } label: {
                                                Label("Download", systemImage: "arrow.down.circle")
                                                    .frame(maxWidth: .infinity, alignment: .leading)
                                            }
                                            .buttonStyle(TvActionButtonStyle(variant: .secondary))
                                        }
                                    }
                                }

                                if let progress = vm.downloadProgress {
                                    ProgressView(value: progress)
                                        .frame(maxWidth: 480)
                                } else if case .downloading(let queueProgress) = container.downloadQueue.status(for: detail.id) {
                                    VStack(alignment: .leading, spacing: 8) {
                                        Text("Downloading… \(Int((min(max(queueProgress, 0), 1) * 100).rounded()))%")
                                            .font(.callout)
                                            .foregroundStyle(palette.romm300)
                                        ProgressView(value: min(max(queueProgress, 0.0), 1.0))
                                            .frame(maxWidth: 480)
                                    }
                                } else if case .failed(let message) = container.downloadQueue.status(for: detail.id) {
                                    Text("Download failed: \(message)")
                                        .font(.callout)
                                        .foregroundStyle(.red)
                                } else if let status = vm.statusMessage {
                                    HStack(spacing: 12) {
                                        if vm.isWorking { ProgressView() }
                                        else { Image(systemName: "checkmark.circle.fill").foregroundStyle(.green) }
                                        Text(status).font(.callout).foregroundStyle(palette.textSecondary)
                                    }
                                }

                                if let err = vm.errorMessage {
                                    Text(err).font(.callout).foregroundStyle(.red)
                                }

                                if let summary = detail.summary {
                                    Text(summary)
                                        .font(.callout)
                                        .foregroundStyle(palette.textSecondary)
                                        .lineLimit(6)
                                        .padding(.top, 8)
                                }
                            }
                            Spacer(minLength: 0)
                        }

                        if !detail.screenshotUrls.isEmpty {
                            VStack(alignment: .leading, spacing: 18) {
                                Text("Screenshots").font(.title3.bold()).foregroundStyle(palette.textPrimary)
                                ScrollView(.horizontal, showsIndicators: false) {
                                    HStack(spacing: 28) {
                                        ForEach(detail.screenshotUrls, id: \.self) { url in
                                            RommAsyncImage(urlString: url, contentMode: .fill) { palette.stageLo }
                                                .frame(width: 460, height: 270)
                                                .clipped()
                                                .clipShape(RoundedRectangle(cornerRadius: 16))
                                        }
                                    }
                                }
                            }
                        }
                    }
                    .padding(60)
                }
            }
        }
        .task {
            if vm.detail == nil { await vm.load() }
        }
        .onChange(of: container.downloadQueue.completedVersion) { _ in
            vm.refreshCachedStatus()
        }
        .sheet(isPresented: $showSavePicker) { TvSavePickerSheet(vm: vm) }
        .sheet(isPresented: $showVersionPicker) { TvVersionPickerSheet(vm: vm) }
        .sheet(isPresented: $showCollectionPicker) { TvCollectionPickerSheet(vm: vm) }
        .sheet(isPresented: $showVideoPreview) {
            if let str = vm.detail?.videoUrl, let url = URL(string: str) {
                VideoPlayer(player: AVPlayer(url: url)).ignoresSafeArea()
            }
        }
        .sheet(item: $vm.activeConflict) { conflict in
            TvSaveConflictSheet(conflict: conflict) { choice in
                Task { await vm.resolveConflict(choice: choice) }
            }
        }
        .onChange(of: vm.pendingNativeLaunch) { request in
            guard let request else { return }
            vm.pendingNativeLaunch = nil
            sessionPresenter.launchNative(request) {
                Task { await vm.refreshSavesAndStates() }
            }
        }
        .onChange(of: vm.pendingStreamLaunch) { request in
            guard let request else { return }
            vm.pendingStreamLaunch = nil
            sessionPresenter.launchStream(request)
        }
    }

    private func chip(_ text: String) -> some View {
        Text(text)
            .font(.caption.weight(.semibold))
            .padding(.horizontal, 14)
            .padding(.vertical, 6)
            .background(palette.stageLo.opacity(0.75))
            .foregroundStyle(palette.romm200)
            .clipShape(Capsule())
    }
}

private struct TvSavePickerSheet: View {
    @ObservedObject var vm: RomDetailViewModel
    @Environment(\.dismiss) private var dismiss

    var body: some View {
        NavigationStack {
            List {
                Section("Quick Options") {
                    Button("Latest Save") {
                        vm.selectedNativeSave = .latest
                        vm.selectedStreamResume = .latest
                        dismiss()
                    }
                    Button("Start Fresh (No Save)") {
                        vm.selectedNativeSave = .startFresh
                        vm.selectedStreamResume = .fresh
                        dismiss()
                    }
                }
                Section("Save Slots (RomM 5.4+)") {
                    ForEach(SaveSlotConstants.defaultSlots, id: \.self) { slot in
                        Button("Use slot: \(slot)") {
                            vm.selectedNativeSave = .slot(slot)
                            dismiss()
                        }
                    }
                }
                if !vm.serverSaves.isEmpty {
                    Section("Cloud Save Files") {
                        ForEach(vm.serverSaves) { save in
                            Button("\(save.fileName) (\(save.slot ?? "default"))") {
                                vm.selectedNativeSave = .serverSave(save)
                                vm.selectedStreamResume = .save(saveId: save.saveId, label: save.fileName)
                                dismiss()
                            }
                        }
                    }
                }
                if !vm.streamStates.isEmpty {
                    Section("Stream Save States") {
                        ForEach(vm.streamStates) { state in
                            Button(state.fileName) {
                                vm.selectedStreamResume = .state(stateId: state.stateId, label: state.fileName)
                                dismiss()
                            }
                        }
                    }
                }
            }
            .navigationTitle("Choose Save / State")
        }
    }
}

private struct TvVersionPickerSheet: View {
    @ObservedObject var vm: RomDetailViewModel
    @Environment(\.dismiss) private var dismiss

    var body: some View {
        NavigationStack {
            List {
                if let current = vm.detail {
                    Section("Current") {
                        Text(current.fileName.isEmpty ? current.title : current.fileName)
                    }
                    Section("Other Versions / Discs") {
                        ForEach(current.siblingRoms) { sib in
                            Button(sib.fileName.isEmpty ? sib.title : sib.fileName) {
                                dismiss()
                                Task { await vm.switchVersion(to: sib.id) }
                            }
                        }
                    }
                }
            }
            .navigationTitle("Choose Version")
        }
    }
}

private struct TvCollectionPickerSheet: View {
    @ObservedObject var vm: RomDetailViewModel
    @Environment(\.dismiss) private var dismiss

    var body: some View {
        NavigationStack {
            List {
                ForEach(vm.collections) { col in
                    let isMember = col.romIds.contains(vm.romId)
                    Button {
                        Task { await vm.toggleCollectionMembership(col) }
                    } label: {
                        HStack {
                            Text(col.name)
                            Spacer()
                            if isMember { Image(systemName: "checkmark") }
                        }
                    }
                }
            }
            .navigationTitle("Collections")
        }
    }
}

private struct TvSaveConflictSheet: View {
    let conflict: SaveConflictInfo
    let onResolve: (ConflictResolutionChoice) -> Void
    @Environment(\.dismiss) private var dismiss

    var body: some View {
        VStack(spacing: 28) {
            Text("Save Conflict Detected").font(.title2.bold())
            Text("Both this Apple TV and your RomM server have newer saves for \(conflict.romTitle) (slot: \(conflict.slot)).")
                .multilineTextAlignment(.center)
                .frame(maxWidth: 700)
            HStack(spacing: 32) {
                Button("Use Server Save (Backup Local)") {
                    dismiss()
                    onResolve(.keepServer)
                }
                .buttonStyle(.borderedProminent)
                Button("Keep Local Save (Overwrite Server)") {
                    dismiss()
                    onResolve(.keepLocal)
                }
                .buttonStyle(.bordered)
            }
        }
        .padding(60)
    }
}

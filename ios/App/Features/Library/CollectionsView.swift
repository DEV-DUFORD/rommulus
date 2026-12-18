import SwiftUI
import RomMulusCore

struct CollectionsView: View {
    @StateObject private var vm: CollectionsViewModel
    @EnvironmentObject private var container: AppContainer
    @EnvironmentObject private var gamepadNavigator: AppGamepadNavigator
    @Environment(\.rommPalette) private var palette
    @State private var showNewCollectionAlert = false
    @State private var newCollectionName = ""
    let onNavigate: (AppNavRoute) -> Void

    private let screenId = "tab.\(AppTab.collections.rawValue)"
    private let columns = [GridItem(.adaptive(minimum: 150, maximum: 220), spacing: 14)]

    init(container: AppContainer, onNavigate: @escaping (AppNavRoute) -> Void = { _ in }) {
        _vm = StateObject(wrappedValue: CollectionsViewModel(container: container))
        self.onNavigate = onNavigate
    }

    var body: some View {
        ZStack {
            palette.backgroundGradient.ignoresSafeArea()
            ScrollViewReader { proxy in
                ScrollView {
                    if vm.isLoading && vm.collections.isEmpty {
                        ProgressView("Loading collections…")
                            .tint(palette.romm400)
                            .padding(.top, 80)
                    } else if vm.collections.isEmpty {
                        VStack(spacing: 12) {
                            Image(systemName: "rectangle.stack")
                                .font(.system(size: 42))
                                .foregroundStyle(palette.textSecondary)
                            Text(vm.errorMessage ?? "No collections yet.")
                                .foregroundStyle(palette.textSecondary)
                        }
                        .padding(.top, 80)
                    } else {
                        LazyVGrid(columns: columns, spacing: 14) {
                            ForEach(vm.collections) { col in
                                Button {
                                    onNavigate(.romGridCollection(collectionId: col.id, title: col.name))
                                } label: {
                                    GameCardView(
                                        title: col.name,
                                        subtitle: "\(col.romCount) games",
                                        coverUrl: col.coverUrl
                                    )
                                }
                                .buttonStyle(.plain)
                                .gamepadFocusable(id: "col-\(col.id)", screenId: screenId) {
                                    onNavigate(.romGridCollection(collectionId: col.id, title: col.name))
                                }
                            }
                        }
                        .padding(16)
                    }
                }
                .refreshable { await Task { await vm.load() }.value }
                .onAppear {
                    gamepadNavigator.registerScrollHandler(screenId: screenId) { targetId in
                        withAnimation(.easeOut(duration: 0.18)) {
                            proxy.scrollTo(targetId, anchor: .center)
                        }
                    }
                }
            }
        }
        .navigationTitle("Collections")
        .toolbar {
            ToolbarItem(placement: .topBarLeading) {
                Button {
                    newCollectionName = ""
                    showNewCollectionAlert = true
                } label: {
                    Image(systemName: "plus")
                }
                .accessibilityLabel("New Collection")
            }
        }
        .alert("New Collection", isPresented: $showNewCollectionAlert) {
            TextField("Collection name", text: $newCollectionName)
            Button("Create") {
                let name = newCollectionName
                Task { _ = await vm.createCollection(name: name) }
            }
            Button("Cancel", role: .cancel) {}
        }
        .task {
            if vm.collections.isEmpty { await vm.load() }
        }
    }
}

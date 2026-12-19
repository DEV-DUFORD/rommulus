import SwiftUI
import RomMulusCore

/// Interactive Touch Layout Editor supporting live orientation switching between independent
/// landscape and portrait layouts, with opposite-half auto-docking inspector and two-step tap-then-drag.
struct TouchLayoutEditorView: View {
    let coreId: String
    let landscapeDefaults: ConsoleTouchLayout
    let portraitDefaults: ConsoleTouchLayout
    @State private var landscapeLayout: ConsoleTouchLayout
    @State private var portraitLayout: ConsoleTouchLayout
    @State private var editingLandscape: Bool
    @State private var selectedControlId: String?
    @State private var dragStartCenters: [String: NormalizedPoint] = [:]
    let onSave: (_ landscapeDoc: TouchLayoutOverrideDocument, _ portraitDoc: TouchLayoutOverrideDocument) -> Void
    let onResetOrientation: (_ isLandscape: Bool) -> Void
    @Environment(\.dismiss) private var dismiss

    init(
        coreId: String,
        initialLandscape: Bool,
        landscapeDefaults: ConsoleTouchLayout,
        landscapeCurrent: ConsoleTouchLayout,
        portraitDefaults: ConsoleTouchLayout,
        portraitCurrent: ConsoleTouchLayout,
        onSave: @escaping (_ landscapeDoc: TouchLayoutOverrideDocument, _ portraitDoc: TouchLayoutOverrideDocument) -> Void,
        onResetOrientation: @escaping (_ isLandscape: Bool) -> Void
    ) {
        self.coreId = coreId
        self.landscapeDefaults = landscapeDefaults
        self.portraitDefaults = portraitDefaults
        _landscapeLayout = State(initialValue: landscapeCurrent)
        _portraitLayout = State(initialValue: portraitCurrent)
        _editingLandscape = State(initialValue: initialLandscape)
        _selectedControlId = State(initialValue: nil)
        self.onSave = onSave
        self.onResetOrientation = onResetOrientation
    }

    private var activeLayoutBinding: Binding<ConsoleTouchLayout> {
        editingLandscape ? $landscapeLayout : $portraitLayout
    }

    private var activeLayout: ConsoleTouchLayout {
        editingLandscape ? landscapeLayout : portraitLayout
    }

    private var selectedIndex: Int? {
        guard let id = selectedControlId else { return nil }
        return activeLayout.controls.firstIndex { $0.visualId == id }
    }

    var body: some View {
        ZStack {
            Color.black.ignoresSafeArea()

            // Interactive canvas: automatically switches between portrait and landscape layouts on rotation.
            GeometryReader { geo in
                let size = geo.size
                let nowLandscape = size.width >= size.height

                ZStack {
                    ForEach(activeLayoutBinding.controls) { $control in
                        let rawW = max(36, control.size.width * size.width)
                        let rawH = max(32, control.size.height * size.height)
                        let isSquareShape = isSquareOrCircle(control)
                        let displayW = isSquareShape ? min(rawW, rawH) : rawW
                        let displayH = isSquareShape ? min(rawW, rawH) : rawH
                        let isSelected = selectedControlId == control.visualId

                        controlPreviewShape(control, isSelected: isSelected)
                            .overlay(
                                Text(labelFor(control))
                                    .font(.caption2.bold())
                                    .foregroundStyle(.white)
                            )
                            .frame(width: displayW, height: displayH)
                            .opacity(control.visible ? control.opacity : 0.2)
                            .position(x: control.center.x * size.width, y: control.center.y * size.height)
                            .onTapGesture {
                                selectedControlId = control.visualId
                            }
                            .gesture(
                                DragGesture(minimumDistance: 6)
                                    .onChanged { value in
                                        guard selectedControlId == control.visualId else { return }
                                        let start = dragStartCenters[control.visualId] ?? control.center
                                        if dragStartCenters[control.visualId] == nil {
                                            dragStartCenters[control.visualId] = start
                                        }
                                        let nx = start.x + Double(value.translation.width / max(1, size.width))
                                        let ny = start.y + Double(value.translation.height / max(1, size.height))
                                        control.center = NormalizedPoint(x: nx, y: ny)
                                    }
                                    .onEnded { _ in
                                        if selectedControlId != control.visualId {
                                            selectedControlId = control.visualId
                                        }
                                        dragStartCenters.removeValue(forKey: control.visualId)
                                    }
                            )
                    }
                }
                .onAppear {
                    if editingLandscape != nowLandscape {
                        editingLandscape = nowLandscape
                        selectedControlId = nil
                        dragStartCenters.removeAll()
                    }
                }
                .onChange(of: nowLandscape) { newIsLandscape in
                    editingLandscape = newIsLandscape
                    selectedControlId = nil
                    dragStartCenters.removeAll()
                }
            }
            .ignoresSafeArea()

            // Top floating toolbar + smart opposite-half inspector (never covers the selected control)
            VStack(spacing: 8) {
                HStack(spacing: 12) {
                    Button("Cancel") { dismiss() }
                        .buttonStyle(.bordered)
                    Spacer()
                    Text("\(editingLandscape ? "Landscape" : "Portrait") · Tap to Select, Drag to Move")
                        .font(.caption.bold())
                        .foregroundStyle(.white)
                        .lineLimit(1)
                        .minimumScaleFactor(0.7)
                    Spacer()
                    Button("Reset") {
                        if editingLandscape {
                            landscapeLayout = landscapeDefaults
                        } else {
                            portraitLayout = portraitDefaults
                        }
                        selectedControlId = nil
                        onResetOrientation(editingLandscape)
                    }
                    .buttonStyle(.bordered)
                    Button("Save") {
                        onSave(buildOverrideDocument(from: landscapeLayout), buildOverrideDocument(from: portraitLayout))
                        dismiss()
                    }
                    .buttonStyle(.borderedProminent)
                }
                .padding(.horizontal, 16)
                .padding(.top, 10)

                if let idx = selectedIndex, activeLayout.controls[idx].center.y >= 0.45 {
                    inspectorCard(index: idx)
                        .transition(.opacity.combined(with: .move(edge: .top)))
                }

                Spacer()

                if let idx = selectedIndex, activeLayout.controls[idx].center.y < 0.45 {
                    inspectorCard(index: idx)
                        .padding(.bottom, 12)
                        .transition(.opacity.combined(with: .move(edge: .bottom)))
                }
            }
            .animation(.easeInOut(duration: 0.18), value: selectedControlId)
        }
    }

    @ViewBuilder
    private func controlPreviewShape(_ control: TouchControlDefinition, isSelected: Bool) -> some View {
        let fill = isSelected ? Color.cyan.opacity(0.45) : Color.white.opacity(0.22)
        let stroke = isSelected ? Color.cyan : Color.white.opacity(0.75)
        let lw: CGFloat = isSelected ? 2.5 : 1.5
        switch control.kind {
        case .button(_, _, .circle), .stick:
            Circle()
                .fill(fill)
                .overlay(Circle().stroke(stroke, lineWidth: lw))
        default:
            RoundedRectangle(cornerRadius: 12)
                .fill(fill)
                .overlay(RoundedRectangle(cornerRadius: 12).stroke(stroke, lineWidth: lw))
        }
    }

    private func isSquareOrCircle(_ control: TouchControlDefinition) -> Bool {
        switch control.kind {
        case .dpad, .stick, .button(_, _, .circle):
            return true
        case .button(_, _, .roundedRect), .menu:
            return false
        }
    }

    private func inspectorCard(index idx: Int) -> some View {
        let controlBinding = activeLayoutBinding.controls[idx]
        return VStack(spacing: 6) {
            HStack(spacing: 10) {
                Text(labelFor(activeLayout.controls[idx]))
                    .font(.caption.bold())
                    .foregroundStyle(.cyan)
                Spacer()
                Toggle("Shown", isOn: controlBinding.visible)
                    .labelsHidden()
                    .scaleEffect(0.85)
                Text(activeLayout.controls[idx].visible ? "Shown" : "Hidden")
                    .font(.caption2)
                    .foregroundStyle(.white.opacity(0.75))
                Button {
                    selectedControlId = nil
                } label: {
                    Image(systemName: "xmark.circle.fill")
                        .font(.subheadline)
                        .foregroundStyle(.white.opacity(0.7))
                }
                .buttonStyle(.plain)
            }
            HStack(spacing: 14) {
                HStack(spacing: 6) {
                    Text("Size").font(.caption2.bold()).foregroundStyle(.white.opacity(0.85))
                    Slider(
                        value: Binding(
                            get: { activeLayout.controls[idx].size.width },
                            set: { newW in
                                let cur = activeLayout.controls[idx].size
                                let ratio = cur.height / max(0.01, cur.width)
                                controlBinding.size.wrappedValue = NormalizedSize(width: newW, height: newW * ratio)
                            }
                        ),
                        in: 0.05...0.48
                    )
                }
                HStack(spacing: 6) {
                    Text("Opacity").font(.caption2.bold()).foregroundStyle(.white.opacity(0.85))
                    Slider(value: controlBinding.opacity, in: 0.15...1.0)
                }
            }
        }
        .padding(.horizontal, 14)
        .padding(.vertical, 10)
        .frame(maxWidth: 520)
        .background(Color.black.opacity(0.82))
        .overlay(RoundedRectangle(cornerRadius: 14).stroke(Color.cyan.opacity(0.45), lineWidth: 1))
        .clipShape(RoundedRectangle(cornerRadius: 14))
        .padding(.horizontal, 16)
    }

    private func labelFor(_ control: TouchControlDefinition) -> String {
        switch control.kind {
        case .button(_, let label, _): return label
        case .dpad: return "D-PAD"
        case .stick(let isRight): return isRight ? "R-STICK" : "L-STICK"
        case .menu: return "MENU"
        }
    }

    private func buildOverrideDocument(from layout: ConsoleTouchLayout) -> TouchLayoutOverrideDocument {
        var map: [String: TouchLayoutOverride] = [:]
        for control in layout.controls {
            map[control.visualId] = TouchLayoutOverride(
                center: control.center,
                size: control.size,
                opacity: control.opacity,
                visible: control.visible
            )
        }
        return TouchLayoutOverrideDocument(
            layoutId: layout.layoutId,
            coreId: layout.coreId,
            controls: map
        )
    }
}

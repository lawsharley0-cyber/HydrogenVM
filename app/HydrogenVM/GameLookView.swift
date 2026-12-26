import SwiftUI

/// "Sharper and looks": how the game's finished picture is changed on its way to the display. The picture at the top is the
/// game's own, with a line to drag between before and after. The maths is the engine's (runtime/gl/Finish.hpp), so what is
/// shown here is what the player gets.
struct GameLookView: View {
    let app: InstalledApp
    @AppStorage private var sharp: Bool
    @AppStorage private var look: String
    @State private var pictures: Pictures?
    @State private var noPicture = false
    /// Where the line between before and after is, 0...1.
    @State private var line = 0.5

    private struct Pictures: @unchecked Sendable { let before, after: CGImage }   // an image never changes
    private struct Wanted: Equatable { let sharp: Bool; let look: String }

    init(app: InstalledApp) {
        self.app = app
        let id = app.info.bundleIdentifier
        _sharp = AppStorage(wrappedValue: false, PlaySettings.key(.sharp2D, id))
        _look = AppStorage(wrappedValue: "", PlaySettings.key(.look, id))
    }

    var body: some View {
        GeometryReader { page in
            // The picture stays while the choices scroll, so that each tap shows what it does.
            VStack(spacing: 0) {
                if let pictures {
                    // A wide one is as wide as the page, a tall one leaves room for the choices.
                    let width = max(page.size.width - 32, 1), shape = Double(pictures.before.height) / Double(max(pictures.before.width, 1))
                    BeforeAndAfter(before: pictures.before, after: pictures.after, line: $line)
                        .frame(width: width, height: min(width * shape, page.size.height * 0.45))
                        .padding(.vertical, 12)
                }
                choices
            }
        }
        .background { LinenBackground().ignoresSafeArea() }
        .navigationTitle("Sharper and looks")
        .navigationBarTitleDisplayMode(.inline)
        .task(id: Wanted(sharp: sharp, look: look)) { await draw() }
    }

    private var choices: some View {
        List {
            if noPicture {
                Section { Text("Play the game once, and you can compare here.").font(.footnote).foregroundStyle(Gloss.inkSoft) }
                    .listRowBackground(Gloss.card)
            }
            Section {
                Toggle(isOn: $sharp) {
                    Text("Sharper 2D").foregroundStyle(Gloss.ink)
                    Text("Old games were drawn for a small screen. Their edges are followed when the picture grows, so they stay crisp.")
                        .font(.footnote).foregroundStyle(Gloss.inkSoft)
                }
                .accessibilityIdentifier("look-sharp")
            }
            .listRowBackground(Gloss.card)
            Section("Look") { rows(PictureLook.allCases.filter { !$0.helpsToSee }) }
                .listRowBackground(Gloss.card)
            Section {
                rows(PictureLook.allCases.filter(\.helpsToSee))
            } header: { Text("For color-blind players") } footer: { Text(footnote) }
            .listRowBackground(Gloss.card)
        }
        .glossList()
    }

    private var footnote: String {
        let start = "Changes apply the next time the game starts. The game itself isn't changed."
        return RunModel.softwareRendering(for: app.info.bundleIdentifier)
            ? "The software renderer is on for this game, so only the colors change. " + start : start
    }

    private func rows(_ looks: [PictureLook]) -> some View {
        ForEach(looks) { one in
            Button { look = one.rawValue } label: {
                HStack {
                    VStack(alignment: .leading, spacing: 2) {
                        Text(one.title).foregroundStyle(Gloss.ink)
                        Text(one.detail).font(.footnote).foregroundStyle(Gloss.inkSoft)
                    }
                    Spacer()
                    if one.rawValue == look { Image(systemName: "checkmark").fontWeight(.bold).foregroundStyle(Gloss.link) }
                }
                .contentShape(.rect)
            }
            .buttonStyle(.plain)
            .accessibilityAddTraits(one.rawValue == look ? .isSelected : [])
            .accessibilityIdentifier("look-\(one.rawValue.isEmpty ? "none" : one.rawValue)")
        }
    }

    /// The last picture of whoever plays, else the one that the game starts with.
    private func draw() async {
        let app = app, sharp = sharp, look = look, native = UIScreen.main.nativeBounds.size
        let made = await Task.detached(priority: .userInitiated) { () -> Pictures? in
            // With mods on, the game goes on in a save of its own.
            let modded = app.modStore.launch?.save.picture, own = app.save.picture, launch = PictureLook.launchPicture(in: app.bundleDir)
            let source = [modded, own, launch].compactMap { $0 }.lazy
                .compactMap { HVMEngine.decodeImage(atPath: $0.path(percentEncoded: false)) }.first
            let display = Int(min(native.width, native.height))
            guard let source, let before = HVMEngine.finishedPicture(source, look: "", sharp: false, forDisplay: display),
                  let after = HVMEngine.finishedPicture(source, look: look, sharp: sharp, forDisplay: display) else { return nil }
            return Pictures(before: before, after: after)
        }.value
        guard !Task.isCancelled else { return }
        pictures = made
        noPicture = made == nil
    }
}

/// Two pictures of the same size on top of each other, and a line to drag between them.
private struct BeforeAndAfter: View {
    let before, after: CGImage
    @Binding var line: Double

    var body: some View {
        Image(decorative: before, scale: 1).resizable()
            .overlay {
                GeometryReader { space in
                    let at = space.size.width * line
                    Image(decorative: after, scale: 1).resizable()
                        .mask(alignment: .trailing) { Rectangle().frame(width: max(0, space.size.width - at)) }
                    Rectangle().fill(.white).frame(width: 2).shadow(color: .black.opacity(0.6), radius: 2)
                        .overlay {
                            Image(systemName: "arrow.left.and.right")
                                .font(.system(size: 13, weight: .bold)).foregroundStyle(.black)
                                .frame(width: 34, height: 34).background(.white, in: .circle).shadow(color: .black.opacity(0.4), radius: 3)
                        }
                        .position(x: at, y: space.size.height / 2)
                    Color.clear.contentShape(.rect)
                        .gesture(SidewaysDrag { x in line = min(max(x / space.size.width, 0), 1) })
                }
            }
            .overlay(alignment: .topLeading) { label("Before").opacity(line > 0.25 ? 1 : 0) }
            .overlay(alignment: .topTrailing) { label("After").opacity(line < 0.75 ? 1 : 0) }
            .aspectRatio(CGFloat(before.width) / CGFloat(before.height), contentMode: .fit)
            .clipShape(.rect(cornerRadius: 10, style: .continuous))
            .accessibilityElement()
            .accessibilityLabel("The game before and after")
            .accessibilityValue("\(Int((1 - line) * 100)) percent after")
            .accessibilityAdjustableAction { line = min(max(line + ($0 == .increment ? -0.1 : 0.1), 0), 1) }
            .accessibilityIdentifier("look-compare")
    }

    private func label(_ text: String) -> some View {
        Text(text).font(.caption.weight(.semibold)).foregroundStyle(.white)
            .padding(.horizontal, 8).padding(.vertical, 3).background(.black.opacity(0.55), in: .capsule).padding(8)
            .allowsHitTesting(false)
    }
}

/// A drag to the left or right, and nothing else. The page's own gestures wait until it is clear which one it is, or a drag
/// to the right would go back a page.
private struct SidewaysDrag: UIGestureRecognizerRepresentable {
    /// Where the finger is, from the left edge.
    let moved: (CGFloat) -> Void

    func makeCoordinator(converter: CoordinateSpaceConverter) -> Judge { Judge() }

    func makeUIGestureRecognizer(context: Context) -> UIPanGestureRecognizer {
        let pan = UIPanGestureRecognizer()
        pan.maximumNumberOfTouches = 1
        pan.delegate = context.coordinator
        return pan
    }

    func handleUIGestureRecognizerAction(_ pan: UIPanGestureRecognizer, context: Context) {
        if pan.state == .began || pan.state == .changed { moved(context.converter.localLocation.x) }
    }

    final class Judge: NSObject, UIGestureRecognizerDelegate {
        func gestureRecognizerShouldBegin(_ gesture: UIGestureRecognizer) -> Bool {
            guard let pan = gesture as? UIPanGestureRecognizer else { return true }
            let speed = pan.velocity(in: pan.view)
            return abs(speed.x) > abs(speed.y)
        }

        func gestureRecognizer(_ gesture: UIGestureRecognizer, shouldBeRequiredToFailBy other: UIGestureRecognizer) -> Bool { true }
    }
}

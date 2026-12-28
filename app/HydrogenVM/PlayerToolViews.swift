import SwiftUI

/// A round button over the game (see ToolButton): tap, hold, or drag it to another place.
struct FloatingTool<Face: View>: View {
    let name: String
    /// What VoiceOver says about it.
    let value: String
    let tool: String
    let bundleID: String
    let screen: CGSize
    @Binding var button: ToolButton
    /// It opens something, and is never on.
    let opens: (() -> Void)?
    @ViewBuilder let face: Face
    @State private var place: ToolPlace
    @State private var offset = CGSize.zero
    /// Goes back by itself when the system takes the finger away, and then nothing else says so.
    @GestureState private var isTouched = false

    init(_ name: String, value: String, tool: String, usual: ToolPlace, bundleID: String, screen: CGSize, button: Binding<ToolButton>,
         opens: (() -> Void)? = nil, @ViewBuilder face: () -> Face) {
        self.name = name
        self.value = value
        self.tool = tool
        self.bundleID = bundleID
        self.screen = screen
        self.opens = opens
        self.face = face()
        _button = button
        _place = State(initialValue: ToolPlace.load(tool, bundleID, usual: usual))
    }

    private var now: TimeInterval { ProcessInfo.processInfo.systemUptime }

    var body: some View {
        let center = place.center(in: screen)
        face
            .foregroundStyle(button.isOn ? .black : .white)
            .frame(width: ToolPlace.size, height: ToolPlace.size)
            .background(button.isOn ? AnyShapeStyle(Color.yellow) : AnyShapeStyle(Color.black.opacity(0.45)), in: .circle)
            .overlay {
                Ellipse().fill(LinearGradient(colors: [.white.opacity(0.65), .white.opacity(0.08)], startPoint: .top, endPoint: .bottom))
                    .frame(width: ToolPlace.size * 0.8, height: ToolPlace.size * 0.46).offset(y: -ToolPlace.size * 0.24)
                    .allowsHitTesting(false)
            }
            .overlay(Circle().strokeBorder(.white.opacity(0.7), lineWidth: 1.5))
            .opacity(button.isOn || isTouched ? 0.95 : 0.7)
            .scaleEffect(isTouched ? 1.12 : 1)
            .contentShape(.circle)
            .gesture(DragGesture(minimumDistance: 0, coordinateSpace: .global)
                .updating($isTouched) { _, touched, _ in touched = true }
                .onChanged { drag in
                    button.down(at: now)
                    button.move(by: drag.translation)
                    if button.isDragged { offset = drag.translation }
                }
                .onEnded { _ in lifted(byPlayer: true) })
            .onChange(of: isTouched) { _, touched in
                if !touched, button.isPressed { lifted(byPlayer: false) }
            }
            .animation(.easeOut(duration: 0.12), value: isTouched)
            .accessibilityElement(children: .ignore)
            .accessibilityLabel(name)
            .accessibilityValue(value)
            .accessibilityHint(opens == nil ? "Tap to switch it on or off, hold it for a moment only, or drag it somewhere else." : "Opens a page. Drag it to put it somewhere else.")
            .accessibilityAddTraits(.isButton)
            .accessibilityAction { if let opens { opens() } else { button = ToolButton(isOn: !button.isOn) } }
            .accessibilityIdentifier("player-tool-\(tool)")
            .position(x: center.x + offset.width, y: center.y + offset.height)   // last: from here on it is as large as the screen
    }

    /// Not `byPlayer`: the system took the finger away.
    private func lifted(byPlayer: Bool) {
        let isTap = byPlayer && !button.isDragged
        if button.isDragged {
            let center = place.center(in: screen)
            place = ToolPlace(center: CGPoint(x: center.x + offset.width, y: center.y + offset.height), in: screen)
            place.save(tool, bundleID)
        }
        offset = .zero
        button.up(at: now)
        guard let opens else { return }
        button = ToolButton()
        if isTap { opens() }
    }
}

/// The spot that the helping finger touches, for as long as it does.
struct HelpingFingerMark: View {
    let spot: NormalizedTargetPoint
    let picture: CGRect

    var body: some View {
        Circle()
            .strokeBorder(.yellow.opacity(0.8), lineWidth: 2)
            .frame(width: 34, height: 34)
            .shadow(color: .black.opacity(0.5), radius: 1)
            .position(x: picture.minX + picture.width * spot.u, y: picture.minY + picture.height * spot.v)
            .allowsHitTesting(false)
            .accessibilityHidden(true)
    }
}

/// Asks for the spot: the next tap on the game is it, and the game gets nothing of that tap.
struct HelpingFingerSpot: View {
    let picture: CGRect
    let choose: (NormalizedTargetPoint?) -> Void

    var body: some View {
        ZStack(alignment: .top) {
            Color.black.opacity(0.35)
                .contentShape(.rect)
                .gesture(SpatialTapGesture().onEnded { tap in
                    guard picture.width > 0, picture.height > 0, picture.contains(tap.location) else { return }
                    choose(NormalizedTargetPoint(u: (tap.location.x - picture.minX) / picture.width, v: (tap.location.y - picture.minY) / picture.height, margin: 0))
                })
                .accessibilityIdentifier("player-finger-spot")
            HStack(spacing: 12) {
                Image(systemName: "hand.tap.fill").foregroundStyle(.yellow)
                Text("Tap the spot that the finger should touch.").font(.old(16, .bold)).foregroundStyle(.white)
                Button("Cancel") { choose(nil) }
                    .glassButton()
                    .accessibilityIdentifier("player-finger-cancel")
            }
            .padding(.horizontal, 16).padding(.vertical, 10)
            .glass(radius: 14)
            .padding(.top, 60).padding(.horizontal, 16)
        }
    }
}

// MARK: Chaos mode and the player's own rules

/// Upside down, shaking, tiny. The view that takes the touches is turned with the picture, so everything is where it is seen.
/// Always the same views: another one would need another picture of the game.
struct EffectPose: ViewModifier {
    let play: PlayDirector
    let area: CGSize
    @State private var time = 0.0

    func body(content: Content) -> some View {
        let effect = play.shown.first { $0.kind == .place }, pose = RunningEffects.pose(effect, at: time)
        content
            .scaleEffect(x: pose.width, y: pose.height)
            .rotationEffect(.degrees(pose.turn))
            .offset(x: pose.x * area.width, y: pose.y * area.height)
            .animation(.spring(response: 0.5, dampingFraction: 0.75), value: effect)
            .task(id: effect) { await tick($time, for: effect) }
    }
}

/// All dark, but for a light that wanders over the game.
struct LightsOut: View {
    let play: PlayDirector
    @State private var time = 0.0
    private var effect: PlayEffect? { play.shown.first { $0.kind == .cover } }

    var body: some View {
        GeometryReader { space in
            if effect == .torch {
                let light = RunningEffects.light(at: time), radius = min(space.size.width, space.size.height) * 0.3
                RadialGradient(stops: [.init(color: .clear, location: 0), .init(color: .clear, location: 0.6), .init(color: .black.opacity(0.96), location: 1)],
                               center: UnitPoint(x: light.x, y: light.y), startRadius: 0, endRadius: radius)
            }
        }
        .allowsHitTesting(false)
        .accessibilityHidden(true)
        .task(id: effect) { await tick($time, for: effect) }
    }
}

@MainActor private func tick(_ time: Binding<Double>, for effect: PlayEffect?) async {
    time.wrappedValue = 0
    guard effect?.moves == true else { return }
    let began = ProcessInfo.processInfo.systemUptime
    while !Task.isCancelled {
        try? await Task.sleep(for: .milliseconds(16))
        time.wrappedValue = ProcessInfo.processInfo.systemUptime - began
    }
}

struct PlayBanner: View {
    let play: PlayDirector
    var body: some View {
        ZStack {
            if let banner = play.banner {
                Label(banner.text, systemImage: banner.symbol)
                    .font(.old(20, .bold)).foregroundStyle(.white).multilineTextAlignment(.center)
                    .padding(.horizontal, 18).padding(.vertical, 10)
                    .glass(radius: 14)
                    .id(banner.id)
                    .transition(.scale(scale: 0.6).combined(with: .opacity))
                    .accessibilityIdentifier("player-banner")
            }
        }
        .animation(.spring(response: 0.35, dampingFraction: 0.65), value: play.banner?.id)
        .allowsHitTesting(false)
    }
}

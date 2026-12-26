import Foundation
#if canImport(CoreGraphics)
import CoreGraphics   // Apple platforms; Foundation on Linux exports the same geometry types
#endif

// What stands over a running game because the player asked for it: a button for slow motion and fast forward, one for the
// helping finger, and one that goes back to "Change a number". No UI here: tools/tests/swift/PlayerTests.swift tests it.

/// A round button that floats over the game. A tap switches what it is for on or off, holding it does so only for as long
/// as the finger stays, and dragging puts it somewhere else.
struct ToolButton: Equatable {
    /// A finger that stays longer holds the button.
    static let tapSeconds = 0.35
    /// A finger that goes further moves it.
    static let dragDistance: CGFloat = 14

    private(set) var isOn: Bool
    private var press: Press?
    private struct Press: Equatable {
        let since: TimeInterval
        let wasOn: Bool
        var isDrag = false
    }

    init(isOn: Bool = false) { self.isOn = isOn }

    var isPressed: Bool { press != nil }
    var isDragged: Bool { press?.isDrag == true }

    mutating func down(at time: TimeInterval) {
        guard press == nil else { return }
        press = Press(since: time, wasOn: isOn)
        isOn.toggle()   // at once: whoever holds it down is waiting for that
    }
    /// The finger is this far from where it came down.
    mutating func move(by distance: CGSize) {
        guard let press, !press.isDrag, hypot(distance.width, distance.height) > Self.dragDistance else { return }
        isOn = press.wasOn   // it only wanted to move the button
        self.press?.isDrag = true
    }
    mutating func up(at time: TimeInterval) {
        if let press, !press.isDrag, time - press.since > Self.tapSeconds { isOn = press.wasOn }
        press = nil
    }
}

/// Where a floating button stands, as a part of the way across and down, so that it is still on the screen after the phone
/// was turned.
struct ToolPlace: Equatable {
    static let size: CGFloat = 54, margin: CGFloat = 8
    var x: Double, y: Double

    init(x: Double, y: Double) {
        self.x = x.isFinite ? min(max(x, 0), 1) : 1
        self.y = y.isFinite ? min(max(y, 0), 1) : 0.5
    }
    /// The place whose middle is at `point`, or as near as the screen allows.
    init(center point: CGPoint, in screen: CGSize) {
        func part(_ at: CGFloat, _ length: CGFloat) -> Double {
            let room = length - Self.size - 2 * Self.margin
            return room > 0 ? Double((at - Self.size / 2 - Self.margin) / room) : 0
        }
        self.init(x: part(point.x, screen.width), y: part(point.y, screen.height))
    }
    func center(in screen: CGSize) -> CGPoint {
        func at(_ part: Double, _ length: CGFloat) -> CGFloat {
            Self.margin + Self.size / 2 + CGFloat(part) * max(length - Self.size - 2 * Self.margin, 0)
        }
        return CGPoint(x: at(x, screen.width), y: at(y, screen.height))
    }

    static func key(_ tool: String, _ bundleID: String) -> String { "player.tool.\(tool).\(bundleID)" }
    static func load(_ tool: String, _ bundleID: String, usual: ToolPlace, defaults: UserDefaults = .standard) -> ToolPlace {
        guard let kept = defaults.array(forKey: key(tool, bundleID)) as? [Double], kept.count == 2 else { return usual }
        return ToolPlace(x: kept[0], y: kept[1])
    }
    func save(_ tool: String, _ bundleID: String, defaults: UserDefaults = .standard) {
        defaults.set([x, y], forKey: Self.key(tool, bundleID))
    }
}

/// Slow motion and fast forward. Every start of a game is at its own speed.
struct GameSpeed: Equatable {
    static let choices = [0.25, 0.5, 1, 2, 4]
    static let tool = "speed", usualPlace = ToolPlace(x: 1, y: 0.4)

    /// What the button on the screen switches to. 1: there is no button.
    private(set) var chosen = 1.0
    var button = ToolButton()

    var now: Double { button.isOn ? chosen : 1 }
    var hasButton: Bool { chosen != 1 }

    mutating func choose(_ speed: Double) {
        guard Self.choices.contains(speed) else { return }
        chosen = speed
        button = ToolButton(isOn: speed != 1)
    }

    static func title(_ speed: Double) -> String {
        switch speed {
        case 0.25: "¼×"
        case 0.5: "½×"
        case let whole where whole == whole.rounded(): "\(Int(whole))×"
        default: String(format: "%.1f×", speed)
        }
    }
    /// For VoiceOver.
    static func spoken(_ speed: Double) -> String {
        switch speed {
        case 0.25: "a quarter of the speed"
        case 0.5: "half the speed"
        case 1: "normal speed"
        case 2: "twice as fast"
        case 4: "four times as fast"
        default: String(format: "%.1f times as fast", speed)
        }
    }
    /// What a phone reaches that isn't quick enough for the speed that was asked for. nil: it is.
    func slowed(to real: Double) -> Double? { now > 1 && real < now * 0.95 ? max(real, 1) : nil }
}

/// A finger that the player doesn't need to spare: it stays on one spot of the game, or taps it ten times a second.
struct HelpingFinger: Equatable {
    enum Mode: String, CaseIterable, Identifiable {
        case off, hold, tap
        var id: String { rawValue }
        var title: String {
            switch self {
            case .off: "Off"
            case .hold: "Holds"
            case .tap: "Taps fast"
            }
        }
    }
    enum Move: Equatable { case press, lift, wait }

    /// Beside the player's own fingers (0...5) and the on-screen controller's (6...10).
    static let index = 11
    /// Long enough for a game that looks at its touches 30 times a second.
    static let tapSeconds = 0.05
    static let tool = "finger", usualPlace = ToolPlace(x: 1, y: 0.62)

    var mode = Mode.off { didSet { if mode != oldValue { button = ToolButton() } } }
    var spot: NormalizedTargetPoint?
    var button = ToolButton()

    var hasButton: Bool { mode != .off && spot != nil }
    var works: Bool { hasButton && button.isOn }

    /// What the finger does now, and how many seconds later it asks again. In slow motion a game looks less often, so a tap
    /// has to last longer.
    func next(isDown: Bool, speed: Double) -> (move: Move, seconds: Double) {
        guard works else { return (isDown ? .lift : .wait, Self.tapSeconds) }
        if mode == .hold { return (isDown ? .wait : .press, Self.tapSeconds) }
        return (isDown ? .lift : .press, Self.tapSeconds / (speed > 0 ? speed : 1))
    }

    /// Whether a finger that is down has to let go first, to go down somewhere else.
    func letsGo(for next: HelpingFinger) -> Bool { next.spot != spot }

    static func load(_ bundleID: String, defaults: UserDefaults = .standard) -> HelpingFinger {
        var finger = HelpingFinger()
        guard let kept = defaults.dictionary(forKey: key(bundleID)) else { return finger }
        finger.mode = (kept["mode"] as? String).flatMap(Mode.init) ?? .off
        if let u = kept["u"] as? Double, let v = kept["v"] as? Double, u.isFinite, v.isFinite { finger.spot = NormalizedTargetPoint(u: u, v: v, margin: 0) }
        return finger
    }
    func save(_ bundleID: String, defaults: UserDefaults = .standard) {
        var kept: [String: Any] = ["mode": mode.rawValue]
        if let spot { kept["u"] = spot.u; kept["v"] = spot.v }
        defaults.set(kept, forKey: Self.key(bundleID))
    }
    static func key(_ bundleID: String) -> String { "player.helpingFinger.\(bundleID)" }
}

extension NumberHunt {
    /// The round button that leads back to "Change a number" while a search is under way.
    static let tool = "number", usualPlace = ToolPlace(x: 0, y: 0.4)
}

/// Nothing of a deleted game stays behind.
enum PlayerTools {
    static func forget(_ bundleID: String, defaults: UserDefaults = .standard) {
        for key in [ToolPlace.key(GameSpeed.tool, bundleID), ToolPlace.key(HelpingFinger.tool, bundleID), HelpingFinger.key(bundleID),
                    ToolPlace.key(NumberHunt.tool, bundleID)] {
            defaults.removeObject(forKey: key)
        }
    }
}

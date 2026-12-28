import Foundation

// What can happen to a running game for a while, whatever game it is: "Chaos mode" picks one by itself, the player's own
// rules ask for one, and a deed in another game can send one. No UI here: tools/tests/swift/PlayRuleTests.swift tests it.

enum PlayEffect: String, Codable, CaseIterable, Identifiable, Sendable {
    case pixels, film, negative, rainbow, waves, bubble, mirror, heat, pocket, dream
    case squeaky, deep, robot, telephone
    case slow, fast
    case upsideDown, swapped, small, shaking, swaying
    case torch

    /// Two of the same kind don't go together: the later one takes the place of the earlier.
    enum Kind: CaseIterable, Sendable { case picture, sound, time, place, cover }

    var id: String { rawValue }
    var kind: Kind {
        switch self {
        case .pixels, .film, .negative, .rainbow, .waves, .bubble, .mirror, .heat, .pocket, .dream: .picture
        case .squeaky, .deep, .robot, .telephone: .sound
        case .slow, .fast: .time
        case .upsideDown, .swapped, .small, .shaking, .swaying: .place
        case .torch: .cover
        }
    }
    var title: String {
        switch self {
        case .pixels: "Giant pixels"
        case .film: "Old film"
        case .negative: "Negative"
        case .rainbow: "Rainbow"
        case .waves: "Under water"
        case .bubble: "Bubble"
        case .mirror: "Half a mirror"
        case .heat: "Heat camera"
        case .pocket: "Pocket console"
        case .dream: "Dream"
        case .squeaky: "Squeaky voices"
        case .deep: "Giant's voice"
        case .robot: "Robot"
        case .telephone: "Old telephone"
        case .slow: "Slow motion"
        case .fast: "Twice as fast"
        case .upsideDown: "Upside down"
        case .swapped: "Left is right"
        case .small: "Tiny screen"
        case .shaking: "Earthquake"
        case .swaying: "On a ship"
        case .torch: "Lights out"
        }
    }
    var symbol: String {
        switch self {
        case .pixels: "squareshape.split.3x3"
        case .film: "film"
        case .negative: "circle.lefthalf.filled"
        case .rainbow: "rainbow"
        case .waves: "water.waves"
        case .bubble: "bubble"
        case .mirror: "rectangle.lefthalf.inset.filled"
        case .heat: "thermometer.sun"
        case .pocket: "gamecontroller"
        case .dream: "cloud"
        case .squeaky: "hare"
        case .deep: "tortoise"
        case .robot: "cpu"
        case .telephone: "phone"
        case .slow: "tortoise.fill"
        case .fast: "hare.fill"
        case .upsideDown: "arrow.up.arrow.down"
        case .swapped: "arrow.left.arrow.right"
        case .small: "arrow.down.right.and.arrow.up.left"
        case .shaking: "waveform.path"
        case .swaying: "sailboat"
        case .torch: "flashlight.on.fill"
        }
    }
    /// The app has to draw it anew all the time.
    var moves: Bool { self == .shaking || self == .swaying || self == .torch }
    /// What the engine knows it as. nil: the app does it by itself.
    var engineName: String? { kind == .picture || kind == .sound ? rawValue : nil }
}

/// The effects that are on now.
struct RunningEffects: Equatable, Sendable {
    struct One: Equatable, Sendable {
        let effect: PlayEffect
        var left: Double
    }
    private(set) var all: [One] = []

    /// The same one again only lasts longer.
    mutating func start(_ effect: PlayEffect, for seconds: Double) {
        guard seconds > 0, seconds.isFinite else { return }
        let left = all.first { $0.effect == effect }?.left ?? 0
        all.removeAll { $0.effect.kind == effect.kind }
        all.append(One(effect: effect, left: max(left, seconds)))
    }
    /// Only while the game runs.
    mutating func pass(_ seconds: Double) {
        guard !all.isEmpty else { return }
        for index in all.indices { all[index].left -= seconds }
        all.removeAll { $0.left <= 0.0001 }
    }
    mutating func stop() { self = RunningEffects() }

    func now(_ kind: PlayEffect.Kind) -> PlayEffect? { all.first { $0.effect.kind == kind }?.effect }
    var speed: Double { switch now(.time) { case .slow: 0.5; case .fast: 2; default: 1 } }

    /// Where the light is when all others are out: parts of the way across and down.
    static func light(at time: Double) -> (x: Double, y: Double) { (0.5 + 0.38 * sin(time * 0.7), 0.5 + 0.36 * sin(time * 0.93 + 1)) }

    /// How the picture lies. The view that takes the touches is turned with it, so a button is where it is seen.
    struct Pose: Equatable, Sendable {
        var turn = 0.0          // degrees
        var width = 1.0, height = 1.0
        var x = 0.0, y = 0.0    // parts of the screen
    }
    /// `time`: how long it has been there.
    static func pose(_ effect: PlayEffect?, at time: Double) -> Pose {
        switch effect {
        case .upsideDown: Pose(turn: 180)
        case .swapped: Pose(width: -1)
        case .small: Pose(width: 0.45, height: 0.45)
        case .shaking: Pose(turn: sin(time * 31) * 0.8, width: 1.02, height: 1.02, x: sin(time * 43) * 0.008, y: sin(time * 37 + 1) * 0.008)
        case .swaying: Pose(turn: sin(time * 1.3) * 7, width: 0.92, height: 0.92)
        default: Pose()
        }
    }
}

/// "Chaos mode": something else every few seconds, and nobody knows what.
struct ChaosMode: Equatable, Sendable {
    static let choices = [15, 30, 60]
    /// Before the first one, so that the player is back in the game.
    static let firstAfter = 3.0

    private(set) var isOn = false
    private(set) var every = 30
    private(set) var left = 0.0
    private var last: [PlayEffect] = []

    init(every: Int = 30) { self.every = Self.choices.contains(every) ? every : 30 }

    mutating func set(on: Bool) {
        guard on != isOn else { return }
        isOn = on
        left = Self.firstAfter
        last = []
    }
    mutating func set(every seconds: Int) {
        guard Self.choices.contains(seconds) else { return }
        every = seconds
        left = min(left, Double(seconds))
    }
    /// The one that begins now. It stays until the next one comes.
    mutating func pass<R: RandomNumberGenerator>(_ seconds: Double, using random: inout R) -> PlayEffect? {
        guard isOn else { return nil }
        left -= seconds
        guard left <= 0.0001 else { return nil }
        left = Double(every)
        // First the kind: there are many more pictures than anything else. Nothing that was there lately.
        let fresh = PlayEffect.allCases.filter { !last.contains($0) }
        let kinds = PlayEffect.Kind.allCases.filter { kind in kind != last.last?.kind && fresh.contains { $0.kind == kind } }
        guard let kind = (kinds + (kinds.contains(.picture) ? [.picture, .picture] : []) + (kinds.contains(.place) ? [.place] : [])).randomElement(using: &random),
              let next = fresh.filter({ $0.kind == kind }).randomElement(using: &random) else { return nil }
        last = Array((last + [next]).suffix(6))
        return next
    }
}

/// The same start gives the same numbers, on every phone.
struct SeededRandom: RandomNumberGenerator {
    private var state: UInt64
    init(_ seed: UInt64) { state = seed }
    mutating func next() -> UInt64 {
        state &+= 0x9e37_79b9_7f4a_7c15
        var z = state
        z = (z ^ z >> 30) &* 0xbf58_476d_1ce4_e5b9
        z = (z ^ z >> 27) &* 0x94d0_49bb_1331_11eb
        return z ^ z >> 31
    }
}

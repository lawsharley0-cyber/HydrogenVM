import Foundation

/// How smoothly a game ran, from the pictures it showed in each second.
struct PictureMeter: Equatable, Sendable {
    /// A start is always rough.
    static let settle = 10
    /// Fewer seconds than this say nothing.
    static let enough = 40

    private(set) var seconds: [Int] = []
    private var skip = settle

    /// Call once a second. `isPlaying`: not paused, and no window over the game.
    mutating func add(frames: Int, isPlaying: Bool) {
        guard isPlaying else { skip = max(skip, 2); return }
        guard skip == 0 else { skip -= 1; return }
        // It is loading, or shows a page on which nothing moves.
        guard frames > 0 else { return }
        seconds.append(frames)
        // The last ten minutes tell enough.
        if seconds.count > 600 { seconds.removeFirst() }
    }

    var hasEnough: Bool { seconds.count >= Self.enough }

    /// Made for 60 pictures a second: it ever got well above 30.
    var isFast: Bool { !seconds.isEmpty && seconds.sorted()[seconds.count * 9 / 10] > 33 }

    /// How close it came to 30 and to 60 pictures a second.
    var speed: Speed {
        func score(_ goal: Double) -> Double { seconds.isEmpty ? 0 : seconds.reduce(0) { $0 + min(1, Double($1) / goal) } / Double(seconds.count) }
        return Speed(of30: score(30), of60: score(60))
    }
    /// 0...1, for this visit alone.
    var score: Double { speed.score(isFast: isFast) }

    struct Speed: Codable, Equatable, Sendable {
        var of30 = 0.0, of60 = 0.0
        /// 0...1: how close it came to the speed that the game was made for.
        func score(isFast: Bool) -> Double { isFast ? of60 : of30 }
    }
}

/// "Enhance for me": begins with the best picture that the app can make, and takes back what this phone is too slow for or
/// what doesn't suit the game. It measures while the player simply plays, and asks one question afterwards, as no program
/// can tell whether a game looks right.
struct Enhancement: Codable, Equatable, Sendable {
    /// The settings it chooses between.
    struct Setup: Codable, Equatable, Sendable {
        /// Times the game's own resolution: 1...3.
        var scale = 1
        var fills = false
        var sharp = false

        /// "the sharpest picture, a full screen and crisp edges"
        var words: String {
            let parts = [scale > 2 ? "the sharpest picture" : scale > 1 ? "a sharper picture" : nil, fills ? "a full screen" : nil, sharp ? "crisp edges" : nil].compactMap { $0 }
            switch parts.count {
            case 0: return "the game\u{2019}s own picture"
            case 1: return parts[0]
            default: return parts.dropLast().joined(separator: ", ") + " and " + parts.last!
            }
        }
    }
    enum Answer: Sendable { case right, wrong }
    enum Ending: String, Codable, Sendable {
        /// Smooth, and it looks right.
        case best
        /// Nothing smoother is left to try.
        case slowest
        /// Less picture didn't make it smoother, so it is the game itself that is slow.
        case notThePicture
        /// Nothing was left that looked right.
        case original
    }

    /// What the next start of the game uses, and what the player keeps in the end.
    private(set) var setup: Setup
    /// As it was before, for "Undo".
    let before: Setup
    private(set) var ending: Ending?
    /// How smooth the last visit was, until the player has answered.
    private(set) var pending: PictureMeter.Speed?
    /// One visit has shown that the game was made for 60 pictures a second. From then on every visit is measured by that,
    /// those before it too: with less to draw, a game may only then get above 30.
    private var isFast = false
    /// What was taken back for speed, and how smooth it was with it.
    private var slower: Slower?
    private struct Slower: Codable, Equatable, Sendable { let setup: Setup; let speed: PictureMeter.Speed }

    static let smooth = 0.9, better = 0.05

    /// `drawsWithGPU`: the software renderer always draws in the game's own size. `canFill`: the player hasn't found out
    /// before that this game breaks on a taller screen, and it doesn't play inside the old phone.
    init(before: Setup, drawsWithGPU: Bool, canFill: Bool) {
        self.before = before
        setup = Setup(scale: drawsWithGPU ? 3 : 1, fills: canFill, sharp: drawsWithGPU)
        if setup == Setup() { ending = .best }
    }

    var isTrying: Bool { ending == nil }
    var asks: Bool { isTrying && pending != nil }

    /// The game was closed. Too short a visit counts as none.
    mutating func played(_ meter: PictureMeter) {
        guard isTrying, meter.hasEnough else { return }
        pending = meter.speed
        isFast = isFast || meter.isFast
    }

    /// The game stopped by itself, which can't be right. No question is needed.
    mutating func crashed() {
        guard isTrying else { return }
        pending = nil
        step(.wrong, .init())
    }

    mutating func answer(_ answer: Answer) {
        guard isTrying, let speed = pending else { return }
        pending = nil
        step(answer, speed)
    }

    /// What the visit that began with this has shown. `now`: the one that fits the settings as they are when it ends. nil: it
    /// is another one or none, as the player changed something meanwhile, and that stays.
    func ended(_ meter: PictureMeter, crashed: Bool, now: Enhancement?) -> Enhancement? {
        guard isTrying, self == now else { return nil }
        var new = self
        if crashed { new.crashed() } else { new.played(meter) }
        return new
    }

    /// The same for the question, which may have been on the page for a while.
    func answered(_ answer: Answer, now: Enhancement?) -> Enhancement? {
        guard self == now else { return nil }
        var new = self
        new.answer(answer)
        return new
    }

    private mutating func step(_ answer: Answer, _ speed: PictureMeter.Speed) {
        if answer == .wrong {
            // What can go wrong, the most likely first. How fast it was with that doesn't count any more.
            slower = nil
            if setup.fills { setup.fills = false } else if setup.scale > 1 { setup.scale = 1 } else { setup.sharp = false }
            if setup == Setup() { ending = .original }
            return
        }
        let score = speed.score(isFast: isFast)
        if let last = slower, score < last.speed.score(isFast: isFast) + Self.better {
            // Then the player may as well have the better picture.
            setup = last.setup
            ending = .notThePicture
            return
        }
        if score >= Self.smooth { ending = .best; return }
        var less = setup
        if less.scale > 1 { less.scale -= 1 } else if less.sharp { less.sharp = false } else { ending = .slowest; return }
        slower = Slower(setup: setup, speed: speed)
        setup = less
    }
}

extension Enhancement {
    private static func key(_ bundleID: String) -> String { PlaySettings.key(.enhance, bundleID) }

    static func load(_ bundleID: String, defaults: UserDefaults = .standard) -> Enhancement? {
        defaults.data(forKey: key(bundleID)).flatMap { try? JSONDecoder().decode(Enhancement.self, from: $0) }
    }
    static func save(_ one: Enhancement?, _ bundleID: String, defaults: UserDefaults = .standard) {
        if let one, let data = try? JSONEncoder().encode(one) { defaults.set(data, forKey: key(bundleID)) } else { defaults.removeObject(forKey: key(bundleID)) }
    }

    /// The one for this game, as long as nobody moved a switch by hand since: then the player knows better.
    static func valid(_ bundleID: String, now: Setup, defaults: UserDefaults = .standard) -> Enhancement? {
        load(bundleID, defaults: defaults).flatMap { $0.setup == now ? $0 : nil }
    }

    /// The settings as they are now.
    static func current(_ bundleID: String, higherResolution: Bool, fills: Bool, defaults: UserDefaults = .standard) -> Setup {
        let choice = PlaySettings.choice(bundleID, defaults: defaults)
        return Setup(scale: higherResolution ? choice.scale : 1, fills: fills, sharp: choice.sharp2D)
    }

    /// For the game's page.
    var detail: String {
        switch ending {
        case nil: pending == nil ? "Trying \(setup.words). Just play for a minute or two" : "One question about your last game"
        case .best: "Runs smoothly with \(setup.words)"
        case .slowest: "Chosen: \(setup.words), as this game needs all the speed there is"
        case .notThePicture: "Chosen: \(setup.words). The game is a little slow, but not because of the picture"
        case .original: "The game\u{2019}s own picture suits it best"
        }
    }
}
